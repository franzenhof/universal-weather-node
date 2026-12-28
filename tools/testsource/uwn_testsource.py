#!/usr/bin/env python3
"""Test data source for the Universal Weather Node: answers like another node's GET /api/data.

Development tool, Python 3 standard library only. Profiles (path /<profile>/api/data or /<profile>):
  dwd      real current values of a DWD station (via Bright Sky, no API key); the station is chosen on the status page
  fake     synthetic day cycle (Wuerzburg, solar time) with showers, a WS90, a WH31 and a Davis ISS as wireless sensors
  extreme  edge cases, switching every --phase-seconds (frost, heat, storm, heavy rain, RH 100 / 3 %, missing values, nulls, HTTP 503)
Add ?units=imperial to get F / mph / in / inHg instead of C / km/h / mm / hPa (tests the node's unit conversion).
The status page at / shows the URLs, the served values, the last request per profile, and has the DWD station choice and a
serve / pause switch per profile (paused = HTTP 503, to see the node's values go stale). All settings live in memory only.
"""
import argparse, json, math, random, threading, time, urllib.parse, urllib.request
from collections import deque
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse, parse_qs

LAT, LON = 49.77, 9.96          # Wuerzburg (fake profile)
ALT_M = 268.0
UA = "uwn-testsource"
PROFILES = ["dwd", "fake", "extreme"]
# built-in stations: (label, id); ids are DWD station ids or WMO ids, whatever Bright Sky accepts
STATIONS = [("Würzburg", "10655"), ("Tirschenreuth-Lodermühle", "05046"), ("Weiden", "05397"), ("Fichtelberg", "01357"),
            ("Hohenpeißenberg", "02290"), ("Zugspitze", "05792"), ("Hamburg-Fuhlsbüttel", "01975"), ("Helgoland", "02115")]


# ---------------------------------------------------------------- helpers
def dew_point(t, rh):
    rh = max(rh, 1.0)
    g = math.log(rh / 100.0) + 17.62 * t / (243.12 + t)
    return 243.12 * g / (17.62 - g)


def sun_elevation(ts):
    """Sun elevation in degrees at LAT/LON (NOAA low-precision formula)."""
    d = time.gmtime(ts)
    hours = d.tm_hour + d.tm_min / 60 + d.tm_sec / 3600
    g = 2 * math.pi / 365 * (d.tm_yday - 1 + (hours - 12) / 24)
    eqt = 229.18 * (0.000075 + 0.001868 * math.cos(g) - 0.032077 * math.sin(g) - 0.014615 * math.cos(2 * g) - 0.040849 * math.sin(2 * g))
    decl = 0.006918 - 0.399912 * math.cos(g) + 0.070257 * math.sin(g) - 0.006758 * math.cos(2 * g) + 0.000907 * math.sin(2 * g) - 0.002697 * math.cos(3 * g) + 0.00148 * math.sin(3 * g)
    tst = (hours * 60 + eqt + 4 * LON) % 1440
    ha = math.radians(tst / 4 - 180)
    la = math.radians(LAT)
    s = math.sin(la) * math.sin(decl) + math.cos(la) * math.cos(decl) * math.cos(ha)
    return math.degrees(math.asin(max(-1, min(1, s))))


def clear_sky(elev):
    """Haurwitz clear-sky global radiation in W/m2."""
    if elev <= 0:
        return 0.0
    s = math.sin(math.radians(elev))
    return 1098 * s * math.exp(-0.057 / s)


def solar_hour(ts):
    return ((ts % 86400) / 3600 + LON / 15) % 24


def apply_units(d, imperial):
    """Convert the metric document to imperial in place (the node converts back from the unit fields)."""
    if not imperial:
        return d

    def conv(o, keys, f):
        for k in keys:
            if isinstance(o.get(k), (int, float)):
                o[k] = round(f(o[k]), 3)
    for o in [d] + d.get("rfSensors", []):
        conv(o, ("temp", "dewPoint", "feelsLike", "tempMinToday", "tempMaxToday"), lambda v: v * 1.8 + 32)
        conv(o, ("windSpeed", "windGust"), lambda v: v / 1.609344)
        conv(o, ("rain", "rainSinceStart", "rain1h", "rain24h", "rainToday", "rainRate", "rainTotal"), lambda v: v / 25.4)
        conv(o, ("pressureAbs", "pressureQnh"), lambda v: v / 33.8639)
    d.update(tempUnit="F", windUnit="mph", rainUnit="in", rainRateUnit="in/h", pressureUnit="inHg")
    return d


def base_doc():
    return {"apiVersion": 1, "windUnit": "km/h", "rainRateUnit": "mm/h", "rainUnit": "mm", "tempUnit": "C", "pressureUnit": "hPa"}


# ---------------------------------------------------------------- weather situations on demand (fake and extreme)
def _ramp(el, secs):
    return min(1.0, el / secs)


# name -> (label, f(el, v, ts) -> overrides); el = seconds since the start, v = the normal values; keys of the result replace
# t, rh, wind, gust, wdir, solar, qnh, uv; rate = rain rate mm/h. wind speeds are km/h (m/s x 3.6).
SITUATIONS = {
    "rain_light":   ("Rain light 1 mm/h",     lambda el, v, ts: dict(rate=1.0, rh=max(v["rh"], 90), solar=v["solar"] * 0.5)),
    "rain_heavy":   ("Rain heavy 30 mm/h",    lambda el, v, ts: dict(rate=30.0, rh=max(v["rh"], 97), solar=v["solar"] * 0.2)),
    "cloudburst":   ("Cloudburst 80 mm/h",    lambda el, v, ts: dict(rate=80.0, rh=99, solar=v["solar"] * 0.1, wind=v["wind"] + 15, gust=v["gust"] + 30)),
    "storm":        ("Storm 20 m/s",          lambda el, v, ts: dict(wind=72.0, gust=126.0, wdir=(240 + 60 * math.sin(ts / 20)) % 360, qnh=v["qnh"] - 6)),
    "gale":         ("Gale warning, gust 25 m/s", lambda el, v, ts: dict(wind=50.0, gust=90.0)),
    "heat":         ("Heat 36 C",             lambda el, v, ts: dict(t=36.0, rh=25, solar=950.0, uv=9.0)),
    "tropical":     ("Tropical night 24 C",   lambda el, v, ts: dict(t=24.0, rh=70)),
    "frost":        ("Frost -12 C",           lambda el, v, ts: dict(t=-12.0, rh=85)),
    "black_ice":    ("Black ice +0.5 C, rain", lambda el, v, ts: dict(t=0.5, rate=1.0, rh=96)),
    "thunderstorm": ("Thunderstorm",          lambda el, v, ts: dict(t=v["t"] - 8 * _ramp(el, 600), gust=90.0, wind=45.0, rate=40.0 * _ramp(el, 120), rh=95,
                                                                  qnh=v["qnh"] + 2 * _ramp(el, 600), solar=v["solar"] * 0.15)),
    "fog":          ("Fog",                   lambda el, v, ts: dict(rh=100, wind=0.0, gust=1.0, solar=v["solar"] * 0.1)),
    "silent":       ("Sensor silent (HTTP 503)", None),
}


# ---------------------------------------------------------------- fake profile
class Fake:
    """Synthetic station. The rain counter is integrated per request in 60 s steps from a deterministic shower schedule."""

    def __init__(self):
        self.lock = threading.Lock()
        self.total = 0.0
        self.last = None
        self.hist = deque()          # (ts, total) for rain1h / rain24h
        self.day_start_total = 0.0
        self.day = None
        self.cur_rate = None         # rain rate of an active situation (mm/h), used while the counter is integrated

    @staticmethod
    def rain_rate(ts):
        block = int(ts // 10800)                       # 3 h blocks: a 20 min shower in about 1 of 4
        r = random.Random(block)
        if r.random() < 0.25:
            start = block * 10800 + r.randint(0, 9000)
            if start <= ts < start + 1200:
                return 2.0 + 6.0 * r.random()
        return 0.0

    def advance(self, ts):
        if self.last is None:
            self.last = ts
        t = self.last
        while t < ts:
            dt = min(60, ts - t)
            self.total += (self.rain_rate(t + dt / 2) if self.cur_rate is None else self.cur_rate) * dt / 3600
            t += dt
        self.last = ts
        self.hist.append((ts, self.total))
        while self.hist and self.hist[0][0] < ts - 86400:
            self.hist.popleft()
        day = int((ts + LON / 15 * 3600) // 86400)
        if day != self.day:
            self.day, self.day_start_total = day, self.total

    def values(self, ts):
        h = solar_hour(ts)
        doy = time.gmtime(ts).tm_yday
        season = (1 - math.cos(2 * math.pi * (doy + 10) / 365)) / 2      # 0 in winter, 1 in summer
        mid = -1 + 19 * season
        amp = 3 + 4 * season
        if 5 <= h < 15:                                                  # min at 05:00, max at 15:00
            t = mid - amp * math.cos((h - 5) / 10 * math.pi)
        else:
            t = mid + amp * math.cos(((h - 15) % 24) / 14 * math.pi)
        rnd = random.Random(int(ts // 30))                               # noise changes every 30 s
        t += rnd.uniform(-0.15, 0.15)
        rh = max(25.0, min(100.0, 92 - 3.2 * (t - (mid - amp)) + rnd.uniform(-1, 1)))
        wind = max(0.0, 8 + 5 * math.sin((h - 9) / 24 * 2 * math.pi) + 3 * math.sin(ts / 900) + rnd.uniform(-1, 1))
        gust = wind * 1.5 + 2 + rnd.uniform(0, 4)
        wdir = (230 + 50 * math.sin(ts / 5400) + rnd.uniform(-8, 8)) % 360
        elev = sun_elevation(ts)
        solar = clear_sky(elev) * (0.65 + 0.35 * math.sin(ts / 2400) ** 2)
        return dict(t=t, rh=rh, wind=wind, gust=gust, wdir=wdir, solar=solar, qnh=1015 + 8 * math.sin(ts / 43200))

    def document(self, ts, scen=None):
        """scen = (name, seconds since its start) of an active situation, or None."""
        with self.lock:
            v = self.values(ts)
            o = {}
            f = SITUATIONS.get(scen[0], (None, None))[1] if scen else None
            if f:
                o = f(scen[1], v, ts)
                v.update({k: o[k] for k in ("t", "rh", "wind", "gust", "wdir", "solar", "qnh") if k in o})
            self.cur_rate = o.get("rate")
            self.advance(ts)
            rate = o["rate"] if "rate" in o else self.rain_rate(ts)
            one_h = next((tt for (t0, tt) in self.hist if t0 >= ts - 3600), self.total)
            d = base_doc()
            d.update(windDirDeg=round(v["wdir"]), windSpeed=round(v["wind"], 1), windGust=round(v["gust"], 1),
                     rainRate=round(rate, 2), rainSinceStart=round(self.total, 2),
                     temp=round(v["t"], 1), humidityPct=round(v["rh"]),
                     pressureAbs=round(v["qnh"] - ALT_M / 8.3, 1), pressureQnh=round(v["qnh"], 1),
                     lightLux=round(v["solar"] * 126.7), solarWm2=round(v["solar"]),
                     dewPoint=round(dew_point(v["t"], v["rh"]), 1),
                     rain1h=round(self.total - one_h, 2), rain24h=round(self.total - self.hist[0][1], 2),
                     rainToday=round(self.total - self.day_start_total, 2))
            uv = round(o.get("uv", max(0, v["solar"] / 120)), 1)
            d["rfSensors"] = [
                {"id": "9000342B", "customId": "ws90", "slot": 1, "type": 1, "protocol": "Fine Offset", "model": "WS90",
                 "rssi": -74, "ageSec": 20, "batteryOk": True, "temp": round(v["t"] + 0.2, 1), "humidityPct": round(v["rh"]),
                 "windSpeed": d["windSpeed"], "windGust": d["windGust"], "windDirDeg": d["windDirDeg"],
                 "rainTotal": d["rainSinceStart"], "rainToday": d["rainToday"], "rain1h": d["rain1h"],
                 "uvIndex": uv, "lightLux": d["lightLux"], "supercapV": 3.9},
                {"id": "300001C3", "customId": "garten", "slot": 2, "type": 2, "protocol": "Fine Offset", "model": "WH31",
                 "channel": 1, "rssi": -85, "ageSec": 45, "batteryOk": True,
                 "temp": round(v["t"] - 1.5, 1), "humidityPct": round(min(100, v["rh"] + 6))},
                {"id": "DA000001", "slot": 3, "type": 1, "protocol": "Davis", "model": "Vantage Pro2", "channel": 1,
                 "rssi": -83, "ageSec": 12, "batteryOk": True, "temp": round(v["t"] + 0.1, 1), "humidityPct": round(v["rh"]),
                 "windSpeed": d["windSpeed"], "windGust": d["windGust"], "windDirDeg": d["windDirDeg"],
                 "rainTotal": d["rainSinceStart"], "uvIndex": uv, "lightLux": d["lightLux"], "solarWm2": d["solarWm2"]},
            ]
            return d


# ---------------------------------------------------------------- extreme profile
SCENARIOS = [
    ("frost -25 C",        dict(temp=-25.0, humidityPct=85, dewPoint=-27.0, windSpeed=4.0, windGust=9.0, solarWm2=0, lightLux=0)),
    ("heat 42 C",          dict(temp=42.0, humidityPct=18, dewPoint=9.0, windSpeed=6.0, windGust=14.0, solarWm2=980, lightLux=124000)),
    ("storm gust 35 m/s",  dict(windSpeed=95.0, windGust=126.0, pressureQnh=972.0, pressureAbs=940.0)),
    ("heavy rain",         dict(rainRate=85.0, humidityPct=99, solarWm2=40, lightLux=5000)),
    ("RH 100 %",           dict(humidityPct=100, temp=3.0, dewPoint=3.0)),
    ("RH 3 %",             dict(humidityPct=3, temp=35.0, dewPoint=-22.0)),
    ("fields missing",     dict(_drop=["humidityPct", "windGust", "pressureQnh", "pressureAbs", "solarWm2", "lightLux", "dewPoint", "rfSensors"])),
    ("fields null",        dict(temp=None, humidityPct=None, windSpeed=None, windGust=None, pressureQnh=None, solarWm2=None)),
    ("HTTP 503",           dict(_error=503)),
]


def extreme_document(fake, ts, phase_s):
    name, ov = SCENARIOS[int(ts // phase_s) % len(SCENARIOS)]
    d = fake.document(ts)
    ov = dict(ov)
    err = ov.pop("_error", None)
    for k in ov.pop("_drop", []):
        d.pop(k, None)
    d.update(ov)
    return name, err, d


# ---------------------------------------------------------------- dwd profile (Bright Sky)
class Dwd:
    """Latest observation of a DWD station via Bright Sky, cached for 5 minutes. On errors the last values keep being served
    for --max-stale seconds, then the profile answers HTTP 503 (the UWN format has no time stamp, so this is the only way the
    node can see the data going stale)."""
    CACHE_S = 300

    def __init__(self, station, max_stale):
        self.max_stale = max_stale
        self.lock = threading.Lock()
        self.station = station
        self.name = None
        self.param = None
        self.reset()

    def reset(self):
        self.fetched = 0.0           # last successful fetch
        self.tried = 0.0
        self.w = None
        self.obs_ts = None
        self.total = 0.0             # rain counter built from precipitation_10 of each new observation
        self.day = None
        self.day_start = 0.0
        self.error = None

    def _fetch(self, station):
        """Returns (weather, source, param); tries the id as DWD station id, then as WMO id."""
        last = None
        for param in ("dwd_station_id", "wmo_station_id"):
            url = "https://api.brightsky.dev/current_weather?%s=%s" % (param, urllib.parse.quote(station))
            try:
                with urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": UA}), timeout=10) as r:
                    j = json.load(r)
                return j["weather"], (j.get("sources") or [{}])[0], param
            except urllib.error.HTTPError as e:
                last = "station %s unknown to Bright Sky (HTTP %d)" % (station, e.code)
        raise RuntimeError(last)

    def set_station(self, station):
        """Validate by one fetch; switch at once (cache cleared). Returns an error text or None."""
        station = station.strip()
        if not station or len(station) > 12 or not station.isalnum():
            return "station id: letters and digits only"
        try:
            w, src, param = self._fetch(station)
        except Exception as e:  # noqa: BLE001
            return str(e)
        with self.lock:
            self.reset()
            self.station, self.param = station, param
            self._take(time.time(), w, src)
        return None

    def _take(self, now, w, src):
        self.error = None
        self.fetched = self.tried = now
        self.name = src.get("station_name") or self.name
        if w.get("timestamp") != self.obs_ts:
            self.total += w.get("precipitation_10") or 0.0
            self.obs_ts = w.get("timestamp")
        self.w = w
        day = int((now + 3600) // 86400)
        if day != self.day:
            self.day, self.day_start = day, self.total

    def refresh(self, now):
        if (self.w is not None and now - self.tried < self.CACHE_S) or now - self.tried < 30:   # cache; no hammering after a failure
            return
        self.tried = now
        try:
            w, src, self.param = self._fetch(self.station)
        except Exception as e:  # noqa: BLE001 - any failure keeps the old values
            self.error = str(e)
            print("dwd: fetch failed:", e, flush=True)
            return
        self._take(now, w, src)

    def document(self, now):
        with self.lock:
            self.refresh(now)
            if self.w is None or now - self.fetched > self.max_stale:
                return None
            w = self.w
            d = base_doc()

            def put(key, val, f=lambda x: x):
                if val is not None:
                    d[key] = round(f(val), 2)
            put("temp", w.get("temperature"))
            put("humidityPct", w.get("relative_humidity"))
            put("dewPoint", w.get("dew_point"))
            put("windSpeed", w.get("wind_speed_10"))               # km/h, 10 m, 10 min mean = what windUnit says
            put("windGust", w.get("wind_gust_speed_10"))           # km/h
            put("windDirDeg", w.get("wind_direction_10"), round)
            put("pressureQnh", w.get("pressure_msl"))              # sea level only: Bright Sky has no station pressure
            put("solarWm2", w.get("solar_10"), lambda k: k * 6000)  # kWh/m2 in 10 min -> mean W/m2 (x1000 / (10/60 h))
            if d.get("solarWm2") is not None:
                d["lightLux"] = round(d["solarWm2"] * 126.7)       # the approximation a Davis node reports
            put("rainSinceStart", self.total)                      # counter: grows by each new observation's 10-min rain
            put("rainToday", self.total - self.day_start)
            put("rain1h", w.get("precipitation_60"))
            put("rainRate", w.get("precipitation_10"), lambda x: x * 6)   # mm per 10 min -> mm/h
            return d

    def info(self):
        return {"station": self.station, "name": self.name, "observation": self.obs_ts,
                "lastFetch": self.fetched or None, "lastTry": self.tried or None, "error": self.error}


# ---------------------------------------------------------------- state shared by the handlers
class State:
    def __init__(self, args):
        self.args = args
        self.fake = Fake()
        self.fake_x = Fake()                         # extreme has its own rain counter
        self.scen = {}                               # profile -> {"name", "start", "until"}
        self.dwd = Dwd(args.dwd_station, args.max_stale)
        self.paused = {p: False for p in PROFILES}
        self.last = {p: None for p in PROFILES}      # (time, client, query)
        self.count = {p: 0 for p in PROFILES}
        self.seen = {}    # "profile|units|path" -> [current, previous, time of the change]; previous None until a value changed

    def track(self, prof, units, body, now):
        """Remember per field the value before its last change (in memory); returns {path: [previous, change time]}."""
        flat = {}
        for k, v in body.items():
            if k == "rfSensors":
                for e in v:
                    for kk, vv in e.items():
                        flat["rfSensors.%s.%s" % (e.get("customId") or e.get("id"), kk)] = vv
            else:
                flat[k] = v
        out = {}
        for path, v in flat.items():
            if not isinstance(v, (int, float)) or isinstance(v, bool):
                continue
            key = "%s|%s|%s" % (prof, units, path)
            e = self.seen.get(key)
            if e is None:
                self.seen[key] = [v, None, now]
            elif e[0] != v:
                self.seen[key] = e = [v, e[0], now]
            if e and e[1] is not None:
                out[path] = [e[1], e[2]]
        return out

    def active(self, prof, now):
        """The active situation of a profile or None (expired ones are dropped)."""
        s = self.scen.get(prof)
        if s and now >= s["until"]:
            del self.scen[prof]
            s = None
        return s

    def set_scenario(self, prof, name, minutes, now):
        if prof not in ("fake", "extreme"):
            return "situations exist for fake and extreme only"
        if name in ("normal", ""):
            self.scen.pop(prof, None)
        elif name in SITUATIONS:
            self.scen[prof] = {"name": name, "start": now, "until": now + max(1, min(minutes, 1440)) * 60}
        else:
            return "unknown situation; known: normal, " + ", ".join(SITUATIONS)
        print("%s: situation %s%s" % (prof, name, "" if name in ("normal", "") else " for %d min" % minutes), flush=True)
        return None

    def document(self, prof, now):
        """(http code, note, body)"""
        if prof in ("fake", "extreme"):
            sc = self.active(prof, now)
            inst = self.fake if prof == "fake" else self.fake_x
            if sc and sc["name"] == "silent":
                return 503, "situation: sensor silent", {"error": "sensor silent"}
            if sc:
                return 200, "situation: " + sc["name"], inst.document(now, (sc["name"], now - sc["start"]))
            if prof == "fake":
                return 200, "", inst.document(now)
            name, err, d = extreme_document(inst, now, self.args.phase_seconds)
            return (err, name, {"error": name}) if err else (200, name, d)
        d = self.dwd.document(now)
        if d is None:
            return 503, "no fresh DWD data", {"error": "no fresh DWD data", "detail": self.dwd.error}
        return 200, "obs " + str(self.dwd.obs_ts), d


PAGE = r"""<!DOCTYPE html><html lang="en"><head><meta charset="utf-8"><title>UWN test source</title>
<style>body{font:14px system-ui,sans-serif;margin:1.5em;max-width:1100px}h1{font-size:1.3em}
.tabs{display:flex;gap:.3em;border-bottom:1px solid #bbb}.tab{padding:.4em .9em;border:1px solid #bbb;border-bottom:0;border-radius:6px 6px 0 0;background:#f4f4f4;cursor:pointer}
.tab.sel{background:#fff;font-weight:600}.tab.off{background:#fdeaea}.tab small{display:block;font-weight:400;color:#666}
.body{padding:.8em 0}code,input,select,button,pre{font:13px ui-monospace,monospace}table{border-collapse:collapse}td{padding:1px 14px 1px 0}td.v{text-align:right;white-space:nowrap}td.l{color:#444}
.u{display:flex;gap:.5em;align-items:center;flex-wrap:wrap;margin:.4em 0}.u input[readonly]{width:28em}.m{color:#666}.e{color:#b00}
.sit button.on{background:#ffd98a}.sit{display:flex;gap:.4em;flex-wrap:wrap;align-items:center;margin:.4em 0}
.cards{display:flex;gap:1em;flex-wrap:wrap;margin-top:1em}.card{border:1px solid #bbb;border-radius:6px;padding:.5em .9em}.card h3{font-size:.95em;margin:0 0 .3em}
pre{background:#f6f6f6;padding:.6em;overflow:auto;max-height:30em}</style></head><body>
<h1>UWN test source <span class="m">- development tool, answers like another node's <code>/api/data</code></span></h1>
<div class="u"><span class="m">Units:</span><select id="units" onchange="localStorage.units=this.value;render(true)"><option value="metric">metric</option><option value="imperial">imperial (?units=imperial)</option></select></div>
<div class="tabs" id="tabs"></div><div class="body" id="body"></div>
<script>
const H=location.host,UNITS=()=>localStorage.units||'metric';
let cur=null,busy=false,raw=JSON.parse(localStorage.raw||'{}');
const sel=()=>location.hash.slice(1)||'dwd';
const ago=t=>{if(!t)return'never';const s=Math.round(Date.now()/1000-t);return s<90?s+' s ago':Math.round(s/60)+' min ago'};
const post=async(p,b)=>(await fetch(p,{method:'POST',body:JSON.stringify(b)})).json();
const compass=d=>['N','NNE','NE','ENE','E','ESE','SE','SSE','S','SSW','SW','WSW','W','WNW','NW','NNW'][Math.round(d/22.5)%16];
const spc=s=>s.replace(/\B(?=(\d{3})+(?!\d))/g,'\u00a0');
function fmt(v,dec){if(v===null||v===undefined)return'<span class="m">null</span>';if(typeof v!=='number')return String(v);
 const s=v.toFixed(dec);const[i,f]=s.split('.');return spc(i)+(f?'.'+f:'')}
// [key, label, unit (a message unit field name, or a fixed text), decimals]
const ST=[['temp','Temperature','tempUnit',1],['humidityPct','Humidity','%',0],['dewPoint','Dew point','tempUnit',1],['windSpeed','Wind','windUnit',1],['windGust','Gust','windUnit',1],
 ['windDirDeg','Direction','\u00b0',0],['pressureQnh','Pressure (sea level)','pressureUnit',1],['pressureAbs','Pressure (station)','pressureUnit',1],['solarWm2','Solar radiation','W/m\u00b2',0],
 ['lightLux','Light','lx',0],['rainRate','Rain rate','rainRateUnit',1],['rainSinceStart','Rain counter','rainUnit',2],['rainToday','Rain today','rainUnit',1],['rain1h','Rain 1 h','rainUnit',1],['rain24h','Rain 24 h','rainUnit',1]];
const SN=[['temp','Temperature','tempUnit',1],['humidityPct','Humidity','%',0],['windSpeed','Wind','windUnit',1],['windGust','Gust','windUnit',1],['windDirDeg','Direction','\u00b0',0],
 ['rainTotal','Rain total','rainUnit',2],['rainToday','Rain today','rainUnit',1],['rain1h','Rain 1 h','rainUnit',1],['uvIndex','UV index','',1],['lightLux','Light','lx',0],
 ['solarWm2','Solar radiation','W/m\u00b2',0],['supercapV','Supercap','V',1]];
function prev(path,v,d,hist){const e=hist[path];if(!e||typeof v!=='number')return'';const up=v>e[0];
 return' <span class="m" title="changed '+ago(e[1])+'">('+fmt(e[0],d)+' '+(up?'\u2191':'\u2193')+')</span>'}
function rows(o,defs,units,hist,pre){let h='';for(const[k,l,u,d]of defs){if(!(k in o))continue;const un=u in units?units[u]:u;let v=fmt(o[k],d);
  if(k==='windDirDeg'&&typeof o[k]==='number')v+=' ('+compass(o[k])+')';v+=prev(pre+k,o[k],d,hist);h+='<tr><td class="l">'+l+'</td><td class="v">'+v+'</td><td class="m">'+(typeof o[k]==='number'?un:'')+'</td></tr>'}return h}
function card(s,units,hist){const t=(s.model||'sensor')+' \u00b7 '+(s.customId||s.id)+' ('+s.protocol+')';
 return '<div class="card"><h3>'+t+'</h3><table>'+rows(s,SN,units,hist,'rfSensors.'+(s.customId||s.id)+'.')+'<tr><td class="l">RSSI</td><td class="v">'+s.rssi+'</td><td class="m">dBm</td></tr><tr><td class="l">Battery</td><td class="v">'+(s.batteryOk?'ok':'<span class="e">low</span>')
  +'</td><td></td></tr><tr><td class="l">Age</td><td class="v">'+s.ageSec+'</td><td class="m">s</td></tr></table></div>'}
function render(force){if(busy&&!force)return;
 fetch('_status?units='+UNITS()).then(r=>r.json()).then(s=>{cur=s;draw()})}
function draw(){const s=cur,sl=sel();document.getElementById('units').value=UNITS();
 document.getElementById('tabs').innerHTML=s.profiles.map(p=>'<div class="tab'+(p.name===sl?' sel':'')+(p.paused?' off':'')+'" onclick="location.hash=\''+p.name+'\';draw()">'+p.name
  +'<small>'+(p.paused?'paused':'serving')+' \u00b7 '+ago(p.last&&p.last[0])+'</small>'+(p.scenario?'<small><b>'+p.scenario.name+' '+Math.floor(p.scenario.left/60)+':'+String(p.scenario.left%60).padStart(2,'0')+' left</b></small>':'')+'</div>').join('');
 const a=document.activeElement;if(a&&(a.tagName==='INPUT'||a.tagName==='SELECT')&&a.id!=='units'&&document.getElementById('body').contains(a))return;
 const p=s.profiles.find(x=>x.name===sl)||s.profiles[0],b=p.body||{},units=b,url='http://'+H+'/'+p.name+'/api/data'+(UNITS()==='imperial'?'?units=imperial':'');
 let h='<div class="u"><input readonly value="'+url+'" onclick="this.select()"><button onclick="navigator.clipboard.writeText(\''+url+'\')">copy</button>'
  +'<button onclick="pause(\''+p.name+'\','+!p.paused+')">'+(p.paused?'paused (HTTP 503) - serve again':'serving - pause')+'</button>'
  +'<span class="m">last request '+ago(p.last&&p.last[0])+(p.last?' from '+p.last[1]:'')+', '+p.count+' total</span></div><p class="m">'+p.about+(p.name==='extreme'?' - now: <b>'+(p.note||'-')+'</b>':'')+'</p>';
 if(p.name!=='dwd'){const dur=localStorage.dur||10;h+='<div class="sit"><span class="m">Situation for</span><select onchange="localStorage.dur=this.value;this.blur()">'+[2,10,30,60].map(m=>'<option'+(m==dur?' selected':'')+'>'+m+'</option>').join('')+'</select><span class="m">min:</span>'
  +s.situations.map(x=>'<button class="'+(p.scenario&&p.scenario.name===x[0]?'on':'')+'" onclick="scen(\''+p.name+'\',\''+x[0]+'\')">'+x[1]+'</button>').join('')+'<button onclick="scen(\''+p.name+'\',\'normal\')">back to normal</button></div>'}
 if(p.name==='dwd'){const d=s.dwd;h+='<p>Station <b>'+(d.name||'?')+'</b> ('+d.station+'), observation '+(d.observation||'-')+', fetched '+ago(d.lastFetch)+(d.error?' <span class="e">error: '+d.error+'</span>':'')
  +'</p><form class="u" onsubmit="return pick(this)"><select onchange="this.form.id.value=this.value"><option value="">choose a station...</option>'+s.stations.map(x=>'<option value="'+x[1]+'">'+x[0]+' ('+x[1]+')</option>').join('')
  +'</select> or ID <input name="id" style="width:8em" value="'+d.station+'"> <button>use</button><span id="msg" class="e"></span> <span class="m">DWD or WMO station id, checked by one fetch</span></form>'}
 if(p.code!==200)h+='<p class="e">answering HTTP '+p.code+(p.note?' ('+p.note+')':'')+'</p>';
 h+='<h3>Station values</h3><table>'+rows(b,ST,units,p.hist||{},'')+'</table>';
 if(b.rfSensors&&b.rfSensors.length)h+='<div class="cards">'+b.rfSensors.map(x=>card(x,units,p.hist||{})).join('')+'</div>';
 h+='<p><label><input type="checkbox" '+(raw[p.name]?'checked':'')+' onchange="raw[\''+p.name+'\']=this.checked;localStorage.raw=JSON.stringify(raw);draw()"> raw JSON (as /'+p.name+'/api/data)</label></p>';
 if(raw[p.name])h+='<pre>'+JSON.stringify(b,null,2).replace(/&/g,'&amp;').replace(/</g,'&lt;')+'</pre>';
 document.getElementById('body').innerHTML=h}
async function scen(p,n){await fetch('/'+p+'/scenario?name='+n+'&minutes='+(localStorage.dur||10),{method:'POST'});render(true)}
async function pause(n,v){await post('_pause',{profile:n,paused:v});render(true)}
async function pick(f){busy=true;const m=document.getElementById('msg');m.textContent='checking...';const r=await post('_station',{id:f.id.value});busy=false;
 m.textContent=r.error||'';if(!r.error)render(true);return false}
render(true);setInterval(render,3000);
</script></body></html>"""

ABOUT = {"dwd": "real DWD observation via Bright Sky", "fake": "synthetic day cycle, WS90 + WH31 + Davis ISS entries",
         "extreme": "edge cases, one scenario after the other"}


# ---------------------------------------------------------------- HTTP
def make_handler(st):
    class H(BaseHTTPRequestHandler):
        server_version = "uwn-testsource"

        def log_message(self, fmt, *a):
            print("%s %s" % (self.client_address[0], fmt % a), flush=True)

        def send(self, code, body, ctype="application/json"):
            raw = body.encode() if isinstance(body, str) else json.dumps(body, ensure_ascii=False).encode()
            self.send_response(code)
            self.send_header("Content-Type", ctype + "; charset=utf-8")
            self.send_header("Content-Length", str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)

        def status(self, imperial):
            now = time.time()
            ps = []
            for p in PROFILES:
                code, note, body = st.document(p, now)
                hist = {}
                if code == 200:
                    apply_units(body, imperial)
                    hist = st.track(p, "imp" if imperial else "met", body, now)
                ps.append({"name": p, "about": ABOUT[p], "paused": st.paused[p], "last": st.last[p], "count": st.count[p],
                           "note": note, "code": code, "body": body, "hist": hist,
                           "scenario": ({"name": st.active(p, now)["name"], "left": round(st.active(p, now)["until"] - now)} if st.active(p, now) else None)})
            return {"profiles": ps, "dwd": st.dwd.info(), "stations": STATIONS,
                    "situations": [[k, v[0]] for k, v in SITUATIONS.items()]}

        def scenario_request(self, delete):
            u = urlparse(self.path)
            parts = [p for p in u.path.split("/") if p]
            if len(parts) != 2 or parts[1] != "scenario" or parts[0] not in PROFILES:
                return False
            q = parse_qs(u.query)
            try:
                minutes = int(q.get("minutes", ["10"])[0])
            except ValueError:
                minutes = 10
            err = st.set_scenario(parts[0], "normal" if delete else q.get("name", [""])[0], minutes, time.time())
            self.send(400 if err else 200, {"error": err} if err else {})
            return True

        def do_DELETE(self):
            if not self.scenario_request(True):
                self.send(404, {"error": "not found"})

        def do_POST(self):
            if self.scenario_request(False):
                return
            try:
                req = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))) or b"{}")
            except ValueError:
                return self.send(400, {"error": "bad JSON"})
            path = urlparse(self.path).path
            if path == "/_pause" and req.get("profile") in PROFILES:
                st.paused[req["profile"]] = bool(req.get("paused"))
                print("profile %s %s" % (req["profile"], "paused" if req.get("paused") else "serving"), flush=True)
                return self.send(200, {})
            if path == "/_station":
                err = st.dwd.set_station(str(req.get("id", "")))
                print("dwd station -> %s: %s" % (req.get("id"), err or "ok"), flush=True)
                return self.send(200, {"error": err} if err else {})
            self.send(404, {"error": "not found"})

        def do_GET(self):
            u = urlparse(self.path)
            parts = [p for p in u.path.split("/") if p]
            if not parts:
                return self.send(200, PAGE, "text/html")
            if parts == ["_status"]:
                return self.send(200, self.status(parse_qs(u.query).get("units", ["metric"])[0] == "imperial"))
            if parts[-2:] == ["api", "data"]:
                parts = parts[:-2]
            if len(parts) != 1 or parts[0] not in PROFILES:
                return self.send(404, {"error": "unknown profile", "profiles": PROFILES})
            prof = parts[0]
            now = time.time()
            st.last[prof] = (now, self.client_address[0])
            st.count[prof] += 1
            if st.paused[prof]:
                print("  -> 503 paused", flush=True)
                return self.send(503, {"error": "paused"})
            code, note, body = st.document(prof, now)
            if code == 200:
                apply_units(body, parse_qs(u.query).get("units", ["metric"])[0] == "imperial")
            if note:
                print("  -> %d %s" % (code, note), flush=True)
            self.send(code, body)
    return H


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", type=int, default=8090)
    ap.add_argument("--dwd-station", default="10655", help="start station: DWD or WMO id (10655 = Wuerzburg); changeable on the status page")
    ap.add_argument("--phase-seconds", type=int, default=180, help="extreme: seconds per scenario")
    ap.add_argument("--max-stale", type=int, default=900, help="dwd: serve old values this long when DWD is unreachable, then HTTP 503")
    args = ap.parse_args()
    st = State(args)
    srv = ThreadingHTTPServer(("0.0.0.0", args.port), make_handler(st))
    print("uwn-testsource on port %d, DWD station %s" % (args.port, args.dwd_station), flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
