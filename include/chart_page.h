#pragma once

#include <Arduino.h>

// Dashboard rebuild modeled after cerevisis/ESP32-Weather-Station's UI
// (card tiles w/ sparkline, wind compass+rose, min/avg/max records, full
// trend charts) — see the project README for the reference. Unlike that
// project (Bootstrap 5 from a CDN), this stays vanilla CSS/canvas with no
// external dependency, so it still works from the isolated captive-portal
// AP with no internet route — same "works fully offline" convention as
// /help. Light/dark theme via CSS custom properties (prefers-color-scheme,
// overridable per-browser via the toggle button, persisted in
// localStorage). Auto-refreshes on the same fetch+setInterval pattern
// already used by the log console above.
//
// Layout: warnings/update badges, a "now" block (temperature hero card with
// feels-like, today's min/max and weather trend + one tile per measured
// value), then rain / derived values / system panels, the wireless sensors
// (signal, battery, age, which value comes from which sensor), records and
// the trend charts. Every card, panel, row and chart is only shown while its
// JSON key exists, so a minimal wireless build (no PCB, no LoRaWAN) looks
// complete rather than full of empty boxes.
//
// Localized (en/de/fr/es/pt, see the I18N object below) and unit-switchable
// (Metric/Imperial) — both are pure client-side view preferences, persisted
// in localStorage like the theme, and deliberately don't touch the device's
// own gCfg.unitSystem: that field is a device-wide setting (also affects
// the LoRaWAN payload and MQTT/Home Assistant), whereas this is just "how
// I, this one visitor, want to *look at* the already-fetched history" —
// conflating the two would mean anyone opening /chart changes what every
// other consumer of this node's data sees.
//
// Notes on the script (its comments are kept short — they ship in flash):
// - unit conversion uses the same formulas as units.cpp and only applies when
//   a *Unit field differs from the chosen system; /api/history's *Unit
//   fields always exist, /api/data's only while that value does;
// - the absolute time axis is the browser's clock minus each point's ageSec
//   (the history carries no timestamps);
// - the device only produces new data once per cycle, so identical fetches
//   (fast auto-refresh) are not re-rendered; nextCycleInSec and the debug
//   fields tick every second and are ignored for that comparison;
// - the dew point history and the hourly/daily rain bars are computed here
//   from the existing history arrays, no extra backend data.
static const char CHART_PAGE_HTML[] PROGMEM = R"HTML(
<!doctype html>
<html>
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<link rel="manifest" href="/manifest.webmanifest"><link rel="icon" type="image/png" sizes="32x32" href="/favicon-32.png">
<link rel="apple-touch-icon" href="/apple-touch-icon.png"><meta name="theme-color" content="#f4f6f8" media="(prefers-color-scheme: light)">
<meta name="theme-color" content="#12161b" media="(prefers-color-scheme: dark)"><meta name="mobile-web-app-capable" content="yes">
<meta name="apple-mobile-web-app-capable" content="yes"><meta name="apple-mobile-web-app-title" content="WeatherNode">
<title>WeatherNode</title>
<style>
:root{ --bg:#f4f6f8; --panel:#ffffff; --border:#dde3e9; --text:#1a2028; --dim:#5f6d79; --accent:#0f9d94;--link:#0b7f78; --ok:#1d7f46; --bad:#c0392b; --warn:#a86400; }
@media (prefers-color-scheme: dark){
:root{ --bg:#12161b; --panel:#1a2028; --border:#2a323c; --text:#e7ecf1; --dim:#8f9cab; --accent:#3fd0c9;--link:#3fd0c9; --ok:#4cc38a; --bad:#ff7b72; --warn:#f0a541; }
}
:root[data-theme="dark"]{ --bg:#12161b; --panel:#1a2028; --border:#2a323c; --text:#e7ecf1; --dim:#8f9cab; --accent:#3fd0c9;--link:#3fd0c9; --ok:#4cc38a; --bad:#ff7b72; --warn:#f0a541; }
:root[data-theme="light"]{ --bg:#f4f6f8; --panel:#ffffff; --border:#dde3e9; --text:#1a2028; --dim:#5f6d79; --accent:#0f9d94;--link:#0b7f78; --ok:#1d7f46; --bad:#c0392b; --warn:#a86400; }

*{box-sizing:border-box;}
body{font-family:-apple-system,'Segoe UI',Roboto,sans-serif;background:var(--bg);color:var(--text);
max-width:1120px;margin:0 auto;padding:0 1rem 2rem;}
nav{display:flex;flex-wrap:wrap;gap:0.4rem 1.1rem;padding:0.9rem 0;border-bottom:1px solid var(--border);margin-bottom:1rem;}
a:where(:link,:visited){color:var(--link);}
:root{color-scheme:light dark;}:root[data-theme="light"]{color-scheme:light;}:root[data-theme="dark"]{color-scheme:dark;}
nav a{color:var(--dim);text-decoration:none;font-size:0.9rem;}
nav a:hover,nav a:focus,nav a.on{color:var(--accent);}nav a.on{font-weight:600;}
nav select{width:auto;margin-left:auto;padding:0.15rem 0.3rem;font-size:0.8rem;}
.head{display:flex;align-items:baseline;justify-content:space-between;gap:0.3rem 1rem;flex-wrap:wrap;margin-bottom:0.25rem;}
.head h3{margin:0;}
.head .sub{color:var(--dim);font-size:0.85rem;}
.live{display:inline-block;margin-left:0.5rem;padding:0 0.5rem;border:1px solid var(--border);border-radius:999px;font-size:0.72rem;line-height:1.5;white-space:nowrap;cursor:default;}
.live[hidden]{display:none;}
.live.on{color:var(--ok);border-color:var(--ok);background:rgba(76,195,138,0.12);}
.live.poll{color:var(--dim);}
.card-age{font-size:0.7rem;color:var(--dim);min-height:1.1em;line-height:1.45;font-variant-numeric:tabular-nums;}
@keyframes cardflash{from{box-shadow:0 0 0 2px var(--c);background-color:color-mix(in srgb,var(--c) 16%,var(--panel));}}
.card.flash{animation:cardflash 1s ease-out;}
@media (prefers-reduced-motion:reduce){.card.flash{animation:none;}}
.head.sec{margin:1.5rem 0 0.75rem;}
button,select{font:inherit;background:var(--panel);color:var(--text);border:1px solid var(--border);
border-radius:6px;padding:0.4rem 0.75rem;cursor:pointer;}
button:hover,select:hover{border-color:var(--accent);}
button:focus-visible,select:focus-visible{outline:2px solid var(--accent);outline-offset:1px;}
.toolbar{display:flex;gap:0.5rem;flex-wrap:wrap;margin:0.75rem 0 0.5rem;}
.seg{display:inline-flex;}
.seg button{border-radius:0;margin-left:-1px;padding:0.4rem 0.65rem;}
.seg button:first-child{border-radius:6px 0 0 6px;margin-left:0;}
.seg button:last-child{border-radius:0 6px 6px 0;}
.seg button[aria-pressed="true"]{background:var(--accent);border-color:var(--accent);color:var(--bg);font-weight:600;}
.hnav{display:flex;align-items:center;flex-wrap:wrap;gap:0.4rem 0.5rem;margin:0 0 1rem;font-size:0.85rem;}
.hnav button{padding:0.3rem 0.6rem;}
.hnav button:disabled{opacity:0.4;cursor:default;border-color:var(--border);}
.hnav .win{color:var(--dim);flex:1 1 9rem;text-align:center;min-width:8rem;}
.hnav label{display:inline-flex;align-items:center;gap:0.35rem;color:var(--dim);cursor:pointer;}
.hnav .lg{display:inline-flex;align-items:center;gap:0.3rem;color:var(--dim);font-size:0.8rem;}
.hnav .lg i{display:inline-block;width:1.4rem;border-top:2px solid var(--text);}
.hnav .lg i.prev{border-top:2px dashed var(--dim);}
#empty{color:var(--dim);}
.dim{color:var(--dim);}
.ok{color:var(--ok);} .bad{color:var(--bad);} .warnc{color:var(--warn);}

.alerts{display:flex;flex-wrap:wrap;gap:0.5rem;margin:0 0 1rem;}
.alert{padding:0.4rem 0.8rem;border-radius:8px;font-size:0.9rem;font-weight:600;border:1px solid;}
.al-frost{background:rgba(59,130,246,0.14);border-color:rgba(59,130,246,0.6);}
.al-fog{background:rgba(128,138,150,0.18);border-color:rgba(128,138,150,0.7);}
.al-sultry{background:rgba(234,140,40,0.16);border-color:rgba(234,140,40,0.7);}
.al-bad{background:rgba(220,60,60,0.14);border-color:rgba(220,60,60,0.65);}
.al-info{background:rgba(15,157,148,0.12);border-color:rgba(15,157,148,0.6);font-weight:500;}

.top{display:grid;grid-template-columns:minmax(260px,1fr) 2fr;gap:0.75rem;margin-bottom:0.75rem;}
.top.nohero{grid-template-columns:1fr;}
@media (max-width:720px){ .top{grid-template-columns:1fr;} }
.cards{display:grid;grid-template-columns:repeat(auto-fill,minmax(150px,1fr));gap:0.75rem;}
.top:not(.nohero) .cards{grid-template-columns:repeat(var(--cols,3),minmax(0,1fr));}
@media (max-width:720px){ .top:not(.nohero) .cards{grid-template-columns:repeat(2,minmax(0,1fr));} }
.card{position:relative;background:var(--panel);border:1px solid var(--border);border-radius:10px;padding:0.75rem 0.9rem;
display:flex;flex-direction:column;min-width:0;}
.card-label{font-size:0.78rem;color:var(--dim);text-transform:uppercase;letter-spacing:0.04em;
white-space:nowrap;overflow:hidden;text-overflow:ellipsis;}
.card-label::before{content:'';display:inline-block;width:0.5rem;height:0.5rem;border-radius:50%;
background:var(--c);margin-right:0.4rem;vertical-align:0.05em;}
.card-value{font-family:ui-monospace,Consolas,monospace;font-variant-numeric:tabular-nums;
font-size:1.5rem;margin:0.15rem 0;white-space:nowrap;}
.card-value .unit{font-size:0.85rem;color:var(--dim);margin-left:0.15rem;}
.card-sub{font-size:0.75rem;color:var(--dim);min-height:1.1em;line-height:1.45;}
.card-sub.sub2:empty{display:none;}
.spark{width:100%;height:34px;display:block;margin-top:auto;padding-top:0.3rem;box-sizing:content-box;overflow:visible;}
.spark.nodata{visibility:hidden;}
.spark{touch-action:pan-y;cursor:crosshair;}
.spark .sh{fill:none;stroke:var(--dim);stroke-width:1;vector-effect:non-scaling-stroke;}
.spark .sd{fill:none;stroke:var(--c);stroke-width:6;stroke-linecap:round;vector-effect:non-scaling-stroke;}
.spark .sl{fill:none;stroke:var(--c);stroke-width:1.5;vector-effect:non-scaling-stroke;stroke-linejoin:round;stroke-linecap:round;}
.spark .sa{fill:var(--c);fill-opacity:0.12;stroke:none;}
.tl{position:absolute;top:0.45rem;right:0.6rem;font-size:1.05rem;line-height:1;text-decoration:none;color:var(--dim);padding:0 0.2rem;}
.tl:hover,.tl:focus-visible{color:var(--accent);}
.tl[hidden]{display:none;}
.hero .tl{top:2.7rem;}
.rf-head a{color:inherit;text-decoration:none;border-bottom:1px dotted var(--dim);}
.rf-head a:hover{color:var(--accent);}
#sensorView{margin:0 0 1rem;}
#sensorView .back{display:inline-block;margin:0.2rem 0 0.6rem;font-size:0.9rem;}
#sensorView .rf{max-width:44rem;}
#sensorView .rf-head b{font-size:1.15rem;}
#sensorView .note{font-size:0.85rem;color:var(--dim);margin:0.6rem 0;}
#sensorView .note ul{margin:0.3rem 0 0.3rem 1.2rem;padding:0;}
body.sv .mainonly{display:none!important;}
body.sv #charts .chart:not(.svon){display:none;}
body:not(.sv) #sensorView{display:none;}
.hero .card-value{font-size:3.3rem;line-height:1.1;margin:0.3rem 0 0.2rem;}
.hero .card-value .unit{font-size:1.2rem;}
.hero .card-sub{font-size:0.85rem;}
.hero .spark{height:70px;}
.hero-top{display:flex;justify-content:space-between;align-items:center;gap:0.5rem;}
.hrange{display:flex;align-items:center;gap:0.5rem;font-size:0.82rem;margin:0.55rem 0 0.3rem;
font-variant-numeric:tabular-nums;white-space:nowrap;}
.hrange .record-track{flex:1;margin:0;}
.chip{display:inline-block;font-size:0.74rem;padding:0.08rem 0.5rem;border-radius:999px;
border:1px solid var(--border);white-space:nowrap;}
.chip.acc{border-color:var(--accent);}
.arr{display:inline-block;}

.panels{display:grid;grid-template-columns:repeat(auto-fit,minmax(250px,1fr));gap:0.75rem;margin-bottom:0.75rem;}
.panel{background:var(--panel);border:1px solid var(--border);border-radius:10px;padding:0.9rem;min-width:0;}
.panel.blk{margin-bottom:0.75rem;}
.panel h4{margin:0 0 0.5rem;font-size:0.85rem;color:var(--dim);text-transform:uppercase;letter-spacing:0.04em;}
.compass-wrap{display:flex;flex-direction:column;align-items:center;}
.compass-readout{text-align:center;margin-top:0.4rem;font-family:ui-monospace,Consolas,monospace;
font-variant-numeric:tabular-nums;}
.compass-readout b{font-size:1.2rem;}
.compass-readout .dim{font-size:0.8rem;}
.kv{display:flex;justify-content:space-between;align-items:baseline;gap:0.75rem;padding:0.36rem 0;
font-size:0.88rem;border-top:1px solid var(--border);}
.kv:first-child{border-top:0;}
.kv>span{color:var(--dim);}
.kv b{font-family:ui-monospace,Consolas,monospace;font-variant-numeric:tabular-nums;font-weight:600;text-align:right;white-space:nowrap;}
.kv b.txt{font-family:-apple-system,'Segoe UI',Roboto,sans-serif;white-space:normal;}
.kv b .chip{font-family:-apple-system,'Segoe UI',Roboto,sans-serif;font-weight:600;margin-left:0.3rem;}

#rfList{display:grid;grid-template-columns:repeat(auto-fill,minmax(290px,1fr));gap:0.6rem;}
.rf{border:1px solid var(--border);border-radius:8px;padding:0.6rem 0.75rem;font-size:0.85rem;}
.rf-head{display:flex;justify-content:space-between;align-items:baseline;gap:0.2rem 0.6rem;flex-wrap:wrap;}
.rf-meta,.rf-vals,.rf-src{display:flex;flex-wrap:wrap;align-items:center;gap:0.3rem 0.8rem;margin-top:0.45rem;}
.rf-vals{font-family:ui-monospace,Consolas,monospace;font-variant-numeric:tabular-nums;}
.rf-src{font-size:0.8rem;gap:0.3rem;}
.sig{width:16px;height:13px;vertical-align:-1px;color:var(--accent);}
.st{text-decoration:line-through;color:var(--dim);}

.record-row{padding:0.45rem 0;border-top:1px solid var(--border);}
.xt{overflow-x:auto;}.xt table{border-collapse:collapse;width:100%;font-size:.9em;}.xt td,.xt th{padding:.2rem .45rem;text-align:right;white-space:nowrap;}.xt th:first-child,.xt td:first-child{text-align:left;}.xt tr+tr td{border-top:1px solid var(--grid,#8883);}
#records{display:grid;grid-template-columns:repeat(auto-fill,minmax(240px,1fr));column-gap:1.5rem;}
.record-head{display:flex;justify-content:space-between;font-size:0.85rem;}
.record-head b{font-family:ui-monospace,Consolas,monospace;font-variant-numeric:tabular-nums;}
.record-track{position:relative;height:6px;border-radius:3px;background:var(--border);margin:0.35rem 0;}
.record-fill{position:absolute;top:-3px;width:10px;height:12px;border-radius:3px;
transform:translateX(-50%);border:2px solid var(--panel);}
.record-minmax{display:flex;justify-content:space-between;font-size:0.72rem;color:var(--dim);}

.chart{background:var(--panel);border:1px solid var(--border);border-radius:10px;
padding:0.75rem 0.75rem 0.5rem;margin-bottom:0.9rem;}
.chart h4{margin:0 0 0.4rem;font-size:0.85rem;color:var(--dim);text-transform:uppercase;letter-spacing:0.04em;}
canvas.trend{width:100%;height:170px;display:block;cursor:crosshair;touch-action:pan-y;}
.chart{position:relative;}
.tip{position:absolute;display:none;pointer-events:none;z-index:2;background:var(--panel);
border:1px solid var(--border);border-radius:8px;padding:0.45rem 0.6rem;font-size:0.78rem;
box-shadow:0 6px 18px rgba(0,0,0,0.18);white-space:nowrap;}
.tip .when{color:var(--dim);margin-bottom:0.3rem;}
.tip .row{display:flex;align-items:center;gap:0.4rem;line-height:1.5;}
.tip .sw{width:0.6rem;height:0.6rem;border-radius:50%;flex:none;}
.tip b{font-family:ui-monospace,Consolas,monospace;font-variant-numeric:tabular-nums;margin-left:auto;padding-left:0.9rem;}
.chart .rm{position:absolute;top:0.55rem;right:0.6rem;border:1px solid transparent;background:none;color:var(--dim);
border-radius:6px;padding:0 0.4rem;font-size:0.95rem;line-height:1.4;cursor:pointer;opacity:0.55;}
.chart .rm:hover,.chart .rm:focus-visible,.chart.rmsel .rm{opacity:1;border-color:var(--border);}
.chart.rmsel canvas.trend{cursor:col-resize;touch-action:none;}
.rmband{position:absolute;pointer-events:none;background:rgba(192,57,43,0.22);border-left:1px solid var(--bad);border-right:1px solid var(--bad);}
.rmbox{position:absolute;z-index:3;left:50%;transform:translateX(-50%);top:2.3rem;width:max-content;max-width:calc(100% - 1rem);
background:var(--panel);border:1px solid var(--bad);border-radius:8px;padding:0.55rem 0.75rem;font-size:0.82rem;
box-shadow:0 6px 18px rgba(0,0,0,0.25);}
.rmbox .note,.rmbox .err{margin-top:0.3rem;color:var(--dim);}
.rmbox .err{color:var(--bad);}
.rmbox .acts{margin-top:0.5rem;display:flex;flex-wrap:wrap;gap:0.4rem;align-items:center;}
</style>
</head>
<body>
<nav>
  <a href="/" class="on" data-i18n="navDashboard">Dashboard</a><a href="/status" data-i18n="navStatus">Status</a><a href="/api/log" data-i18n="navLog">Log</a><a href="/api/settings" data-i18n="navSettings">Settings</a><a href="/help" data-i18n="navHelp">Help / Documentation</a>
  <select id="lang" aria-label="Language"></select>
</nav>
<div class="head"><h3 data-i18n="heading">Weather station</h3><span class="sub"><span id="updated"></span><span id="liveBadge" class="live" hidden></span></span></div>
<div class="toolbar">
  <div class="seg" id="range" role="group" aria-label="Time range"><button data-range="24h" data-i18n="range24h">24h</button><button data-range="7d" data-i18n="range7d">7 days</button><button data-range="30d" data-i18n="range30d" hidden>30 days</button><button data-range="1y" data-i18n="range1y" hidden>1 year</button></div>
  <button id="timeMode" data-i18n="timeAbsolute">Time: Absolute</button>
  <select id="autoRefresh" aria-label="Auto-refresh interval"></select>
  <button id="csvBtn" data-i18n="csvExport" title="CSV">Export CSV</button>
  <button id="units" data-i18n="unitsMetric">Units: Metric</button>
  <button id="theme" data-i18n="toggleTheme">Toggle theme</button>
</div>
<div class="hnav" id="hnav">
  <button id="hPrev" data-i18n="earlier">&#9664; Earlier</button><span class="win" id="hWin" aria-live="polite"></span><button id="hNext" data-i18n="later">Later &#9654;</button><button id="hNow" data-i18n="nowBtn">Now</button>
  <label><input type="checkbox" id="hCmp"><span data-i18n="compare">Compare with previous period</span></label>
  <span class="dim" id="hClockNote" data-i18n="noClock" hidden>Node clock not set - earlier periods unavailable</span>
  <span class="lg" id="hLegend" hidden><i></i><span data-i18n="cmpThis">This period</span><i class="prev"></i><span id="hPrevTxt"></span></span>
</div>
<div id="offline" class="alerts" role="status" style="display:none"></div>
<div id="alerts" class="alerts" role="status" aria-live="polite" style="display:none"></div>
<p id="empty" data-i18n="loading">Loading...</p>

<div id="sensorView" hidden>
  <a href="#" class="back" id="svBack" data-i18n="svBack">&larr; Dashboard</a>
  <div id="svBody"></div>
</div>
<div id="top" class="top mainonly"><div id="cards" class="cards"></div></div>

<div class="panels mainonly">
  <div class="panel compass-wrap" id="windPanel">
    <h4 data-i18n="wind">Wind</h4>
    <canvas id="compass" width="220" height="220" role="img" aria-label="Wind" style="width:100%;max-width:220px;height:auto;"></canvas>
    <div class="compass-readout" id="compassText"></div>
  </div>
  <div class="panel" id="todayPanel" style="display:none"><h4 data-i18n="todayGlance">Today at a glance</h4><div id="todayList"></div></div>
  <div class="panel" id="rainPanel" style="display:none"><h4 data-i18n="rain">Rain</h4><div id="rainList"></div></div>
  <div class="panel" id="astroPanel" style="display:none"><h4 data-i18n="astro">Sun &amp; moon</h4><div id="astroList"></div></div>
  <div class="panel" id="morePanel" style="display:none"><h4 data-i18n="more">Derived values</h4><div id="moreList"></div></div>
  <div class="panel" id="sysPanel" style="display:none"><h4 data-i18n="system">System</h4><div id="sysList"></div></div>
</div>
<div class="panel blk mainonly" id="xtPanel" style="display:none"><h4 data-i18n="xt">Records</h4><div class="xt" id="xtList"></div></div>
<div class="panel blk mainonly" id="rfPanel" style="display:none">
  <h4 data-i18n="rfSensors">Wireless sensors</h4>
  <div id="rfList"></div><div id="rfBoard" class="rf-src"></div>
</div>
<div class="panel blk mainonly" id="bdPanel" style="display:none">
  <h4 data-i18n="onBoard">On-board sensors</h4>
  <div id="bdList"></div>
</div>

<div class="head sec" id="histHead"><h3 data-i18n="history">Measurement history</h3><span class="sub" id="coverage"></span></div>
<div class="panel blk mainonly" id="recPanel">
  <h4 data-i18n="records">Chart range (min &middot; avg &middot; max)</h4>
  <div id="records"></div>
</div>
<div id="charts"></div>

<script>
// Storage may throw (blocked site data, some kiosk views): the page must work without it
function lsGet(k) { try { return localStorage.getItem(k); } catch (e) { return null; } }
function lsSet(k, v) { try { localStorage.setItem(k, v); } catch (e) {} }
(function () {
  var root = document.documentElement;
  var stored = lsGet('wnTheme');
  if (stored) root.setAttribute('data-theme', stored);
  document.getElementById('theme').addEventListener('click', function () {
    var dark = matchMedia('(prefers-color-scheme: dark)').matches;
    var cur = root.getAttribute('data-theme') || (dark ? 'dark' : 'light');
    var next = cur === 'dark' ? 'light' : 'dark';
    root.setAttribute('data-theme', next);
    lsSet('wnTheme', next);
    if (lastHist) render(lastHist, lastCurrent);   // canvases read the theme colours at draw time
  });
})();

// --- Localization (en/de/fr/es/pt): this page's own text only, the JSON stays language-neutral ---
var I18N = {
  en: { navDashboard:'Dashboard', navStatus:'Status', navLog:'Log', navSettings:'Settings', navHelp:'Help / Documentation',
        heading:'Weather station', history:'Measurement history', buffered:'of history buffered', loading:'Loading...',
        noHistory:'No history yet — check back after the next measurement cycle.',
        toggleTheme:'Toggle theme', range24h:'24h', range7d:'7 days',
        timeAbsolute:'Time: Absolute', timeRelative:'Time: Relative', agoTemplate:'{n} ago',
        refreshOff:'Off',
        unitsMetric:'Units: Metric', unitsImperial:'Units: Imperial',
        temperature:'Temperature', humidity:'Humidity', pressure:'Pressure', pressureQnh:'Pressure (QNH)',
        uvVoltage:'UV sensor voltage', uvIndex:'UV index', sunUv:'Sun & UV',
        wind:'Wind', windChart:'Wind speed / gust', rainRate:'Rain rate', rainAmount:'Rain amount', battery:'Battery',
        ds18b20:'Ext. temp', ds18b20Chart:'External temperature sensors',
        probe0:'Sensor 1', probe1:'Sensor 2', probe2:'Sensor 3',
        gust:'Gust', speed:'Speed', min:'Min', max:'Max', records:'Chart range (min · avg · max)',
        noData:'No data yet', noDataShort:'no data', from:'from',
        failedLoad:'Failed to load history: ',
        feelsLike:'Feels like', dewPoint:'Dew point', today:'today', per3h:'/ 3 h',
        direction:'Direction', dirs:['N','E','S','W'] },
  de: { navDashboard:'Dashboard', navStatus:'Status', navLog:'Protokoll', navSettings:'Einstellungen', navHelp:'Hilfe / Dokumentation',
        heading:'Wetterstation', history:'Messverlauf', buffered:'Verlauf gespeichert', loading:'Lädt...',
        noHistory:'Noch keine Daten — nach dem nächsten Messzyklus wieder vorbeischauen.',
        toggleTheme:'Darstellung wechseln', range24h:'24h', range7d:'7 Tage',
        timeAbsolute:'Zeit: Absolut', timeRelative:'Zeit: Relativ', agoTemplate:'vor {n}',
        refreshOff:'Aus',
        unitsMetric:'Einheiten: Metrisch', unitsImperial:'Einheiten: Imperial',
        temperature:'Temperatur', humidity:'Luftfeuchte', pressure:'Luftdruck', pressureQnh:'Luftdruck (QNH)',
        uvVoltage:'UV-Sensorspannung', uvIndex:'UV-Index', sunUv:'Sonne & UV',
        wind:'Wind', windChart:'Windgeschwindigkeit / Böen', rainRate:'Regenrate', rainAmount:'Niederschlag', battery:'Batterie',
        ds18b20:'Außentemp.', ds18b20Chart:'Externe Temperatursensoren',
        probe0:'Sensor 1', probe1:'Sensor 2', probe2:'Sensor 3',
        gust:'Böe', speed:'Geschwindigkeit', min:'Min', max:'Max', records:'Diagrammzeitraum (Min · Ø · Max)',
        noData:'Noch keine Daten', noDataShort:'keine Daten', from:'aus',
        failedLoad:'Verlauf konnte nicht geladen werden: ',
        feelsLike:'Gefühlt', dewPoint:'Taupunkt', today:'heute', per3h:'/ 3 h',
        direction:'Richtung', dirs:['N','O','S','W'] },
  fr: { navDashboard:'Tableau de bord', navStatus:'État', navLog:'Journal', navSettings:'Paramètres', navHelp:'Aide / Documentation',
        heading:'Station météo', history:'Historique des mesures', buffered:"d'historique en mémoire", loading:'Chargement...',
        noHistory:'Pas encore de données — revenez après le prochain cycle de mesure.',
        toggleTheme:'Changer le thème', range24h:'24h', range7d:'7 jours',
        timeAbsolute:'Heure : Absolue', timeRelative:'Heure : Relative', agoTemplate:'il y a {n}',
        refreshOff:'Désactivé',
        unitsMetric:'Unités : Métrique', unitsImperial:'Unités : Impérial',
        temperature:'Température', humidity:'Humidité', pressure:'Pression', pressureQnh:'Pression (QNH)',
        uvVoltage:'Tension du capteur UV', uvIndex:'Indice UV', sunUv:'Soleil & UV',
        wind:'Vent', windChart:'Vitesse du vent / rafales', rainRate:'Intensité de pluie', rainAmount:'Quantité de pluie', battery:'Batterie',
        ds18b20:'Temp. ext.', ds18b20Chart:'Sondes de température externes',
        probe0:'Capteur 1', probe1:'Capteur 2', probe2:'Capteur 3',
        gust:'Rafale', speed:'Vitesse', min:'Min', max:'Max', records:'Période du graphique (min · moy · max)',
        noData:'Pas encore de données', noDataShort:'aucune donnée', from:'de',
        failedLoad:"Échec du chargement de l'historique : ",
        feelsLike:'Ressenti', dewPoint:'Point de rosée', today:'aujourd\'hui', per3h:'/ 3 h',
        direction:'Direction', dirs:['N','E','S','O'] },
  es: { navDashboard:'Panel', navStatus:'Estado', navLog:'Registro', navSettings:'Ajustes', navHelp:'Ayuda / Documentación',
        heading:'Estación meteorológica', history:'Historial de mediciones', buffered:'de historial almacenado', loading:'Cargando...',
        noHistory:'Aún no hay datos — vuelve después del próximo ciclo de medición.',
        toggleTheme:'Cambiar tema', range24h:'24h', range7d:'7 días',
        timeAbsolute:'Hora: Absoluta', timeRelative:'Hora: Relativa', agoTemplate:'hace {n}',
        refreshOff:'Desactivado',
        unitsMetric:'Unidades: Métrico', unitsImperial:'Unidades: Imperial',
        temperature:'Temperatura', humidity:'Humedad', pressure:'Presión', pressureQnh:'Presión (QNH)',
        uvVoltage:'Voltaje del sensor UV', uvIndex:'Índice UV', sunUv:'Sol y UV',
        wind:'Viento', windChart:'Velocidad del viento / rachas', rainRate:'Intensidad de lluvia', rainAmount:'Cantidad de lluvia', battery:'Batería',
        ds18b20:'Temp. ext.', ds18b20Chart:'Sensores de temperatura externos',
        probe0:'Sensor 1', probe1:'Sensor 2', probe2:'Sensor 3',
        gust:'Racha', speed:'Velocidad', min:'Mín', max:'Máx', records:'Periodo del gráfico (mín · media · máx)',
        noData:'Aún no hay datos', noDataShort:'sin datos', from:'desde',
        failedLoad:'No se pudo cargar el historial: ',
        feelsLike:'Sensación', dewPoint:'Punto de rocío', today:'hoy', per3h:'/ 3 h',
        direction:'Dirección', dirs:['N','E','S','O'] },
  pt: { navDashboard:'Painel', navStatus:'Estado', navLog:'Registro', navSettings:'Configurações', navHelp:'Ajuda / Documentação',
        heading:'Estação meteorológica', history:'Histórico de medições', buffered:'de histórico armazenado', loading:'Carregando...',
        noHistory:'Ainda sem dados — volte após o próximo ciclo de medição.',
        toggleTheme:'Alternar tema', range24h:'24h', range7d:'7 dias',
        timeAbsolute:'Hora: Absoluta', timeRelative:'Hora: Relativa', agoTemplate:'há {n}',
        refreshOff:'Desativado',
        unitsMetric:'Unidades: Métrico', unitsImperial:'Unidades: Imperial',
        temperature:'Temperatura', humidity:'Umidade', pressure:'Pressão', pressureQnh:'Pressão (QNH)',
        uvVoltage:'Tensão do sensor UV', uvIndex:'Índice UV', sunUv:'Sol e UV',
        wind:'Vento', windChart:'Velocidade do vento / rajadas', rainRate:'Intensidade de chuva', rainAmount:'Quantidade de chuva', battery:'Bateria',
        ds18b20:'Temp. ext.', ds18b20Chart:'Sensores de temperatura externos',
        probe0:'Sensor 1', probe1:'Sensor 2', probe2:'Sensor 3',
        gust:'Rajada', speed:'Velocidade', min:'Mín', max:'Máx', records:'Período do gráfico (mín · média · máx)',
        noData:'Ainda sem dados', noDataShort:'sem dados', from:'de',
        failedLoad:'Falha ao carregar histórico: ',
        feelsLike:'Sensação', dewPoint:'Ponto de orvalho', today:'hoje', per3h:'/ 3 h',
        direction:'Direção', dirs:['N','E','S','O'] }
};
// Dashboard strings; ptd/wt follow the order of PT_KEYS/WT_KEYS (device texts) below
Object.assign(I18N.en, { updated:'Updated', rain:'Rain', last1h:'Last hour', last24h:'Last 24 h', todayCap:'Today',
  yesterday:'Yesterday', week:'This week', month:'This month', year:'This year', sinceStart:'Since start', lastRain:'Last rain',
  more:'Derived values', cloudBase:'Cloud base', vpd:'Vapour pressure deficit', tempTrend:'Temperature trend',
  pressTrend:'Pressure change', pressureAbs:'Station pressure', light:'Illuminance', sunToday:'Sunshine today',
  sunYesterday:'Sunshine yesterday', uvLv:['low','moderate','high','very high','extreme'],
  frost:'Frost risk', fog:'Fog risk', sultry:'Sultry', rfLow:'Wireless sensor battery low',
  rfSensors:'Wireless sensors', batOk:'Battery OK', batLow:'Battery low', rxPct:'Reception', rxPoor:'reception poor', idCollision:'Two sensors are sending with this ID – values are mixed.', idCollisionFix:'Fix: re-insert the battery of your sensor (it gets a new radio ID) and re-bind it under Settings → Sensors.', supercap:'Supercap', stale:'no update for > 5 min',
  supplies:'Provides', onBoard:'On-board sensors', channel:'Ch',
  stKinds:['Sensor array','Thermo-hygro sensor','Pool thermometer','Soil sensor','Leak sensor','Lightning sensor','Rain gauge','Air quality sensor','Sensor','Temperature probe','Black globe thermometer','Leaf wetness sensor','Indoor sensor (temperature, humidity, pressure)','Outdoor sensor (temperature, humidity)','Distance sensor'],
  leak:'Leak!', dry:'Dry', leafWet:'Leaf wetness', usbPower:'USB power', est:'est.', soil:'Soil moisture', lightning:'Lightning', rainHour:'Rain per hour', rainDay:'Rain per day',
  srcNames:{ tempHum:'Temp/Hum', wind:'Wind', rain:'Rain', uv:'UV', light:'Light', pressure:'Pressure' },
  system:'System', cpuTemp:'CPU temperature', solar:'Solar', victron:'Victron battery', yieldToday:'Yield today',
  heater:'Heater', fan:'Fan', on:'on', off:'off', stalled:'stalled', auxIn:'AUX input', auxPulses:'AUX pulses', wind2:'Wind 2',
  ptd:['falling very rapidly','falling quickly','falling','falling slowly','steady','rising slowly','rising','rising quickly','rising very rapidly'],
  wt:['improving','worsening','storm warning','settled','unsettled','no change'] });
Object.assign(I18N.de, { updated:'Aktualisiert', rain:'Regen', last1h:'Letzte Stunde', last24h:'Letzte 24 h', todayCap:'Heute',
  yesterday:'Gestern', week:'Diese Woche', month:'Dieser Monat', year:'Dieses Jahr', sinceStart:'Seit Start', lastRain:'Letzter Regen',
  more:'Abgeleitete Werte', cloudBase:'Wolkenuntergrenze', vpd:'Dampfdruckdefizit', tempTrend:'Temperaturtrend',
  pressTrend:'Druckänderung', pressureAbs:'Stationsdruck', light:'Beleuchtungsstärke', sunToday:'Sonnenschein heute',
  sunYesterday:'Sonnenschein gestern', uvLv:['niedrig','mäßig','hoch','sehr hoch','extrem'],
  frost:'Frostgefahr', fog:'Nebelgefahr', sultry:'Schwül', rfLow:'Funksensor-Batterie schwach',
  rfSensors:'Funksensoren', batOk:'Batterie OK', batLow:'Batterie schwach', rxPct:'Empfang', rxPoor:'Empfang schlecht', idCollision:'Zwei Sensoren senden mit dieser ID – die Werte sind vermischt.', idCollisionFix:'Abhilfe: die Batterie Ihres Sensors neu einlegen (er bekommt eine neue Funk-ID) und ihn unter Einstellungen → Sensoren neu zuordnen.', supercap:'Superkondensator', stale:'seit > 5 min kein Update',
  supplies:'Liefert', onBoard:'Sensoren an der Platine', channel:'Kanal',
  stKinds:['Außenkombisensor','Thermo-Hygro-Sensor','Poolthermometer','Bodensensor','Leckagesensor','Blitzsensor','Regenmesser','Luftqualitätssensor','Sensor','Temperaturfühler','Schwarzkugelthermometer','Blattnässesensor','Innensensor (Temperatur, Feuchte, Luftdruck)','Außensensor (Temperatur, Feuchte)','Abstandssensor'],
  leak:'Leck!', dry:'Trocken', leafWet:'Blattnässe', usbPower:'USB-Versorgung', est:'gesch.', soil:'Bodenfeuchte', lightning:'Blitze', rainHour:'Niederschlag pro Stunde', rainDay:'Niederschlag pro Tag',
  srcNames:{ tempHum:'Temp./Feuchte', wind:'Wind', rain:'Regen', uv:'UV', light:'Licht', pressure:'Luftdruck' },
  system:'System', cpuTemp:'CPU-Temperatur', solar:'Solar', victron:'Victron-Batterie', yieldToday:'Ertrag heute',
  heater:'Heizung', fan:'Lüfter', on:'an', off:'aus', stalled:'blockiert', auxIn:'AUX-Eingang', auxPulses:'AUX-Impulse', wind2:'Wind 2',
  ptd:['fällt sehr stark','fällt stark','fällt','fällt langsam','gleichbleibend','steigt langsam','steigt','steigt stark','steigt sehr stark'],
  wt:['Besserung','Verschlechterung','Sturmwarnung','beständig','unbeständig','keine Änderung'] });
Object.assign(I18N.fr, { updated:'Mis à jour', rain:'Pluie', last1h:'Dernière heure', last24h:'Dernières 24 h', todayCap:"Aujourd'hui",
  yesterday:'Hier', week:'Cette semaine', month:'Ce mois', year:'Cette année', sinceStart:'Depuis le démarrage', lastRain:'Dernière pluie',
  more:'Valeurs dérivées', cloudBase:'Base des nuages', vpd:'Déficit de pression de vapeur', tempTrend:'Tendance température',
  pressTrend:'Variation de pression', pressureAbs:'Pression station', light:'Éclairement', sunToday:"Ensoleillement aujourd'hui",
  sunYesterday:'Ensoleillement hier', uvLv:['faible','modéré','élevé','très élevé','extrême'],
  frost:'Risque de gel', fog:'Risque de brouillard', sultry:'Temps lourd', rfLow:'Pile du capteur radio faible',
  rfSensors:'Capteurs sans fil', batOk:'Pile OK', batLow:'Pile faible', rxPct:'Réception', rxPoor:'réception faible', idCollision:'Deux capteurs émettent avec cet ID – les valeurs sont mélangées.', idCollisionFix:'Solution : réinsérer la pile de votre capteur (il reçoit un nouvel ID radio) et le réassocier sous Paramètres → Capteurs.', supercap:'Supercondensateur', stale:'pas de mise à jour depuis > 5 min',
  supplies:'Fournit', onBoard:'Capteurs de la carte', channel:'Canal',
  stKinds:['Capteur combiné extérieur','Thermo-hygromètre','Thermomètre de piscine','Capteur de sol','Détecteur de fuite','Détecteur de foudre','Pluviomètre',"Capteur de qualité de l'air",'Capteur','Sonde de température','Thermomètre à globe noir',"Capteur d'humectation foliaire",'Capteur intérieur (température, humidité, pression)','Capteur extérieur (température, humidité)','Capteur de distance'],
  leak:'Fuite !', dry:'Sec', leafWet:'Humectation foliaire', usbPower:'Alimentation USB', est:'est.', soil:'Humidité du sol', lightning:'Foudre', rainHour:'Pluie par heure', rainDay:'Pluie par jour',
  srcNames:{ tempHum:'Temp./Hum.', wind:'Vent', rain:'Pluie', uv:'UV', light:'Lumière', pressure:'Pression' },
  system:'Système', cpuTemp:'Température CPU', solar:'Solaire', victron:'Batterie Victron', yieldToday:"Production aujourd'hui",
  heater:'Chauffage', fan:'Ventilateur', on:'marche', off:'arrêt', stalled:'bloqué', auxIn:'Entrée AUX', auxPulses:'Impulsions AUX', wind2:'Vent 2',
  ptd:['baisse très rapide','baisse rapide','en baisse','baisse lente','stable','hausse lente','en hausse','hausse rapide','hausse très rapide'],
  wt:['amélioration','dégradation','alerte tempête','stable','instable','pas de changement'] });
Object.assign(I18N.es, { updated:'Actualizado', rain:'Lluvia', last1h:'Última hora', last24h:'Últimas 24 h', todayCap:'Hoy',
  yesterday:'Ayer', week:'Esta semana', month:'Este mes', year:'Este año', sinceStart:'Desde el inicio', lastRain:'Última lluvia',
  more:'Valores derivados', cloudBase:'Base de nubes', vpd:'Déficit de presión de vapor', tempTrend:'Tendencia de temperatura',
  pressTrend:'Cambio de presión', pressureAbs:'Presión de estación', light:'Iluminancia', sunToday:'Sol hoy',
  sunYesterday:'Sol ayer', uvLv:['bajo','moderado','alto','muy alto','extremo'],
  frost:'Riesgo de helada', fog:'Riesgo de niebla', sultry:'Bochorno', rfLow:'Batería del sensor inalámbrico baja',
  rfSensors:'Sensores inalámbricos', batOk:'Batería OK', batLow:'Batería baja', rxPct:'Recepción', rxPoor:'recepción mala', idCollision:'Dos sensores emiten con este ID – los valores se mezclan.', idCollisionFix:'Solución: vuelva a colocar la pila de su sensor (recibe un nuevo ID de radio) y reasígnelo en Ajustes → Sensores.', supercap:'Supercondensador', stale:'sin actualizar > 5 min',
  supplies:'Aporta', onBoard:'Sensores de la placa', channel:'Canal',
  stKinds:['Sensor combinado exterior','Termohigrómetro','Termómetro de piscina','Sensor de suelo','Sensor de fugas','Sensor de rayos','Pluviómetro','Sensor de calidad del aire','Sensor','Sonda de temperatura','Termómetro de globo negro','Sensor de humectación foliar','Sensor interior (temperatura, humedad, presión)','Sensor exterior (temperatura, humedad)','Sensor de distancia'],
  leak:'¡Fuga!', dry:'Seco', leafWet:'Humectación foliar', usbPower:'Alimentación USB', est:'est.', soil:'Humedad del suelo', lightning:'Rayos', rainHour:'Lluvia por hora', rainDay:'Lluvia por día',
  srcNames:{ tempHum:'Temp./Hum.', wind:'Viento', rain:'Lluvia', uv:'UV', light:'Luz', pressure:'Presión' },
  system:'Sistema', cpuTemp:'Temperatura CPU', solar:'Solar', victron:'Batería Victron', yieldToday:'Producción hoy',
  heater:'Calefacción', fan:'Ventilador', on:'encendido', off:'apagado', stalled:'bloqueado', auxIn:'Entrada AUX', auxPulses:'Pulsos AUX', wind2:'Viento 2',
  ptd:['bajada muy rápida','bajada rápida','bajando','bajada lenta','estable','subida lenta','subiendo','subida rápida','subida muy rápida'],
  wt:['mejorando','empeorando','aviso de tormenta','estable','inestable','sin cambios'] });
Object.assign(I18N.pt, { updated:'Atualizado', rain:'Chuva', last1h:'Última hora', last24h:'Últimas 24 h', todayCap:'Hoje',
  yesterday:'Ontem', week:'Esta semana', month:'Este mês', year:'Este ano', sinceStart:'Desde o início', lastRain:'Última chuva',
  more:'Valores derivados', cloudBase:'Base das nuvens', vpd:'Déficit de pressão de vapor', tempTrend:'Tendência de temperatura',
  pressTrend:'Variação de pressão', pressureAbs:'Pressão da estação', light:'Iluminância', sunToday:'Sol hoje',
  sunYesterday:'Sol ontem', uvLv:['baixo','moderado','alto','muito alto','extremo'],
  frost:'Risco de geada', fog:'Risco de nevoeiro', sultry:'Abafado', rfLow:'Bateria do sensor sem fio fraca',
  rfSensors:'Sensores sem fio', batOk:'Bateria OK', batLow:'Bateria fraca', rxPct:'Receção', rxPoor:'receção fraca', idCollision:'Dois sensores estão a emitir com este ID – os valores estão misturados.', idCollisionFix:'Solução: volte a colocar a pilha do seu sensor (recebe um novo ID de rádio) e reassocie-o em Configurações → Sensores.', supercap:'Supercapacitor', stale:'sem atualização há > 5 min',
  supplies:'Fornece', onBoard:'Sensores da placa', channel:'Canal',
  stKinds:['Sensor combinado externo','Termo-higrômetro','Termômetro de piscina','Sensor de solo','Sensor de vazamento','Sensor de raios','Pluviômetro','Sensor de qualidade do ar','Sensor','Sonda de temperatura','Termômetro de globo negro','Sensor de molhamento foliar','Sensor interior (temperatura, umidade, pressão)','Sensor exterior (temperatura, umidade)','Sensor de distância'],
  leak:'Vazamento!', dry:'Seco', leafWet:'Molhamento foliar', usbPower:'Alimentação USB', est:'est.', soil:'Umidade do solo', lightning:'Raios', rainHour:'Chuva por hora', rainDay:'Chuva por dia',
  srcNames:{ tempHum:'Temp./Umid.', wind:'Vento', rain:'Chuva', uv:'UV', light:'Luz', pressure:'Pressão' },
  system:'Sistema', cpuTemp:'Temperatura da CPU', solar:'Solar', victron:'Bateria Victron', yieldToday:'Produção hoje',
  heater:'Aquecedor', fan:'Ventilador', on:'ligado', off:'desligado', stalled:'travado', auxIn:'Entrada AUX', auxPulses:'Pulsos AUX', wind2:'Vento 2',
  ptd:['queda muito rápida','queda rápida','caindo','queda lenta','estável','subida lenta','subindo','subida rápida','subida muito rápida'],
  wt:['melhorando','piorando','alerta de tempestade','estável','instável','sem mudança'] });
Object.assign(I18N.en, { live:"Live", liveTip:"Values arrive directly from the node as soon as a sensor sends", pollEvery:"every {d}", pollTip:"Live values unavailable (the node serves at most 3 open dashboards) - refreshing on a timer", ageS:"{n} s ago", ageM:"{n} min ago", ageH:"{n} h ago" });
Object.assign(I18N.de, { live:"Live", liveTip:"Werte kommen direkt vom Node, sobald ein Sensor sendet", pollEvery:"alle {d}", pollTip:"Live-Werte nicht verfügbar (der Node bedient höchstens 3 offene Dashboards) – Aktualisierung per Zeitgeber", ageS:"vor {n} s", ageM:"vor {n} min", ageH:"vor {n} h" });
Object.assign(I18N.fr, { live:"En direct", liveTip:"Les valeurs arrivent directement du nœud dès qu’un capteur émet", pollEvery:"toutes les {d}", pollTip:"Valeurs en direct indisponibles (le nœud sert au plus 3 tableaux de bord ouverts) – actualisation par minuterie", ageS:"il y a {n} s", ageM:"il y a {n} min", ageH:"il y a {n} h" });
Object.assign(I18N.es, { live:"En vivo", liveTip:"Los valores llegan directamente del nodo en cuanto un sensor envía", pollEvery:"cada {d}", pollTip:"Valores en vivo no disponibles (el nodo atiende como máximo 3 paneles abiertos) – actualización con temporizador", ageS:"hace {n} s", ageM:"hace {n} min", ageH:"hace {n} h" });
Object.assign(I18N.pt, { live:"Ao vivo", liveTip:"Os valores chegam diretamente do nó assim que um sensor envia", pollEvery:"a cada {d}", pollTip:"Valores ao vivo indisponíveis (o nó atende no máximo 3 painéis abertos) – atualização por temporizador", ageS:"há {n} s", ageM:"há {n} min", ageH:"há {n} h" });
Object.assign(I18N.en, { offline:'Offline – last data from {t}', counter:'Counter', lastStrike:'last', xt:'Records', allTime:'All time', astro:'Sun & moon', sunrise:'Sunrise', sunset:'Sunset', twilight:'Civil twilight',
  dayLength:'Day length', solarNoon:'Solar noon', sunElev:'Sun elevation', moonrise:'Moonrise', moonset:'Moonset', moonTransit:'Moon highest',
  moonPhase:'Moon', polarDay:'Sun up all day', polarNight:'Sun down all day', none:'none today',
  astroHint:'Sun and moon times need the location: setup wizard step 3 or Settings → Basics.',
  phases:['New moon','Waxing crescent','First quarter','Waxing gibbous','Full moon','Waning gibbous','Last quarter','Waning crescent'] });
Object.assign(I18N.de, { offline:'Offline – letzte Daten von {t}', counter:'Zählerstand', lastStrike:'zuletzt', xt:'Rekorde', allTime:'Allzeit', astro:'Sonne & Mond', sunrise:'Sonnenaufgang', sunset:'Sonnenuntergang', twilight:'Bürgerliche Dämmerung',
  dayLength:'Tageslänge', solarNoon:'Sonnenhöchststand', sunElev:'Sonnenhöhe', moonrise:'Mondaufgang', moonset:'Monduntergang', moonTransit:'Mondhöchststand',
  moonPhase:'Mond', polarDay:'Sonne geht nicht unter', polarNight:'Sonne geht nicht auf', none:'heute keiner',
  astroHint:'Sonnen- und Mondzeiten brauchen den Standort: Einrichtungsassistent Schritt 3 oder Einstellungen → Grundlagen.',
  phases:['Neumond','Zunehmende Sichel','Erstes Viertel','Zunehmender Mond','Vollmond','Abnehmender Mond','Letztes Viertel','Abnehmende Sichel'] });
Object.assign(I18N.fr, { offline:'Hors ligne – dernières données du {t}', counter:'Compteur', lastStrike:'dernier', xt:'Records', allTime:'Absolu', astro:'Soleil & lune', sunrise:'Lever du soleil', sunset:'Coucher du soleil', twilight:'Crépuscule civil',
  dayLength:'Durée du jour', solarNoon:'Midi solaire', sunElev:'Hauteur du soleil', moonrise:'Lever de la lune', moonset:'Coucher de la lune', moonTransit:'Lune au plus haut',
  moonPhase:'Lune', polarDay:'Soleil levé toute la journée', polarNight:'Soleil couché toute la journée', none:'aucun aujourd’hui',
  astroHint:'Les heures du soleil et de la lune nécessitent l’emplacement : assistant de configuration étape 3 ou Paramètres → Bases.',
  phases:['Nouvelle lune','Premier croissant','Premier quartier','Gibbeuse croissante','Pleine lune','Gibbeuse décroissante','Dernier quartier','Dernier croissant'] });
Object.assign(I18N.es, { offline:'Sin conexión – últimos datos del {t}', counter:'Contador', lastStrike:'último', xt:'Récords', allTime:'Histórico', astro:'Sol y luna', sunrise:'Salida del sol', sunset:'Puesta del sol', twilight:'Crepúsculo civil',
  dayLength:'Duración del día', solarNoon:'Mediodía solar', sunElev:'Altura del sol', moonrise:'Salida de la luna', moonset:'Puesta de la luna', moonTransit:'Luna en lo más alto',
  moonPhase:'Luna', polarDay:'Sol todo el día', polarNight:'Sin sol todo el día', none:'ninguna hoy',
  astroHint:'Las horas del sol y la luna necesitan la ubicación: asistente de configuración paso 3 o Ajustes → Básicos.',
  phases:['Luna nueva','Luna creciente','Cuarto creciente','Gibosa creciente','Luna llena','Gibosa menguante','Cuarto menguante','Luna menguante'] });
Object.assign(I18N.pt, { offline:'Offline – últimos dados de {t}', counter:'Contador', lastStrike:'último', xt:'Recordes', allTime:'Todos os tempos', astro:'Sol e lua', sunrise:'Nascer do sol', sunset:'Pôr do sol', twilight:'Crepúsculo civil',
  dayLength:'Duração do dia', solarNoon:'Meio-dia solar', sunElev:'Altura do sol', moonrise:'Nascer da lua', moonset:'Pôr da lua', moonTransit:'Lua no ponto mais alto',
  moonPhase:'Lua', polarDay:'Sol o dia todo', polarNight:'Sem sol o dia todo', none:'nenhum hoje',
  astroHint:'Os horários do sol e da lua precisam da localização: assistente de configuração passo 3 ou Configurações → Básico.',
  phases:['Lua nova','Lua crescente','Quarto crescente','Gibosa crescente','Lua cheia','Gibosa minguante','Quarto minguante','Lua minguante'] });
Object.assign(I18N.en, { todayGlance:'Today at a glance', tMinMax:'Min / max', peakGust:'Peak gust' });
Object.assign(I18N.de, { todayGlance:'Heute auf einen Blick', tMinMax:'Min / Max', peakGust:'Spitzenböe' });
Object.assign(I18N.fr, { todayGlance:"Aujourd'hui en bref", tMinMax:'Min / max', peakGust:'Rafale max' });
Object.assign(I18N.es, { todayGlance:'Hoy de un vistazo', tMinMax:'Mín / máx', peakGust:'Racha máx' });
Object.assign(I18N.en, { range30d:'30 days', range1y:'1 year', earlier:'◀ Earlier', later:'Later ▶', nowBtn:'Now', compare:'Compare with previous period', cmpThis:'This period', cmpPrev:'Previous period', cmpNone:'no data', rangeLabel:'Time range', band:'Min–max', noClock:'Node clock not set - earlier periods unavailable' });
Object.assign(I18N.de, { range30d:'30 Tage', range1y:'1 Jahr', earlier:'◀ Früher', later:'Später ▶', nowBtn:'Jetzt', compare:'Mit Vorperiode vergleichen', cmpThis:'Diese Periode', cmpPrev:'Vorperiode', cmpNone:'keine Daten', rangeLabel:'Zeitraum', band:'Min–Max', noClock:'Uhr des Knotens nicht gestellt - frühere Zeiträume nicht verfügbar' });
Object.assign(I18N.fr, { range30d:'30 jours', range1y:'1 an', earlier:'◀ Plus tôt', later:'Plus tard ▶', nowBtn:'Maintenant', compare:'Comparer à la période précédente', cmpThis:'Cette période', cmpPrev:'Période précédente', cmpNone:'pas de données', rangeLabel:'Période', band:'Min–max', noClock:"Horloge du nœud non réglée - périodes antérieures indisponibles" });
Object.assign(I18N.es, { range30d:'30 días', range1y:'1 año', earlier:'◀ Antes', later:'Después ▶', nowBtn:'Ahora', compare:'Comparar con el periodo anterior', cmpThis:'Este periodo', cmpPrev:'Periodo anterior', cmpNone:'sin datos', rangeLabel:'Periodo', band:'Mín–máx', noClock:'Reloj del nodo sin ajustar - periodos anteriores no disponibles' });
Object.assign(I18N.pt, { range30d:'30 dias', range1y:'1 ano', earlier:'◀ Antes', later:'Depois ▶', nowBtn:'Agora', compare:'Comparar com o período anterior', cmpThis:'Este período', cmpPrev:'Período anterior', cmpNone:'sem dados', rangeLabel:'Período', band:'Mín–máx', noClock:'Relógio do nó não acertado - períodos anteriores indisponíveis' });
Object.assign(I18N.en, { cardChart:'Open chart', lightChart:'Light / radiation', csvExport:'Export CSV', svBack:'\u2190 Dashboard', svOpen:'Open sensor page', svNone:'this wireless sensor is not currently received.', svCustomId:'Custom ID', svRadioId:'Radio ID', svModel:'Model / protocol', svHistMain:'History of the values this sensor supplies (value sources) and of its other recorded values.', svNoHist:'This sensor has no recorded value, so there is no history. To record one of its values, tick History on it:', svSettings:'Settings \u2192 Values' });
Object.assign(I18N.de, { cardChart:'Diagramm \u00f6ffnen', lightChart:'Licht / Strahlung', csvExport:'CSV exportieren', svBack:'\u2190 Dashboard', svOpen:'Sensorseite \u00f6ffnen', svNone:'dieser Funksensor wird derzeit nicht empfangen.', svCustomId:'Eigene ID', svRadioId:'Funk-ID', svModel:'Modell / Protokoll', svHistMain:'Verlauf der Werte, die dieser Sensor liefert (Wertquellen), und seiner weiteren aufgezeichneten Werte.', svNoHist:'Dieser Sensor hat keinen aufgezeichneten Wert, daher gibt es keinen Verlauf. Um einen seiner Werte aufzuzeichnen, hake dort Verlauf an:', svSettings:'Einstellungen \u2192 Werte' });
Object.assign(I18N.fr, { cardChart:'Ouvrir le graphique', lightChart:'Lumi\u00e8re / rayonnement', csvExport:'Exporter en CSV', svBack:'\u2190 Tableau de bord', svOpen:'Ouvrir la page du capteur', svNone:'ce capteur sans fil n\u2019est pas re\u00e7u actuellement.', svCustomId:'ID personnalis\u00e9', svRadioId:'ID radio', svModel:'Mod\u00e8le / protocole', svHistMain:'Historique des valeurs fournies par ce capteur (sources de valeurs) et de ses autres valeurs enregistr\u00e9es.', svNoHist:'Ce capteur n\u2019a aucune valeur enregistr\u00e9e, donc pas d\u2019historique. Pour enregistrer une de ses valeurs, cochez Historique :', svSettings:'Param\u00e8tres \u2192 Valeurs' });
Object.assign(I18N.es, { cardChart:'Abrir el gr\u00e1fico', lightChart:'Luz / radiaci\u00f3n', csvExport:'Exportar CSV', svBack:'\u2190 Panel', svOpen:'Abrir la p\u00e1gina del sensor', svNone:'este sensor inal\u00e1mbrico no se recibe actualmente.', svCustomId:'ID propio', svRadioId:'ID de radio', svModel:'Modelo / protocolo', svHistMain:'Historial de los valores que suministra este sensor (fuentes de valores) y de sus otros valores registrados.', svNoHist:'Este sensor no tiene ning\u00fan valor registrado, as\u00ed que no hay historial. Para registrar uno de sus valores, marque Historial:', svSettings:'Ajustes \u2192 Valores' });
Object.assign(I18N.pt, { cardChart:'Abrir o gr\u00e1fico', lightChart:'Luz / radia\u00e7\u00e3o', csvExport:'Exportar CSV', svBack:'\u2190 Painel', svOpen:'Abrir a p\u00e1gina do sensor', svNone:'este sensor sem fio n\u00e3o est\u00e1 a ser recebido neste momento.', svCustomId:'ID pr\u00f3prio', svRadioId:'ID de r\u00e1dio', svModel:'Modelo / protocolo', svHistMain:'Hist\u00f3rico dos valores que este sensor fornece (fontes de valores) e dos seus outros valores registados.', svNoHist:'Este sensor n\u00e3o tem nenhum valor registado, por isso n\u00e3o h\u00e1 hist\u00f3rico. Para registar um dos seus valores, marque Hist\u00f3rico:', svSettings:'Defini\u00e7\u00f5es \u2192 Valores' });
Object.assign(I18N.pt, { todayGlance:'Hoje num relance', tMinMax:'Mín / máx', peakGust:'Rajada máx' });
Object.assign(I18N.en, { netKind:'network sensor' });
Object.assign(I18N.de, { netKind:'Netzwerksensor' });
Object.assign(I18N.fr, { netKind:'capteur r\u00e9seau' });
Object.assign(I18N.es, { netKind:'sensor de red' });
Object.assign(I18N.pt, { netKind:'sensor de rede' });
Object.assign(I18N.en, { rmTitle:'Remove wrong values', rmHint:'Drag across the chart to mark the range to remove (Esc cancels).', rmConfirm:'Remove {what} from {from} to {to}? {n} points. This cannot be undone.', rmGo:'Remove', rmNo:'Cancel', rmNone:'No values in the marked range - mark another one.', rmDew:'The dew point follows the temperature.', rmWind:'Speed, gust and direction are removed together.', rmUv:'UV index and sensor voltage are removed together.', rmFail:'Could not remove: {e}' });
Object.assign(I18N.de, { rmTitle:'Falsche Werte entfernen', rmHint:'Über das Diagramm ziehen, um den zu entfernenden Bereich zu markieren (Esc bricht ab).', rmConfirm:'{what} von {from} bis {to} entfernen? {n} Punkte. Das lässt sich nicht rückgängig machen.', rmGo:'Entfernen', rmNo:'Abbrechen', rmNone:'Keine Werte im markierten Bereich - bitte einen anderen markieren.', rmDew:'Der Taupunkt folgt der Temperatur.', rmWind:'Geschwindigkeit, Böe und Richtung werden zusammen entfernt.', rmUv:'UV-Index und Sensorspannung werden zusammen entfernt.', rmFail:'Entfernen nicht möglich: {e}' });
Object.assign(I18N.fr, { rmTitle:'Supprimer les valeurs erronées', rmHint:'Faites glisser sur le graphique pour marquer la plage à supprimer (Échap annule).', rmConfirm:'Supprimer {what} de {from} à {to} ? {n} points. Cette action est irréversible.', rmGo:'Supprimer', rmNo:'Annuler', rmNone:'Aucune valeur dans la plage marquée - marquez-en une autre.', rmDew:'Le point de rosée suit la température.', rmWind:'Vitesse, rafale et direction sont supprimées ensemble.', rmUv:'L\'indice UV et la tension du capteur sont supprimés ensemble.', rmFail:'Suppression impossible : {e}' });
Object.assign(I18N.es, { rmTitle:'Eliminar valores erróneos', rmHint:'Arrastra sobre el gráfico para marcar el rango a eliminar (Esc cancela).', rmConfirm:'¿Eliminar {what} de {from} a {to}? {n} puntos. No se puede deshacer.', rmGo:'Eliminar', rmNo:'Cancelar', rmNone:'No hay valores en el rango marcado - marca otro.', rmDew:'El punto de rocío sigue a la temperatura.', rmWind:'Velocidad, racha y dirección se eliminan juntas.', rmUv:'El índice UV y la tensión del sensor se eliminan juntos.', rmFail:'No se pudo eliminar: {e}' });
Object.assign(I18N.pt, { rmTitle:'Remover valores errados', rmHint:'Arraste sobre o gráfico para marcar o intervalo a remover (Esc cancela).', rmConfirm:'Remover {what} de {from} a {to}? {n} pontos. Isto não pode ser desfeito.', rmGo:'Remover', rmNo:'Cancelar', rmNone:'Sem valores no intervalo marcado - marque outro.', rmDew:'O ponto de orvalho acompanha a temperatura.', rmWind:'Velocidade, rajada e direção são removidas em conjunto.', rmUv:'O índice UV e a tensão do sensor são removidos em conjunto.', rmFail:'Não foi possível remover: {e}' });
var SUPPORTED_LANGS = ['en', 'de', 'fr', 'es', 'pt'];
var LANG_NAMES = { en:'English', de:'Deutsch', fr:'Français', es:'Español', pt:'Português' };

// The device's Language setting ('' = Auto): cookie wnDev, set by the web
// server with the page (handleChartPage() - the page itself is a fixed,
// gzip-compressed file). Order: this browser's own choice (localStorage /
// cookie wnLang, shared with the status and settings pages), then the device
// setting, then the browser language.
var SERVER_LANG = (document.cookie.match(/(?:^|;\s*)wnDev=([a-z]{2})/) || [])[1] || '';
function setLangCookie(v) {
  try { document.cookie = 'wnLang=' + v + ';path=/;max-age=' + (v ? 31536000 : 0) + ';SameSite=Lax'; } catch (e) {}
}
function detectLang() {
  var stored = lsGet('wnLang');
  if (stored && SUPPORTED_LANGS.indexOf(stored) !== -1) { setLangCookie(stored); return stored; }
  if (SUPPORTED_LANGS.indexOf(SERVER_LANG) !== -1) return SERVER_LANG;
  var browserLang = (navigator.language || 'en').slice(0, 2).toLowerCase();
  return SUPPORTED_LANGS.indexOf(browserLang) !== -1 ? browserLang : 'en';
}
var lang = detectLang();
var pressQff = false;                                // /api/info measurement.pressureReduction: the node reduces with QFF
function t(key) {
  var v = (I18N[lang] || I18N.en)[key];
  if (v === undefined) v = I18N.en[key];
  if (pressQff && key === 'pressureQnh' && v) v = v.replace('QNH', 'QFF');
  return v === undefined ? key : v;
}
function translateStatic() {
  document.documentElement.lang = lang;
  document.querySelectorAll('[data-i18n]').forEach(function (el) {
    el.textContent = t(el.getAttribute('data-i18n'));
  });
}

(function () {
  var sel = document.getElementById('lang');
  SUPPORTED_LANGS.forEach(function (code) {
    var opt = document.createElement('option');
    opt.value = code;
    opt.textContent = LANG_NAMES[code];
    sel.appendChild(opt);
  });
  sel.value = lang;
  translateStatic();
  sel.addEventListener('change', function () {
    lang = sel.value;
    lsSet('wnLang', lang);
    setLangCookie(lang);   // the status and settings pages follow
    translateStatic();
    translateDynamicTitles();
    updateUnitsButtonLabel();
    updateRangeButtonLabel();
    updateTimeModeLabel();
    updateAutoRefreshOptions();
    updateUpdatedLabel();
    if (lastHist) render(lastHist, lastCurrent);
  });
})();

// --- Units (Metric/Imperial): client-side conversion, same formulas as units.cpp (see header note) ---
var unitPrefStored = lsGet('wnUnitPref');
var unitPref = unitPrefStored || 'metric'; // corrected to match the device on first-ever load, see render()
function convTemp(v, from, to) {
  if (v === null || v === undefined || from === to) return v;
  var c = from === 'F' ? (v - 32) / 1.8 : v;
  return to === 'F' ? c * 1.8 + 32 : c;
}
function convWind(v, from, to) {
  if (v === null || v === undefined || from === to) return v;
  var kmh = from === 'mph' ? v * 1.60934 : (from === 'm/s' ? v * 3.6 : v);
  return to === 'mph' ? kmh / 1.60934 : (to === 'm/s' ? kmh / 3.6 : kmh);
}
// mm<->in for both rain amounts (mm/in) and rates (mm/h, in/h): checked by prefix
function convMm(v, from, to) {
  if (v === null || v === undefined || from === to) return v;
  var isImpFrom = (from || '').indexOf('in') === 0, isImpTo = (to || '').indexOf('in') === 0;
  var mm = isImpFrom ? v * 25.4 : v;
  return isImpTo ? mm / 25.4 : mm;
}
function convPressure(v, from, to) {
  if (v === null || v === undefined || from === to) return v;
  var hpa = from === 'inHg' ? v * 33.8639 : v;
  return to === 'inHg' ? hpa / 33.8639 : hpa;
}
var UNIT_TARGETS = {
  metric:   { tempUnit: 'C', windUnit: 'm/s', rainRateUnit: 'mm/h', rainUnit: 'mm', pressureUnit: 'hPa', cloudBaseUnit: 'm' },
  imperial: { tempUnit: 'F', windUnit: 'mph',  rainRateUnit: 'in/h', rainUnit: 'in', pressureUnit: 'inHg', cloudBaseUnit: 'ft' }
};
// Array (history) or single number (/api/data)
function convField(v, from, to, fn) {
  if (Array.isArray(v)) return v.map(function (x) { return fn(x, from, to); });
  return fn(v, from, to);
}
function convKeys(out, raw, keys, from, to, fn) {
  keys.forEach(function (k) { if (raw[k] !== undefined) out[k] = convField(raw[k], from, to, fn); });
}
// dev: /api/history (its *Unit fields always exist) — units of the rfSensors values
function applyUnitPref(raw, dev) {
  var target = UNIT_TARGETS[unitPref];
  var out = Object.assign({}, raw);
  dev = dev || raw;
  if (raw.tempUnit && raw.tempUnit !== target.tempUnit) {
    // ds18b20_*: history arrays share tempUnit; dewPoint: computed client-side for the history
    convKeys(out, raw, ['temp', 'tempMin', 'tempMax', 'ds18b20_0', 'ds18b20_1', 'ds18b20_2', 'dewPoint', 'feelsLike',
                          'tempMinToday', 'tempMaxToday'], raw.tempUnit, target.tempUnit, convTemp);
    if (has(raw.tempTrend1h)) out.tempTrend1h = target.tempUnit === 'F' ? raw.tempTrend1h * 1.8 : raw.tempTrend1h / 1.8;   // a difference
    out.tempUnit = target.tempUnit;
  }
  // /api/data's ds18b20 array has its own ds18b20Unit (tempUnit only exists with a temperature source)
  if (raw.ds18b20Unit && raw.ds18b20Unit !== target.tempUnit) {
    out.ds18b20 = convField(raw.ds18b20, raw.ds18b20Unit, target.tempUnit, convTemp);
    out.ds18b20Unit = target.tempUnit;
  }
  if (raw.cpuTempUnit && raw.cpuTempUnit !== target.tempUnit) {
    out.cpuTemp = convTemp(raw.cpuTemp, raw.cpuTempUnit, target.tempUnit);
    out.cpuTempUnit = target.tempUnit;
  }
  if (raw.windUnit && raw.windUnit !== target.windUnit) {
    convKeys(out, raw, ['windSpeed', 'windGust', 'gustMaxToday'], raw.windUnit, target.windUnit, convWind);
    out.windUnit = target.windUnit;
  }
  if (raw.rainRateUnit && raw.rainRateUnit !== target.rainRateUnit) {
    out.rainRate = convField(raw.rainRate, raw.rainRateUnit, target.rainRateUnit, convMm);
    out.rainRateUnit = target.rainRateUnit;
  }
  if (raw.rainUnit && raw.rainUnit !== target.rainUnit) {
    // history buckets + /api/data's amounts, all in rainUnit
    convKeys(out, raw, ['rainMm', 'rain', 'rain1h', 'rain24h', 'rainToday', 'rainYesterday', 'rainWeek', 'rainMonth',
                        'rainYear', 'rainSinceStart'], raw.rainUnit, target.rainUnit, convMm);
    out.rainUnit = target.rainUnit;
  }
  if (raw.pressureUnit && raw.pressureUnit !== target.pressureUnit) {
    convKeys(out, raw, ['pressureQnh', 'pressMin', 'pressMax', 'pressureAbs', 'pressureTrend3h'], raw.pressureUnit, target.pressureUnit, convPressure);
    out.pressureUnit = target.pressureUnit;
  }
  if (raw.cloudBaseUnit && raw.cloudBaseUnit !== target.cloudBaseUnit) {
    out.cloudBase = raw.cloudBaseUnit === 'm' ? raw.cloudBase * 3.28084 : raw.cloudBase / 3.28084;
    out.cloudBaseUnit = target.cloudBaseUnit;
  }
  if (Array.isArray(raw.rfSensors)) {
    out.rfSensors = raw.rfSensors.map(function (s) {
      var o = Object.assign({}, s);
      o.temp = convTemp(s.temp, dev.tempUnit, target.tempUnit);
      o.windSpeed = convWind(s.windSpeed, dev.windUnit, target.windUnit);
      o.windGust = convWind(s.windGust, dev.windUnit, target.windUnit);
      ['rainTotal', 'rainToday', 'rain1h'].forEach(function (k) { o[k] = convMm(s[k], dev.rainUnit, target.rainUnit); });
      o.pressure = convPressure(s.pressure, dev.pressureUnit, target.pressureUnit);
      return o;
    });
  }
  return out;
}
function updateUnitsButtonLabel() {
  document.getElementById('units').textContent = t(unitPref === 'imperial' ? 'unitsImperial' : 'unitsMetric');
}
document.getElementById('units').addEventListener('click', function () {
  unitPref = unitPref === 'imperial' ? 'metric' : 'imperial';
  unitPrefStored = unitPref;
  lsSet('wnUnitPref', unitPref);
  updateUnitsButtonLabel();
  noFlash = true;
  if (lastHist) render(lastHist, lastCurrent);
});

// --- Time range 24h / 7d / 30d / 1y, pan (end=) and compare with the previous period ---
// Windows cover (end - range, end]; a past window never changes, so it is cached per range + end (+ res).
var RANGES = { '24h': { sec: 86400, bucket: 300, key: 'range24h' }, '7d': { sec: 604800, bucket: 3600, key: 'range7d' },
               '30d': { sec: 2592000, bucket: 7200, key: 'range30d' }, '1y': { sec: 31536000, bucket: 86400, key: 'range1y' } };
var HIST_MIN_MS = { '24h': 0, '7d': 60000, '30d': 120000, '1y': 600000 };   // re-fetch interval while viewing "now"
var timeRange = lsGet('wnRange');
if (!RANGES[timeRange]) timeRange = '24h';
var endSec = null;                                   // null = the window ends now
var compareOn = lsGet('wnCompare') === '1';
var clockOk = true;                                  // the node's clock is set (/api/info); past windows need it
var maxSpanSec = 0;                                  // how far back the node has tiers (/api/info history.tiers); 0 = old firmware
var histAnchorMs = 0, histRes = '', shownKey = '', lastHistFetchMs = 0, cmpEntry = null;
var histCache = {}, histCacheKeys = [], reqSeq = 0;
function nowEnd() { var b = RANGES[timeRange].bucket; return Math.floor(Date.now() / 1000 / b) * b; }
function winKey() { return timeRange + '|' + endSec; }
// /api/history carries one object per recorded value (values[], by reference); /api/dashboard says which values form which chart.
// The charts are built from both (buildCharts below). The cards, the compass and the sparklines read flat fields: histByValue()
// derives them from the station values and from the battery / UV-voltage / probe values of the default charts.
var STATION_FIELDS = {
  'station.temp': ['temp', 'tempMin', 'tempMax'], 'station.hum': ['humidityPct', 'humMin', 'humMax'],
  'station.qnh': ['pressureQnh', 'pressMin', 'pressMax'], 'station.wind': ['windSpeed'], 'station.gust': ['windGust'],
  'station.dir': ['windDirDeg'], 'station.rain': ['rainMm'], 'station.rain.rate': ['rainRate'],
  'station.dew': ['dewPoint'], 'station.uv': ['uvIndex'], 'station.lux': ['lightLux']
};
var STATION_UNITS = { 'station.temp': 'tempUnit', 'station.qnh': 'pressureUnit', 'station.wind': 'windUnit', 'station.rain': 'rainUnit', 'station.rain.rate': 'rainRateUnit' };
var DASH = { charts: [] }, dashText = '';
function unitCode(u) { return u === '\u00b0C' ? 'C' : u === '\u00b0F' ? 'F' : u; }
// the fixed cards' flat fields that are not station values: the first curve of the default charts "@battery" / "@uvVoltage", the probes of "@ds18b20Chart"
function dashRoleRefs() {
  var m = {};
  (DASH.charts || []).forEach(function (c) {
    var k = c.curves || [];
    if (c.title === '@battery' && k[0]) m.batteryVolt = k[0].ref;
    if (c.title === '@uvVoltage' && k[0]) m.uvSensorVolts = k[0].ref;
    if (c.title === '@ds18b20Chart') k.forEach(function (x, i) { if (i < 3) m['ds18b20_' + i] = x.ref; });
  });
  return m;
}
function histByValue(h) {
  if (!h.values) return h;
  var out = { apiVersion: h.apiVersion, range: h.range, res: h.res, bucketSec: h.bucketSec, nowEpoch: h.nowEpoch, ageSec: h.ageSec, values: h.values }, byRef = {};
  h.values.forEach(function (v) {
    byRef[v.ref] = v;
    var f = STATION_FIELDS[v.ref];
    if (!f) return;
    out[f[0]] = v.v;
    if (f[1] && v.min) { out[f[1]] = v.min; out[f[2]] = v.max; }
    if (STATION_UNITS[v.ref]) out[STATION_UNITS[v.ref]] = unitCode(v.unit);
  });
  var roles = dashRoleRefs();
  Object.keys(roles).forEach(function (k) { if (byRef[roles[k]]) out[k] = byRef[roles[k]].v; });
  return out;
}
// A value's unit as the node sends it -> the chosen unit system: { unit label, fn }
function unitConv(u) {
  var T = UNIT_TARGETS[unitPref], id = function (v) { return v; };
  if (u === '\u00b0C' || u === '\u00b0F') return { unit: '\u00b0' + T.tempUnit, fn: function (v) { return convTemp(v, u.slice(1), T.tempUnit); } };
  if (u === 'm/s' || u === 'km/h' || u === 'mph') return { unit: T.windUnit, fn: function (v) { return convWind(v, u, T.windUnit); } };
  if (u === 'mm/h' || u === 'in/h') return { unit: T.rainRateUnit, fn: function (v) { return convMm(v, u, T.rainRateUnit); } };
  if (u === 'mm' || u === 'in') return { unit: T.rainUnit, fn: function (v) { return convMm(v, u, T.rainUnit); } };
  if (u === 'hPa' || u === 'inHg') return { unit: T.pressureUnit, fn: function (v) { return convPressure(v, u, T.pressureUnit); } };
  return { unit: u || '', fn: id };
}
var LABEL_KEYS = { 'station.temp': 'temperature', 'station.hum': 'humidity', 'station.qnh': 'pressureQnh', 'station.dew': 'dewPoint', 'station.wind': 'speed',
                   'station.gust': 'gust', 'station.uv': 'uvIndex', 'station.lux': 'light', 'station.rain': 'rainAmount', 'station.rain.rate': 'rainRate', 'station.dir': 'direction' };
var AUTO_COLORS = ['#8e6fd1', '#d9822b', '#3f9b8c', '#c96fa8', '#5b8def', '#b5893a', '#4fae7a', '#d0443a'];
function curveOf(v, k, label) {
  var cv = unitConv(v.unit), dec = cv.unit.indexOf('in') === 0 ? 2 : v.decimals;
  var conv = function (a) { return (a || []).map(function (x) { return x === null || x === undefined ? null : cv.fn(x); }); };
  return { ref: v.ref, color: k.color, label: label, axis: k.axis ? 1 : 0, bars: !!k.bars, unit: cv.unit, decimals: dec, data: conv(v.v),
           lo: k.band && v.min ? conv(v.min) : null, hi: k.band && v.max ? conv(v.max) : null, conv: conv, cmp: null };
}
// An illuminance curve as solar radiation (W/m2 = lx / LUX_PER_WM2: parameter 70, else 126.7; the Sun & UV card uses the same) on the right axis:
// the lux curve stays on the left, both lines lie on top of each other, the right scale reads in W/m2 (TODO 72).
function solarCurveOf(c) {
  var f = function (a) { return (a || []).map(function (x) { return x === null || x === undefined ? null : x / LUX_PER_WM2; }); };
  return { ref: c.ref + '#wm2', color: '#e0b020', label: 'W/m\u00b2', axis: 1, bars: false, unit: 'W/m\u00b2', decimals: 0, data: f(c.data),
           lo: c.lo ? f(c.lo) : null, hi: c.hi ? f(c.hi) : null, conv: function (a) { return f(c.conv(a)); }, cmp: null, derived: true };
}
// The automatic title of a chart with an empty title: the quantity name when all curves share one quantity, else the curve labels
// joined. items: [{ q: quantity key of the value, label }]; tr = t.
var QUANTITY_TITLE = { temperature: 'temperature', humidity: 'humidity', pressure: 'pressure', wind_speed: 'wind', precipitation: 'rainAmount', precipitation_rate: 'rainRate' };
function chartAutoTitle(items, tr) {
  if (!items.length) return '';
  var q = items[0].q, k = QUANTITY_TITLE[q];
  if (k && items.every(function (x) { return x.q === q; })) return tr(k);
  return items.map(function (x) { return x.label; }).join(' \u00b7 ');
}
// A stored title: "@key" or "@key free text" = the translated key (plus the text), else the text
function chartTitleShow(title, tr) {
  if (title.charAt(0) !== '@') return title;
  var m = /^@(\S+)(?: (.*))?$/.exec(title);
  return m ? tr(m[1]) + (m[2] ? ' ' + m[2] : '') : title;
}
// The anchor of a dashboard chart: /#chart-<n> (the settings page links to it)
function chartAnchorId(id) { return /^d\d+$/.test(id) ? 'chart-' + id.slice(1) : ''; }
// /api/dashboard + /api/history -> [{ id, title, zero, curves: [{ ref, color, label, axis (0 left, 1 right), bars, unit, decimals, data, lo, hi, conv }] }]
// in the chosen unit system. sensorIid: the sensor page's sensor - its recorded values that no chart shows get a chart of their own.
function buildCharts(dash, hist, sensorIid) {
  var byRef = {}, used = {}, out = [];
  (hist.values || []).forEach(function (v) { byRef[v.ref] = v; });
  (dash.charts || []).forEach(function (dc, i) {
    var curves = [], items = [];
    (dc.curves || []).forEach(function (k) {
      used[k.ref] = true;
      var v = byRef[k.ref];
      if (v) {
        var label = LABEL_KEYS[k.ref] ? t(LABEL_KEYS[k.ref]) : (k.name || v.name);
        curves.push(curveOf(v, k, label));
        items.push({ q: v.quantity, label: label });
        if (v.unit === 'lx') curves.push(solarCurveOf(curves[curves.length - 1]));   // TODO 72: the same light in W/m2 on the right axis
      }
    });
    out.push({ id: 'd' + i, title: dc.title === '' ? chartAutoTitle(items, t) : chartTitleShow(dc.title, t), zero: !!dc.zero, curves: curves });
  });
  if (sensorIid) (hist.values || []).forEach(function (v) {
    if (used[v.ref] || v.ref.indexOf('@' + sensorIid + '.') !== 0) return;
    out.push({ id: 'x' + v.ref, title: v.name, zero: !!v.zero, curves: [curveOf(v, { color: AUTO_COLORS[out.length % AUTO_COLORS.length], axis: 0, bars: v.agg === 'sum', band: false }, v.name)] });
  });
  return out;
}
function loadDash() {
  return fetch('/api/dashboard').then(function (r) { return r.ok ? r.text() : null; }).then(function (txt) {
    if (txt && txt !== dashText) { dashText = txt; DASH = JSON.parse(txt); LUX_PER_WM2 = DASH.luxPerWm2 > 0 ? DASH.luxPerWm2 : 126.7; lastRenderSig = null; }
  }).catch(function () {});
}
var dashReady = loadDash();
function loadHist(range, end, res) {
  var key = range + '|' + end + '|' + res;
  if (end !== null && histCache[key]) return Promise.resolve(histCache[key]);
  var url = '/api/history?range=' + range + (end !== null ? '&end=' + end : '') + (res ? '&res=' + res : '');
  return fetch(url).then(function (r) { if (!r.ok) throw new Error('HTTP ' + r.status); return r.text(); }).then(function (txt) {
    var obj = histByValue(JSON.parse(txt));
    var e = { text: JSON.stringify(obj), ms: Date.now(), obj: obj };
    if (end !== null) {
      histCache[key] = e; histCacheKeys.push(key);
      if (histCacheKeys.length > 24) delete histCache[histCacheKeys.shift()];
    }
    return e;
  });
}
// The window before the shown one, same res (like with like); null when off / unavailable
function ensureCompare() {
  if (!compareOn || !histRes || !maxSpanSec || !clockOk) return Promise.resolve(null);
  var cend = (endSec === null ? nowEnd() : endSec) - RANGES[timeRange].sec, range = timeRange;
  return loadHist(range, cend, histRes).catch(function () { return null; });
}
function canEarlier() { return maxSpanSec > 0 && clockOk && (endSec === null ? nowEnd() : endSec) - RANGES[timeRange].sec > Date.now() / 1000 - maxSpanSec; }
function fmtDate(ms, withTime) {
  var d = new Date(ms), loc = LOCALES[lang] || 'en-US';
  if (timeRange === '1y') return d.toLocaleDateString(loc, { month: 'short', year: 'numeric' });
  return d.toLocaleDateString(loc, { day: 'numeric', month: 'short' }) +
         (withTime ? ' ' + d.toLocaleTimeString(loc, { hour: '2-digit', minute: '2-digit' }) : '');
}
function updateRangeButtonLabel() {
  document.querySelectorAll('#range button').forEach(function (b) {
    var r = b.getAttribute('data-range');
    b.textContent = t(RANGES[r].key);
    b.setAttribute('aria-pressed', r === timeRange ? 'true' : 'false');
    if (r === '30d' || r === '1y') b.hidden = !maxSpanSec;
  });
  document.getElementById('range').setAttribute('aria-label', t('rangeLabel'));
  document.getElementById('hnav').style.display = maxSpanSec ? '' : 'none';
  document.getElementById('hPrev').disabled = !canEarlier();
  document.getElementById('hNext').disabled = document.getElementById('hNow').disabled = endSec === null;
  document.getElementById('hCmp').checked = compareOn;
  document.getElementById('hCmp').disabled = !clockOk;
  document.getElementById('hClockNote').hidden = clockOk;
  document.getElementById('hLegend').hidden = !compareOn || !clockOk;
  var e = endSec === null ? Date.now() : endSec * 1000, st = e - RANGES[timeRange].sec * 1000;
  document.getElementById('hWin').textContent = endSec === null && timeRange !== '24h' ?
    fmtDate(st) + ' – ' + t('nowBtn') : fmtDate(st, timeRange === '24h') + ' – ' + fmtDate(e, timeRange === '24h');
}
function setView(range, end) {
  timeRange = range; endSec = end;
  lsSet('wnRange', timeRange);
  cmpEntry = null; noFlash = true;
  updateRangeButtonLabel();
  refresh(true);
}
document.getElementById('range').addEventListener('click', function (e) {
  var r = e.target.getAttribute && e.target.getAttribute('data-range');
  if (r && RANGES[r] && r !== timeRange) setView(r, null);
});
// dir -1 = earlier, +1 = later; reaching the present window goes back to "now"
function pan(dir) {
  var cur = endSec === null ? nowEnd() : endSec, nxt = cur + dir * RANGES[timeRange].sec;
  if (dir < 0 && !canEarlier()) return;
  if (dir > 0 && endSec === null) return;
  setView(timeRange, nxt >= nowEnd() ? null : nxt);
}
document.getElementById('hPrev').addEventListener('click', function () { pan(-1); });
document.getElementById('hNext').addEventListener('click', function () { pan(1); });
document.getElementById('hNow').addEventListener('click', function () { setView(timeRange, null); });
document.getElementById('hCmp').addEventListener('change', function () {
  compareOn = this.checked;
  lsSet('wnCompare', compareOn ? '1' : '0');
  updateRangeButtonLabel();
  var seq = ++reqSeq;
  ensureCompare().then(function (c) {
    if (seq !== reqSeq) return;
    cmpEntry = c; lastRenderSig = null;
    if (lastHist) render(lastHist, lastCurrent);
  });
});
// Swipe on the charts (touch): drag right = earlier, left = later; vertical scrolling is left alone
(function () {
  var sx = 0, sy = 0, el = document.getElementById('charts');
  el.addEventListener('touchstart', function (e) { sx = e.touches[0].clientX; sy = e.touches[0].clientY; }, { passive: true });
  el.addEventListener('touchend', function (e) {
    var dx = e.changedTouches[0].clientX - sx, dy = e.changedTouches[0].clientY - sy;
    if (!rm && maxSpanSec && Math.abs(dx) > 70 && Math.abs(dx) > 2 * Math.abs(dy)) pan(dx > 0 ? -1 : 1);
  }, { passive: true });
})();

// --- Chart x-axis: absolute (browser clock minus ageSec — the device has no NTP) or relative "ago" ---
var LOCALES = { en: 'en-US', de: 'de-DE', fr: 'fr-FR', es: 'es-ES', pt: 'pt-BR' };
var timeMode = lsGet('wnTimeMode') || 'absolute';
function updateTimeModeLabel() {
  document.getElementById('timeMode').textContent = t(timeMode === 'absolute' ? 'timeAbsolute' : 'timeRelative');
}
document.getElementById('timeMode').addEventListener('click', function () {
  timeMode = timeMode === 'absolute' ? 'relative' : 'absolute';
  lsSet('wnTimeMode', timeMode);
  updateTimeModeLabel();
  if (lastHist) render(lastHist, lastCurrent);
});

// --- Auto-refresh interval: fixed steps, "Off" (0) pauses ---
var REFRESH_STEPS_SEC = [0, 1, 5, 10, 30, 60];
var autoRefreshSec = parseInt(lsGet('wnAutoRefreshSec'), 10);
if (isNaN(autoRefreshSec) || REFRESH_STEPS_SEC.indexOf(autoRefreshSec) === -1) autoRefreshSec = 10;
var refreshTimer = null;
// durationLabel() is a hoisted function declaration further below
function refreshStepLabel(sec) { return sec === 0 ? t('refreshOff') : durationLabel(sec); }
(function () {
  var sel = document.getElementById('autoRefresh');
  REFRESH_STEPS_SEC.forEach(function (sec) {
    var opt = document.createElement('option');
    opt.value = sec;
    opt.textContent = refreshStepLabel(sec);
    sel.appendChild(opt);
  });
  sel.value = autoRefreshSec;
  sel.addEventListener('change', function () {
    autoRefreshSec = parseInt(sel.value, 10);
    lsSet('wnAutoRefreshSec', String(autoRefreshSec));
    applyAutoRefreshTimer();
    updateUpdatedLabel();
    if (autoRefreshSec > 0) { refresh(); sseOpen(); } else sseClose();
  });
})();
function updateAutoRefreshOptions() {
  var sel = document.getElementById('autoRefresh');
  for (var i = 0; i < sel.options.length; i++) {
    sel.options[i].textContent = refreshStepLabel(parseInt(sel.options[i].value, 10));
  }
}
function applyAutoRefreshTimer() {
  if (refreshTimer) { clearInterval(refreshTimer); refreshTimer = null; }
  if (autoRefreshSec > 0) refreshTimer = setInterval(function () { if (!document.hidden) refresh(); }, autoRefreshSec * 1000);
}

function cssVar(name) { return getComputedStyle(document.documentElement).getPropertyValue(name).trim(); }
function durationLabel(sec) {
  if (sec < 60) return Math.round(sec) + 's';
  if (sec < 3600) return Math.round(sec / 60) + 'm';
  if (sec < 172800) return (sec / 3600).toFixed(1) + 'h';
  return (sec / 86400).toFixed(1) + 'd';
}
// "14m" wrapped in the language's ago-template
function agoLabel(sec) {
  return t('agoTemplate').replace('{n}', durationLabel(sec));
}
// anchorMs: Date.now() captured once per render(); beyond 24h a weekday is added
function absoluteLabel(sec, anchorMs) {
  var d = new Date(anchorMs - sec * 1000);
  var locale = LOCALES[lang] || 'en-US';
  var time = d.toLocaleTimeString(locale, { hour: '2-digit', minute: '2-digit' });
  if (sec < 86400) return time;
  return d.toLocaleDateString(locale, { weekday: 'short' }) + ' ' + time;
}
function xAxisLabel(sec, anchorMs) {
  return timeMode === 'absolute' ? absoluteLabel(sec, anchorMs) : agoLabel(sec);
}
function polar(cx, cy, r, bearingDeg) {
  var rad = (bearingDeg - 90) * Math.PI / 180;
  return { x: cx + Math.cos(rad) * r, y: cy + Math.sin(rad) * r };
}

// --- Small formatting helpers for the "now" block and the panels ---
function has(v) { return v !== undefined && v !== null; }
function isIn(u) { return (u || '').indexOf('in') === 0; }
function sgn(v, d) { return (v > 0 ? '+' : v < 0 ? '−' : '±') + Math.abs(v).toFixed(d); }
function esc(s) { return String(s).replace(/[&<>"']/g, function (c) { return '&#' + c.charCodeAt(0) + ';'; }); }
var PT_KEYS = ['falling very rapidly', 'falling quickly', 'falling', 'falling slowly', 'steady',
               'rising slowly', 'rising', 'rising quickly', 'rising very rapidly'];
var PT_ARROWS = '↓↓↘↘→↗↗↑↑';
var WT_KEYS = ['improving', 'worsening', 'storm warning', 'settled', 'unsettled', 'no change'];
function ptText(s) { var i = PT_KEYS.indexOf(s); return i < 0 ? esc(s) : t('ptd')[i]; }
function ptArrow(s) { var i = PT_KEYS.indexOf(s); return i < 0 ? '' : PT_ARROWS[i]; }
function wtText(s) { var i = WT_KEYS.indexOf(s); return i < 0 ? esc(s) : t('wt')[i]; }
var DIRS16 = ['N','NNE','NE','ENE','E','ESE','SE','SSE','S','SSW','SW','WSW','W','WNW','NW','NNW'];
// Compass point in the current language (device windDirText or from the bearing)
function dirText(deg, txt) {
  var s = txt || DIRS16[Math.round(deg / 22.5) % 16], d = t('dirs');
  return s.replace(/[NESW]/g, function (c) { return d['NESW'.indexOf(c)]; });
}
// WHO UV index scale: low / moderate / high / very high / extreme.
var UV_COLORS = ['#3ea72d', '#fff300', '#f18b00', '#e53210', '#b567a4'];
function uvChip(u) {
  var l = u < 3 ? 0 : u < 6 ? 1 : u < 8 ? 2 : u < 11 ? 3 : 4;
  return '<span class="chip" style="background:' + UV_COLORS[l] + ';border-color:' + UV_COLORS[l] +
         ';color:' + (l < 3 ? '#111' : '#fff') + '">' + t('uvLv')[l] + '</span>';
}
// Solar radiation in W/m2 from illuminance: lx / 126.7 (the Ecowitt / Davis factor; the node's lightLux of such a sensor
// is that W/m2 value times 126.7, so this gives it back; /api/data has no station-level W/m2 field).
var LUX_PER_WM2 = 126.7;   // replaced by /api/dashboard luxPerWm2 (parameter 70) when set
function solarText(lux) { return Math.round(lux / LUX_PER_WM2) + ' W/m\u00b2'; }
// Sun & UV card: with light, the big number is the solar radiation (W/m2 = lx / 126.7) and the UV index goes to the small line (renderNow);
// without light the big number is the UV index, labelled "UVI". Returns { num, unit }.
function sunCardMain(current, uv) {
  if (has(current.lightLux)) return { num: String(Math.round(current.lightLux / LUX_PER_WM2)), unit: ' W/m\u00b2' };
  return { num: uv === null || uv === undefined ? '--' : uv.toFixed(1), unit: uv === null || uv === undefined ? '' : ' UVI' };
}
function luxText(v) { return v >= 1000 ? (v / 1000).toFixed(v >= 10000 ? 0 : 1) + ' klx' : Math.round(v) + ' lx'; }
function minText(m) { return m < 60 ? m + ' min' : Math.floor(m / 60) + ' h ' + ('0' + (m % 60)).slice(-2) + ' min'; }
function trendArrow(v, thr) { return v >= thr ? '↗' : v <= -thr ? '↘' : '→'; }
function windArrow(deg) {   // points where the wind blows to
  return '<span class="arr" aria-hidden="true" style="transform:rotate(' + Math.round(deg) + 'deg)">↓</span>';
}
function fillKv(listId, panelId, rows) {
  var html = '';
  // r[2] 'txt': a word value (the moon phase) - proportional font, may wrap instead of running past the card (Dirk27, 2026-12-12)
  rows.forEach(function (r) { if (r) html += '<div class="kv"><span>' + r[0] + '</span><b' + (r[2] === 'txt' ? ' class="txt"' : '') + '>' + r[1] + '</b></div>'; });
  document.getElementById(listId).innerHTML = html;
  document.getElementById(panelId).style.display = html ? '' : 'none';
  return html !== '';
}

// --- Metric cards (big number + sparkline); temperature is the large hero card ---
var CARDS = [
  { key: 'temp',        titleKey: 'temperature', unitKey: 'tempUnit',     color: '#e2694f', isTemp: true, hero: true },
  { key: 'humidityPct',  titleKey: 'humidity',    unit: '%',               color: '#4aa8e0', dec: 0 },
  { key: 'pressureQnh', titleKey: 'pressure',    unitKey: 'pressureUnit', color: '#59b370' },
  { key: 'windSpeed',   titleKey: 'wind',        unitKey: 'windUnit',     color: '#4a90d9', secondaryKey: 'windGust', secondaryLabelKey: 'gust' },
  // rangeSum: without the device's rainToday, the total over the selected range
  { key: 'rainMm', rangeSum: true, titleKey: 'rainAmount', unitKey: 'rainUnit', color: '#2f6690' },
  // altKey: the sparkline shows this history (the light, in W/m2) when the station has one; the big number is then that light in W/m2 (sunCardMain), else the UV index
  { key: 'uvIndex',     titleKey: 'sunUv', recTitleKey: 'uvIndex', unit: '', color: '#d9822b', altKey: 'lightLux' },
  { key: 'batteryVolt', titleKey: 'battery',     unit: 'V',               color: '#e0a63e', dec: 2 }
];
// which cards beside the hero are shown and in which order: DASH.cards (/api/dashboard), absent = all in the list's order
var topEl = document.getElementById('top'), cardsEl = document.getElementById('cards'), cardRefs = {};
CARDS.forEach(function (c) {
  var div = document.createElement('div');
  div.className = 'card' + (c.hero ? ' hero' : '');
  div.style.setProperty('--c', c.color);
  div.innerHTML =
    (c.hero ? '<div class="hero-top"><div class="card-label"></div><span class="chip acc" id="wtrend"></span></div>'
            : '<div class="card-label"></div>') +
    '<div class="card-value"><span class="num">--</span><span class="unit"></span></div>' +
    '<div class="card-sub"></div><div class="card-sub sub2"></div>' +
    (c.hero ? '<div class="hrange" id="hRange"></div>' : '') +
    '<svg class="spark nodata" viewBox="0 0 100 40" preserveAspectRatio="none" aria-hidden="true"></svg><a class="tl" hidden>&rsaquo;</a>';
  if (c.hero) topEl.insertBefore(div, cardsEl); else cardsEl.appendChild(div);
  cardRefs[c.key] = {
    container: div,
    label: div.querySelector('.card-label'),
    num: div.querySelector('.num'), unit: div.querySelector('.unit'),
    sub: div.querySelector('.card-sub'), sub2: div.querySelector('.sub2'), spark: div.querySelector('.spark'), tl: div.querySelector('.tl'),
    hovText: null, hovSaved: ''
  };
  sparkEvents(c, cardRefs[c.key]);
});

// Tile sparkline: the last 24 h of the window already loaded (no extra request), as inline SVG;
// colour comes from the card's --c, so it follows the theme. Hidden (not removed) without >= 2 points.
function drawSpark(svg, ages, values, anchorMs, dec, unit) {
  var pts = [], maxAge = 0, i;
  for (i = 0; i < values.length; i++) {
    if (ages[i] > 86400) continue;
    pts.push([ages[i], values[i]]);
    if (ages[i] > maxAge) maxAge = ages[i];
  }
  var vs = pts.filter(function (p) { return has(p[1]); }).map(function (p) { return p[1]; });
  if (vs.length < 2 || maxAge <= 0) { svg.classList.add('nodata'); svg.textContent = ''; svg._sp = null; return; }
  var min = Math.min.apply(null, vs), max = Math.max.apply(null, vs);
  if (min === max) { min -= 1; max += 1; }
  var line = '', area = '', seg = [];
  function flush() {
    if (seg.length > 1) {
      line += 'M' + seg.join('L');
      area += 'M' + seg[0].split(',')[0] + ',40L' + seg.join('L') + 'L' + seg[seg.length - 1].split(',')[0] + ',40Z';
    }
    seg = [];
  }
  pts.forEach(function (p) {
    p[2] = (100 - (p[0] / maxAge) * 100).toFixed(2);
    if (!has(p[1])) { flush(); return; }
    p[3] = (38 - ((p[1] - min) / (max - min)) * 36).toFixed(2);
    seg.push(p[2] + ',' + p[3]);
  });
  flush();
  svg.innerHTML = '<path class="sa" d="' + area + '"/><path class="sl" d="' + line + '"/><path class="sh"/><path class="sd"/>';
  svg._sp = { pts: pts, maxAge: maxAge, anchor: anchorMs, dec: dec, unit: unit };   // for the hover read-out
  svg.classList.remove('nodata');
}

// Index of the sparkline point (pts: [age, value, x, y]) nearest to age; -1 outside 0..maxAge. A null value is a gap.
function sparkNearest(pts, age, maxAge) {
  var best = -1, bd = Infinity, i, d;
  if (age === null || age < 0 || age > maxAge) return -1;
  for (i = 0; i < pts.length; i++) {
    d = Math.abs(pts[i][0] - age);
    if (d < bd) { bd = d; best = i; }
  }
  return best;
}
// Hover read-out in the tile sub line; the normal text is kept aside and restored on leave (render() rewrites it meanwhile)
function setSubHover(ref, text) {
  if (text === null) {
    if (ref.hovText !== null) { ref.sub.innerHTML = ref.hovSaved; ref.hovText = null; }
    return;
  }
  if (ref.hovText === null) ref.hovSaved = ref.sub.innerHTML;
  ref.hovText = text; ref.sub.textContent = text;
}
// Pointer on a sparkline (key + fraction of its width), or null; the big charts' crosshair drives the tiles too (one way)
var sparkPtr = null;
function sparkAge(c, sp) {
  if (!sp) return null;
  if (sparkPtr) return sparkPtr.key === c.key ? (1 - sparkPtr.fx) * sp.maxAge : null;
  var st = hoverIdx === null ? null : chartState[hoverChartId];
  return st && hoverIdx < st.ageSec.length ? (sp.anchor - (st.anchorMs - st.ageSec[hoverIdx] * 1000)) / 1000 : null;
}
function updateSparks() {
  CARDS.forEach(function (c) {
    var ref = cardRefs[c.key], svg = ref.spark, sp = svg._sp, i = -1;
    if (ref.container.style.display === 'none') return;
    if (sp) i = sparkNearest(sp.pts, sparkAge(c, sp), sp.maxAge);
    if (i < 0) {
      if (sp) { svg.querySelector('.sh').removeAttribute('d'); svg.querySelector('.sd').removeAttribute('d'); }
      setSubHover(ref, null);
      return;
    }
    var p = sp.pts[i];
    svg.querySelector('.sh').setAttribute('d', 'M' + p[2] + ',0V40');
    if (has(p[1])) svg.querySelector('.sd').setAttribute('d', 'M' + p[2] + ',' + p[3] + 'h0');
    else svg.querySelector('.sd').removeAttribute('d');
    var when = new Date(sp.anchor - p[0] * 1000).toLocaleTimeString(LOCALES[lang] || 'en-US', { hour: '2-digit', minute: '2-digit' });
    setSubHover(ref, when + ' · ' + (has(p[1]) ? p[1].toFixed(sp.dec) + (sp.unit ? ' ' + sp.unit : '') : '--'));
  });
}
function sparkEvents(c, ref) {
  var svg = ref.spark;
  function move(e) {
    var r = svg.getBoundingClientRect();
    sparkPtr = { key: c.key, fx: r.width > 0 ? Math.max(0, Math.min(1, (e.clientX - r.left) / r.width)) : 1 };
    updateSparks();
  }
  function leave() { if (sparkPtr) { sparkPtr = null; updateSparks(); } }
  svg.addEventListener('pointerdown', move);
  svg.addEventListener('pointermove', move);
  svg.addEventListener('pointerleave', leave);
  svg.addEventListener('pointercancel', leave);
  svg.addEventListener('pointerup', function (e) { if (e.pointerType !== 'mouse') leave(); });
}

// --- Wind compass + rose: rose from the history's windDirDeg, needle/readout from /api/data ---
function drawCompass(data, current) {
  var canvas = document.getElementById('compass');
  var w = canvas.width, h = canvas.height, cx = w / 2, cy = h / 2, R = Math.min(w, h) / 2 - 22;
  var ctx = canvas.getContext('2d');
  ctx.clearRect(0, 0, w, h);
  var dim = cssVar('--dim'), border = cssVar('--border'), accent = cssVar('--accent');

  ctx.strokeStyle = border; ctx.lineWidth = 1;
  ctx.beginPath(); ctx.arc(cx, cy, R, 0, 2 * Math.PI); ctx.stroke();
  for (var k = 0; k < 16; k++) {   // tick marks every 22.5°
    var p0 = polar(cx, cy, R - (k % 4 ? 3 : 6), k * 22.5), p1 = polar(cx, cy, R, k * 22.5);
    ctx.beginPath(); ctx.moveTo(p0.x, p0.y); ctx.lineTo(p1.x, p1.y); ctx.stroke();
  }

  var dirHistory = data.windDirDeg || [];
  var bins = new Array(16).fill(0);
  dirHistory.forEach(function (d) {
    if (d === null || d === undefined) return;
    bins[Math.floor(((d + 11.25) % 360) / 22.5)]++;
  });
  var maxBin = Math.max.apply(null, bins) || 1;
  ctx.fillStyle = accent; ctx.globalAlpha = 0.28;
  for (var i = 0; i < 16; i++) {
    if (!bins[i]) continue;
    var r = (bins[i] / maxBin) * (R - 8);
    var a0 = (i * 22.5 - 9 - 90) * Math.PI / 180, a1 = (i * 22.5 + 9 - 90) * Math.PI / 180;
    ctx.beginPath(); ctx.moveTo(cx, cy); ctx.arc(cx, cy, r, a0, a1); ctx.closePath(); ctx.fill();
  }
  ctx.globalAlpha = 1;

  ctx.fillStyle = dim; ctx.font = '11px sans-serif'; ctx.textAlign = 'center';
  var dirLabels = t('dirs');
  [[dirLabels[0], 0], [dirLabels[1], 90], [dirLabels[2], 180], [dirLabels[3], 270]].forEach(function (d) {
    var p = polar(cx, cy, R + 12, d[1]);
    ctx.fillText(d[0], p.x, p.y + 4);
  });

  var curDir = current.windDirDeg === undefined ? null : current.windDirDeg;
  var curSpeed = current.windSpeed === undefined ? null : current.windSpeed;
  var curGust = current.windGust === undefined ? null : current.windGust;
  var unit = current.windUnit || data.windUnit || '';
  if (curDir !== null) {
    var tip = polar(cx, cy, R - 10, curDir);
    ctx.strokeStyle = accent; ctx.lineWidth = 2.5; ctx.lineCap = 'round';
    ctx.beginPath(); ctx.moveTo(cx, cy); ctx.lineTo(tip.x, tip.y); ctx.stroke();
    ctx.fillStyle = accent; ctx.beginPath(); ctx.arc(cx, cy, 3.5, 0, 2 * Math.PI); ctx.fill();
  }
  var readout = document.getElementById('compassText');
  readout.innerHTML =
    (curSpeed === null ? '<b>--</b>' : '<b>' + curSpeed.toFixed(1) + '</b> ' + unit) +
    '<div class="dim">' + (curDir === null ? t('noDataShort') : t('from') + ' ' + dirText(curDir, current.windDirText) + ' ' + Math.round(curDir) + '&deg;') +
    (curGust === null ? '' : ' &middot; ' + t('gust') + ' ' + curGust.toFixed(1) + ' ' + unit) + '</div>';
  canvas.setAttribute('aria-label', t('wind') + ': ' + readout.textContent);
}

function buildRecords(data) {
  var el = document.getElementById('records');
  el.innerHTML = '';
  CARDS.forEach(function (c) {
    if (!c.hero && DASH.cards && DASH.cards.indexOf(c.key) < 0) return;   // a card switched off has no range row either
    var vals = (data[c.key] || []).filter(function (v) { return v !== null && v !== undefined; });
    if (!vals.length) return;
    var min = Math.min.apply(null, vals), max = Math.max.apply(null, vals);
    var avg = vals.reduce(function (a, b) { return a + b; }, 0) / vals.length;
    var unit = (c.isTemp ? '°' : '') + (c.unit || data[c.unitKey] || (c.isTemp ? data.tempUnit : '') || '');
    var pct = max > min ? ((avg - min) / (max - min)) * 100 : 50;
    var row = document.createElement('div');
    row.className = 'record-row';
    row.innerHTML =
      '<div class="record-head"><span>' + t(c.recTitleKey || c.titleKey) + '</span><b>' + avg.toFixed(1) + ' ' + unit + '</b></div>' +
      '<div class="record-track"><div class="record-fill" style="left:' + pct + '%;background:' + c.color + '"></div></div>' +
      '<div class="record-minmax"><span>' + t('min') + ' ' + min.toFixed(1) + '</span><span>' + t('max') + ' ' + max.toFixed(1) + '</span></div>';
    el.appendChild(row);
  });
  document.getElementById('recPanel').style.display = el.firstChild ? '' : 'none';
}

// --- Trend charts; `bars`: one bar per clock hour (24h) / day (7 days) ---
var CHARTS = [];   // { id, title } per chart element; the content comes from buildCharts() on every render
var chartsEl = document.getElementById('charts'), canvases = {}, chartTitleEls = {}, chartContainerEls = {}, tipEls = {}, rmEls = {};
function addChartEl(c) {
  var div = document.createElement('div');
  div.className = 'chart';
  if (chartAnchorId(c.id)) div.id = chartAnchorId(c.id);
  div.innerHTML = '<h4></h4><canvas class="trend"></canvas><div class="tip"></div><button class="rm" type="button" hidden>&#9003;</button><div class="rmband" hidden></div><div class="rmbox" hidden></div>';
  chartsEl.appendChild(div);
  var canvas = div.querySelector('canvas');
  canvases[c.id] = canvas;
  canvas.setAttribute('role', 'img');   // named with the chart title (setChartTitle)
  chartTitleEls[c.id] = div.querySelector('h4');
  chartContainerEls[c.id] = div;
  tipEls[c.id] = div.querySelector('.tip');
  rmEls[c.id] = { btn: div.querySelector('.rm'), band: div.querySelector('.rmband'), box: div.querySelector('.rmbox') };
  rmEls[c.id].btn.addEventListener('click', function () { if (rm && rm.id === c.id) rmStop(); else rmStart(c); });
  canvas.addEventListener('pointerdown', function (e) { rmDown(c, e); });
  canvas.addEventListener('pointermove', function (e) { rmMove(c, e); });
  canvas.addEventListener('pointerup', function (e) { rmUp(c, e); });
  canvas.addEventListener('pointercancel', function (e) { rmUp(c, e); });
  canvas.addEventListener('pointermove', function (e) { setHover(chartIndexAt(canvas, e.clientX), c.id); });
  canvas.addEventListener('pointerdown', function (e) { setHover(chartIndexAt(canvas, e.clientX), c.id); });
  // touch: tooltip stays until the next tap outside a chart
  canvas.addEventListener('pointerleave', function (e) { if (e.pointerType !== 'touch') setHover(null, null); });
}
// The chart elements follow the model list (ids: d<index> of the dashboard, x<ref> for a sensor page's extra charts): added,
// removed and put in order.
function syncChartEls(models) {
  var want = {};
  models.forEach(function (m) { want[m.id] = true; });
  CHARTS = CHARTS.filter(function (c) {
    if (want[c.id]) return true;
    chartContainerEls[c.id].remove();
    delete canvases[c.id]; delete chartTitleEls[c.id]; delete chartContainerEls[c.id]; delete tipEls[c.id]; delete rmEls[c.id]; delete chartState[c.id];
    return false;
  });
  models.forEach(function (m, i) {
    if (!chartContainerEls[m.id]) { var c = { id: m.id, title: '' }; CHARTS.push(c); addChartEl(c); }
    if (chartsEl.children[i] !== chartContainerEls[m.id]) chartsEl.insertBefore(chartContainerEls[m.id], chartsEl.children[i] || null);
  });
}
document.addEventListener('pointerdown', function (e) {
  if (!(e.target.classList && e.target.classList.contains('trend'))) setHover(null, null);
});

function setChartTitle(c, title) {
  chartTitleEls[c.id].textContent = title;
  canvases[c.id].setAttribute('aria-label', title);
}
// Card/chart titles depend on the language: set here and on every change
function translateDynamicTitles() {
  CARDS.forEach(function (c) { cardRefs[c.key].label.textContent = t(c.titleKey); });
  CHARTS.forEach(function (c) { setChartTitle(c, c.title || ''); rmEls[c.id].btn.title = t('rmTitle'); rmEls[c.id].btn.setAttribute('aria-label', t('rmTitle')); });
}
translateDynamicTitles();

// Canvas backing store at devicePixelRatio, drawing stays in CSS pixels
function setupHiDpi(canvas, w, h) {
  var dpr = window.devicePixelRatio || 1;
  canvas.width = Math.round(w * dpr); canvas.height = Math.round(h * dpr);
  var ctx = canvas.getContext('2d');
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  ctx.clearRect(0, 0, w, h);
  return ctx;
}
function withAlpha(hex, a) {
  var v = parseInt(hex.slice(1), 16);
  return 'rgba(' + (v >> 16) + ',' + ((v >> 8) & 255) + ',' + (v & 255) + ',' + a + ')';
}

// Subtle night shading: project today's sunrise/sunset time-of-day onto every
// day in view (the drift is minutes per week). Needs the astro block, so it
// does nothing without a location or during polar day/night.
function nightShade(ctx, pad, plotW, plotH, st) {
  var a = lastCurrent && lastCurrent.astro;
  if (!a || a.polar || !a.sunrise || !a.sunset) return;
  var sr = new Date(a.sunrise), ss = new Date(a.sunset);
  var srMin = sr.getHours() * 60 + sr.getMinutes(), ssMin = ss.getHours() * 60 + ss.getMinutes();
  if (!(ssMin > srMin)) return;
  var n = st.ageSec.length;
  if (n < 2) return;
  var tFirst = st.anchorMs - st.ageSec[0] * 1000, tLast = st.anchorMs - st.ageSec[n - 1] * 1000;
  if (!(tLast > tFirst)) return;
  var x0p = pad.l, x1p = pad.l + plotW, span = tLast - tFirst;
  function xT(ms) { return Math.max(x0p, Math.min(x1p, x0p + (plotW * (ms - tFirst)) / span)); }
  function night(t0, t1) { var a0 = xT(t0), a1 = xT(t1); if (a1 - a0 > 0.5) ctx.fillRect(a0, pad.t, a1 - a0, plotH); }
  ctx.fillStyle = 'rgba(70,90,140,0.12)';
  var dd = new Date(tFirst); dd.setHours(0, 0, 0, 0);
  for (; dd.getTime() <= tLast + 86400000; dd.setDate(dd.getDate() + 1)) {
    var d = dd.getTime();
    night(d, d + srMin * 60000);              // local midnight to sunrise
    night(d + ssMin * 60000, d + 86400000);   // sunset to the next midnight
  }
}

// Calendar ticks [ms, label] for the absolute x axis of a window t0..t1
function timeTicks(range, t0, t1, narrow) {
  var out = [], d = new Date(t0), loc = LOCALES[lang] || 'en-US', i = 0;
  if (range === '24h') {
    var step = narrow ? 6 : 3;
    d.setMinutes(0, 0, 0); d.setHours(Math.ceil(d.getHours() / step) * step);
    if (d.getTime() < t0) d.setHours(d.getHours() + step);
    for (; d.getTime() <= t1; d.setHours(d.getHours() + step))
      out.push([d.getTime(), d.toLocaleTimeString(loc, { hour: '2-digit', minute: '2-digit' })]);
  } else if (range === '1y') {
    d.setDate(1); d.setHours(0, 0, 0, 0);
    if (d.getTime() < t0) d.setMonth(d.getMonth() + 1);
    for (; d.getTime() <= t1; d.setMonth(d.getMonth() + 1))
      out.push([d.getTime(), d.toLocaleDateString(loc, d.getMonth() === 0 ? { month: 'short', year: 'numeric' } : { month: 'short' })]);
  } else {
    d.setHours(0, 0, 0, 0);
    if (d.getTime() < t0) d.setDate(d.getDate() + 1);
    var every = range === '7d' ? 1 : narrow ? 7 : 5;
    for (; d.getTime() <= t1; d.setDate(d.getDate() + 1), i++)
      if (i % every === 0) out.push([d.getTime(), d.toLocaleDateString(loc, range === '7d' ? { weekday: 'short' } : { day: 'numeric', month: 'short' })]);
  }
  return out;
}

// st.series: [{ ref, color, label, axis 0|1, bars, unit, decimals, data, cmp, lo, hi, grp, cgrp }]; two value axes at most (left, right).
function drawChart(canvas, st) {
  var w = canvas.clientWidth || 900, h = 170;
  var ctx = setupHiDpi(canvas, w, h);
  canvas._geo = null;
  var series = st.series;
  var hasR = series.some(function (s) { return s.axis === 1; });
  var pad = { l: 44, r: hasR ? 44 : 10, t: 8, b: 20 };
  var plotW = w - pad.l - pad.r, plotH = h - pad.t - pad.b;
  var grid = cssVar('--border'), dim = cssVar('--dim');

  var vals = [[], []];
  series.forEach(function (s) {
    var a = vals[s.axis]; 
    function add(arr) { (arr || []).forEach(function (v) { if (v !== null && v !== undefined) a.push(v); }); }
    if (s.bars) {
      Object.keys(s.grp.sum).forEach(function (k) { a.push(s.grp.sum[k]); });
      if (s.cgrp) Object.keys(s.cgrp.sum).forEach(function (k) { a.push(s.cgrp.sum[k]); });
    } else { add(s.data); add(s.cmp); add(s.lo); add(s.hi); }
  });
  if (!vals[0].length && !vals[1].length) {
    ctx.fillStyle = dim; ctx.font = '12px sans-serif'; ctx.textAlign = 'center';
    ctx.fillText(t('noData'), w / 2, h / 2);
    return;
  }
  // minZero: rain/wind can't go negative - no "-1 to 1" axis for all-zero data; bars start at 0
  var rng = [0, 1].map(function (a) {
    var v = vals[a];
    if (!v.length) return null;
    var mn = Math.min.apply(null, v), mx = Math.max.apply(null, v);
    var zero = (a === 0 && st.minZero) || series.some(function (s) { return s.axis === a && s.bars; });
    if (zero) { mn = 0; if (mx <= 0) mx = 1; } else if (mn === mx) { mn -= 1; mx += 1; }
    return { min: mn, max: mx };
  });
  var n = st.ageSec.length;
  function xAt(i) { return pad.l + (n <= 1 ? 0 : (plotW * i) / (n - 1)); }
  function yAt(a, v) { var r = rng[a]; return pad.t + plotH - ((v - r.min) / (r.max - r.min)) * plotH; }

  ctx.strokeStyle = grid; ctx.lineWidth = 1; ctx.font = '10px sans-serif';
  var rows = 4;
  for (var r = 0; r <= rows; r++) {
    var yy = pad.t + (plotH * r) / rows;
    ctx.beginPath(); ctx.moveTo(pad.l, yy); ctx.lineTo(pad.l + plotW, yy); ctx.stroke();
    [0, 1].forEach(function (a) {
      if (!rng[a] || (a === 1 && !hasR)) return;
      var span = rng[a].max - rng[a].min, yDec = span < 2 ? 2 : span < 20 ? 1 : 0;
      var first = series.filter(function (s) { return s.axis === a; })[0];
      ctx.fillStyle = a === 1 && first ? first.color : dim;
      ctx.textAlign = a === 1 ? 'right' : 'left';
      ctx.fillText((rng[a].max - (span * r) / rows).toFixed(yDec), a === 1 ? w - 2 : 2, yy + 3);
    });
  }
  ctx.fillStyle = dim;
  // never `var t` here: it would shadow the i18n t() (hoisting). Edge ticks aligned inwards.
  var t0 = st.anchorMs - st.ageSec[0] * 1000, t1 = st.anchorMs - st.ageSec[n - 1] * 1000;
  function xTime(ms) { return pad.l + (t1 > t0 ? plotW * (ms - t0) / (t1 - t0) : 0); }
  if (timeMode === 'absolute' && n > 1 && t1 > t0) {
    // calendar ticks: hours (24h), weekdays (7d), dates (30d), months (1y)
    var lastRight = -1e9;
    ctx.textAlign = 'center';
    timeTicks(st.range, t0, t1, w < 560).forEach(function (tk) {
      var tx = xTime(tk[0]), tw = ctx.measureText(tk[1]).width;
      if (tx - tw / 2 < lastRight + 6 || tx + tw / 2 > w - 2 || tx - tw / 2 < 2) return;
      lastRight = tx + tw / 2;
      ctx.save(); ctx.globalAlpha = 0.5; ctx.beginPath(); ctx.moveTo(tx, pad.t); ctx.lineTo(tx, pad.t + plotH + 3); ctx.stroke(); ctx.restore();
      ctx.fillText(tk[1], tx, h - 5);
    });
  } else {
    var tickCount = w < 560 ? 2 : 4;
    for (var ti = 0; ti <= tickCount; ti++) {
      var idx = Math.round((n - 1) * ti / tickCount);
      ctx.textAlign = ti === 0 ? 'left' : ti === tickCount ? 'right' : 'center';
      ctx.fillText(xAxisLabel(st.ageSec[idx], st.anchorMs), ti === tickCount ? w - 2 : xAt(idx), h - 5);
    }
  }

  if (st.range === '24h' || st.range === '7d') nightShade(ctx, pad, plotW, plotH, st);   // behind the data, over the grid

  var cmp = st.cmp, shiftMs = st.shiftMs, bMs = st.bucketSec * 1000;
  // compare: point j of the previous window, moved forward by one range, as a time -> x position
  function cmpX(j) { return xTime(cmp.anchorMs - cmp.ageSec[j] * 1000 + shiftMs); }
  series.forEach(function (s, si) {
    var a = s.axis;
    if (s.bars) {
      if (s.cgrp && cmp) {
        var cg = s.cgrp, cn = cmp.ageSec.length, j0 = 0;
        ctx.fillStyle = withAlpha(s.color, 0.3);
        for (var j = 1; j <= cn; j++) {
          if (j < cn && cg.key[j] === cg.key[j0]) continue;
          var cv = cg.sum[cg.key[j0]];
          if (cv) {
            var half = (xTime(t0 + bMs) - pad.l) / 2, cx0 = Math.max(pad.l, cmpX(j0) - half), cx1 = Math.min(pad.l + plotW, cmpX(j - 1) + half), cy0 = yAt(a, cv);
            if (cx1 > cx0) ctx.fillRect(cx0 + 1, cy0, Math.max(1, cx1 - cx0 - 2), pad.t + plotH - cy0);
          }
          j0 = j;
        }
      }
      var step = n > 1 ? plotW / (n - 1) : plotW, i0 = 0;
      ctx.fillStyle = withAlpha(s.color, 0.8);
      for (var i = 1; i <= n; i++) {
        if (i < n && s.grp.key[i] === s.grp.key[i0]) continue;
        var bv = s.grp.sum[s.grp.key[i0]];
        if (bv) {
          var x0 = Math.max(pad.l, xAt(i0) - step / 2) + 1, x1 = Math.min(pad.l + plotW, xAt(i - 1) + step / 2) - 1, y0 = yAt(a, bv);
          ctx.fillRect(x0, y0, Math.max(1, x1 - x0), pad.t + plotH - y0);
        }
        i0 = i;
      }
      return;
    }
    if (s.lo && s.hi) {   // min..max per bucket as a light fill behind the mean line
      ctx.fillStyle = withAlpha(s.color, 0.16);
      var bs = -1;
      for (var bi = 0; bi <= n; bi++) {
        var ok = bi < n && has(s.lo[bi]) && has(s.hi[bi]);
        if (ok && bs < 0) bs = bi;
        if (!ok && bs >= 0) {
          ctx.beginPath();
          for (var k = bs; k < bi; k++) { var kx = xAt(k), ky = yAt(a, s.hi[k]); if (k === bs) ctx.moveTo(kx, ky); else ctx.lineTo(kx, ky); }
          for (var k2 = bi - 1; k2 >= bs; k2--) ctx.lineTo(xAt(k2), yAt(a, s.lo[k2]));
          ctx.closePath(); ctx.fill(); bs = -1;
        }
      }
    }
    if (cmp && s.cmp) {   // previous period: thin, lighter, dashed
      ctx.beginPath(); ctx.setLineDash([4, 3]);
      var on = false;
      for (var j2 = 0; j2 < cmp.ageSec.length; j2++) {
        var cv2 = s.cmp[j2], cx = cmpX(j2);
        if (cv2 === null || cv2 === undefined || cx < pad.l - 0.5 || cx > pad.l + plotW + 0.5) { on = false; continue; }
        if (!on) { ctx.moveTo(cx, yAt(a, cv2)); on = true; } else ctx.lineTo(cx, yAt(a, cv2));
      }
      ctx.strokeStyle = withAlpha(s.color, 0.55); ctx.lineWidth = 1.1; ctx.lineJoin = 'round'; ctx.stroke(); ctx.setLineDash([]);
    }
    ctx.beginPath();
    var started = false, firstX = 0, lastX = 0;
    for (var i2 = 0; i2 < n; i2++) {
      var v = s.data[i2];
      if (v === null || v === undefined) { started = false; continue; }
      var x = xAt(i2), y = yAt(a, v);
      if (!started) { ctx.moveTo(x, y); firstX = x; started = true; } else ctx.lineTo(x, y);
      lastX = x;
    }
    ctx.strokeStyle = s.color; ctx.lineWidth = 1.75; ctx.lineJoin = 'round'; ctx.stroke();
    if (si === 0) {
      ctx.lineTo(lastX, pad.t + plotH); ctx.lineTo(firstX, pad.t + plotH); ctx.closePath();
      var grad = ctx.createLinearGradient(0, pad.t, 0, pad.t + plotH);
      grad.addColorStop(0, withAlpha(s.color, series.length > 1 ? 0.18 : 0.28)); grad.addColorStop(1, withAlpha(s.color, 0.02));
      ctx.fillStyle = grad; ctx.fill();
    }
  });

  if (series.length > 1) {
    ctx.textAlign = 'left'; ctx.font = '10px sans-serif';
    var lw = 0;
    series.forEach(function (s) { lw = Math.max(lw, ctx.measureText(s.label).width); });
    var lx = pad.l + plotW - lw - 12, ly = pad.t + 2;
    ctx.fillStyle = withAlpha(cssVar('--panel'), 0.85);
    ctx.fillRect(lx - 7, ly - 2, lw + 17, 12 * series.length + 4);
    series.forEach(function (s, i) {
      ctx.fillStyle = s.color;
      ctx.beginPath(); ctx.arc(lx, ly + 12 * i + 4, 3, 0, 2 * Math.PI); ctx.fill();
      ctx.fillStyle = dim; ctx.fillText(s.label, lx + 8, ly + 12 * i + 7);
    });
  }

  canvas._geo = { n: n, xAt: xAt, padL: pad.l, plotW: plotW, top: pad.t };
  if (hoverIdx !== null && hoverIdx < n) {
    var hx = xAt(hoverIdx), panel = cssVar('--panel');
    ctx.strokeStyle = dim; ctx.lineWidth = 1; ctx.setLineDash([3, 3]);
    ctx.beginPath(); ctx.moveTo(hx, pad.t); ctx.lineTo(hx, pad.t + plotH); ctx.stroke();
    ctx.setLineDash([]);
    series.forEach(function (s) {
      var v = s.bars ? s.grp.sum[s.grp.key[hoverIdx]] || 0 : s.data[hoverIdx];
      if (v === null || v === undefined) return;
      ctx.beginPath(); ctx.arc(hx, yAt(s.axis, v), 4, 0, 2 * Math.PI);
      ctx.fillStyle = s.color; ctx.fill();
      ctx.lineWidth = 2; ctx.strokeStyle = panel; ctx.stroke();
    });
  }
}

// --- Hover crosshair (all charts share one time axis) + tooltip in the hovered chart; mouse and touch ---
var hoverIdx = null, hoverChartId = null, hoverFrame = 0, chartState = {};
function chartIndexAt(canvas, clientX) {
  var g = canvas._geo;
  if (!g || g.n < 1) return null;
  var x = clientX - canvas.getBoundingClientRect().left;
  var i = g.n <= 1 ? 0 : Math.round((x - g.padL) / g.plotW * (g.n - 1));
  return Math.max(0, Math.min(g.n - 1, i));
}
function setHover(idx, chartId) {
  if (idx === hoverIdx && chartId === hoverChartId) return;
  hoverIdx = idx; hoverChartId = chartId;
  if (hoverFrame) return;
  hoverFrame = requestAnimationFrame(function () { hoverFrame = 0; redrawCharts(); });
}
function drawChartFor(id) {
  var st = chartState[id];
  if (st) drawChart(canvases[id], st);
}
function redrawCharts() {
  CHARTS.forEach(function (c) { drawChartFor(c.id); });
  updateTooltip();
  updateSparks();
}
function tooltipTime(sec, anchorMs, bucketSec) {
  var d = new Date(anchorMs - sec * 1000), locale = LOCALES[lang] || 'en-US';
  return d.toLocaleDateString(locale, { weekday: 'short', day: 'numeric', month: 'short', year: bucketSec >= 86400 ? 'numeric' : undefined }) +
         (bucketSec >= 86400 ? '' : ' ' + d.toLocaleTimeString(locale, { hour: '2-digit', minute: '2-digit' })) +
         ' &middot; ' + agoLabel(Math.max(0, (Date.now() - d.getTime()) / 1000));
}
// Index of the previous-window point that lines up with point i of the shown window (-1: none)
function cmpIndexAt(st, i) {
  if (!st.cmp) return -1;
  var want = st.anchorMs - st.ageSec[i] * 1000 - st.shiftMs, best = -1, bd = st.bucketSec * 500 + 1;
  for (var j = 0; j < st.cmp.ageSec.length; j++) {
    var dd = Math.abs(st.cmp.anchorMs - st.cmp.ageSec[j] * 1000 - want);
    if (dd < bd) { bd = dd; best = j; }
  }
  return best;
}
function tipRow(color, label, value) {
  return '<div class="row"><span class="sw" style="background:' + color + '"></span>' + label + '<b>' + value + '</b></div>';
}
function updateTooltip() {
  CHARTS.forEach(function (c) {
    var tip = tipEls[c.id], st = chartState[c.id], canvas = canvases[c.id], g = canvas._geo;
    if (hoverIdx === null || c.id !== hoverChartId || !st || !g || hoverIdx >= g.n) { tip.style.display = 'none'; return; }
    var html = '<div class="when">' + tooltipTime(st.ageSec[hoverIdx], st.anchorMs, st.bucketSec) + '</div>', cj = cmpIndexAt(st, hoverIdx);
    st.series.forEach(function (s) {
      var v = s.bars ? s.grp.sum[s.grp.key[hoverIdx]] || 0 : s.data[hoverIdx], u = ' ' + s.unit;
      html += tipRow(s.color, esc(s.label), v === null || v === undefined ? '--' : v.toFixed(s.decimals) + u);
      if (s.lo && s.hi && has(s.lo[hoverIdx]) && has(s.hi[hoverIdx]))
        html += tipRow(s.color, t('band'), s.lo[hoverIdx].toFixed(s.decimals) + '\u2026' + s.hi[hoverIdx].toFixed(s.decimals) + u);
      if (cj >= 0 && (s.cmp || s.cgrp)) {
        var cv = s.cgrp ? s.cgrp.sum[s.cgrp.key[cj]] || 0 : s.cmp[cj];
        html += tipRow(withAlpha(s.color, 0.5), t('cmpPrev'), cv === null || cv === undefined ? '--' : cv.toFixed(s.decimals) + u);
      }
    });
    var dir = st.dir ? st.dir[hoverIdx] : null;
    if (dir !== null && dir !== undefined) html += tipRow(cssVar('--accent'), t('direction'), dirText(dir) + ' ' + Math.round(dir) + '&deg;');
    tip.innerHTML = html;
    tip.style.display = 'block';
    var x = canvas.offsetLeft + g.xAt(hoverIdx), container = chartContainerEls[c.id];
    var left = x + 14;
    if (left + tip.offsetWidth > container.clientWidth - 4) left = x - 14 - tip.offsetWidth;
    tip.style.left = Math.max(4, left) + 'px';
    tip.style.top = (canvas.offsetTop + g.top + 4) + 'px';
  });
}

// --- Removing wrong values: mark a range on one chart, confirm; the node makes that value "no value"
// there in all history tiers (POST /api/history/remove) and rebuilds the coarser buckets and the records ---
var rm = null;   // the chart in select mode: { id, i0, i1 (point indexes), drag, endA, endB, busy }
// Epoch range of the points i0..i1: from = start of the first point's window, to = end of the last one.
// Ends are snapped to the tier's grid (the clocks tick apart by a second or two); the open point ends now;
// winSec = the shortest window of a point (days: 23 h), used only for the first point.
function removeRange(nowEpoch, ageSec, winSec, snapSec, i0, i1) {
  if (i0 > i1) { var x = i0; i0 = i1; i1 = x; }
  function endOf(i) { return ageSec[i] === 0 ? nowEpoch : Math.round((nowEpoch - ageSec[i]) / snapSec) * snapSec; }
  return { from: i0 > 0 ? endOf(i0 - 1) : endOf(i0) - winSec, to: endOf(i1) };
}
function rmValues(c, st) {   // what a mark on this chart can remove: [{ value (a reference), label, data }]; the rain total cannot be removed
  return st.series.filter(function (s) { return s.ref !== 'station.rain'; }).map(function (s) { return { value: s.ref, label: s.label, data: s.data }; });
}
function rmStart(c) {
  rmStop();
  rm = { id: c.id, i0: null, i1: null, drag: false, endA: 0, endB: 0, busy: false };
  chartContainerEls[c.id].classList.add('rmsel');
  rmHint(c, '');
}
function rmStop() {
  if (!rm) return;
  var id = rm.id, e = rmEls[id];
  rm = null;
  if (chartContainerEls[id]) chartContainerEls[id].classList.remove('rmsel');
  if (e) { e.band.hidden = true; e.box.hidden = true; }
}
document.addEventListener('keydown', function (e) { if (e.key === 'Escape' && rm && !rm.busy) rmStop(); });
function rmHint(c, note) {
  var box = rmEls[c.id].box;
  box.innerHTML = '<div>' + esc(t('rmHint')) + '</div>' + (note ? '<div class="err">' + esc(note) + '</div>' : '') +
    '<div class="acts"><button type="button" class="rmno">' + esc(t('rmNo')) + '</button></div>';
  box.querySelector('.rmno').addEventListener('click', rmStop);
  box.hidden = false;
}
function rmPlace(c) {
  var e = rmEls[c.id], canvas = canvases[c.id], g = canvas._geo;
  if (!rm || rm.id !== c.id || rm.i0 === null || !g) { e.band.hidden = true; return; }
  var a = Math.min(rm.i0, rm.i1), b = Math.max(rm.i0, rm.i1), step = g.n > 1 ? g.plotW / (g.n - 1) : g.plotW;
  var x0 = Math.max(g.padL, g.xAt(a) - step / 2), x1 = Math.min(g.padL + g.plotW, g.xAt(b) + step / 2);
  e.band.style.left = (canvas.offsetLeft + x0) + 'px'; e.band.style.width = Math.max(2, x1 - x0) + 'px';
  e.band.style.top = (canvas.offsetTop + g.top) + 'px'; e.band.style.height = Math.max(0, canvas.clientHeight - g.top - 20) + 'px';
  e.band.hidden = false;
}
function rmDown(c, e) {
  if (!rm || rm.id !== c.id || rm.busy || (e.pointerType === 'mouse' && e.button !== 0)) return;
  var i = chartIndexAt(canvases[c.id], e.clientX);
  if (i === null) return;
  rm.drag = true; rm.i0 = rm.i1 = i;
  rmEls[c.id].box.hidden = true;
  try { canvases[c.id].setPointerCapture(e.pointerId); } catch (x) {}
  rmPlace(c);
  e.preventDefault();
}
function rmMove(c, e) {
  if (!rm || rm.id !== c.id || !rm.drag) return;
  var i = chartIndexAt(canvases[c.id], e.clientX);
  if (i !== null && i !== rm.i1) { rm.i1 = i; rmPlace(c); }
}
function rmUp(c, e) {
  if (!rm || rm.id !== c.id || !rm.drag) return;
  rm.drag = false;
  var st = chartState[c.id];
  if (!st) { rmStop(); return; }
  var a = Math.min(rm.i0, rm.i1), b = Math.max(rm.i0, rm.i1);
  rm.endA = st.nowEpoch - st.ageSec[a]; rm.endB = st.nowEpoch - st.ageSec[b];
  rmConfirm(c, '');
}
function rmCount(vals, sel, a, b) {
  var v = vals[sel] || vals[0], n = 0;
  for (var i = a; i <= b; i++) if (v && v.data[i] !== null && v.data[i] !== undefined) n++;
  return n;
}
// The confirm box: what, from / to, how many points; a choice of probe where the chart holds several
function rmConfirm(c, err) {
  var st = chartState[c.id], box = rmEls[c.id].box;
  if (!st) { rmStop(); return; }
  var vals = rmValues(c, st), a = Math.min(rm.i0, rm.i1), b = Math.max(rm.i0, rm.i1), sel = 0;
  var win = st.res === '1d' ? st.bucketSec - 3600 : st.bucketSec, snap = st.res === '5m' ? 300 : st.res === '1h' ? 3600 : 1800;
  var r = removeRange(st.nowEpoch, st.ageSec, win, snap, a, b);
  var any = vals.some(function (v, i) { return rmCount(vals, i, a, b) > 0; });
  if (!any) { rm.i0 = null; rmPlace(c); rmHint(c, t('rmNone')); return; }
  function draw() {
    var n = rmCount(vals, sel, a, b), note = c.id === 'temp' ? t('rmDew') : c.id === 'wind' ? t('rmWind') : c.id === 'uvVoltage' || c.id === 'uvIndex' ? t('rmUv') : '';
    var h = '<div>' + esc(t('rmConfirm').replace('{what}', vals[sel].label).replace('{from}', rmFmt(r.from, st)).replace('{to}', rmFmt(r.to, st)).replace('{n}', n)) + '</div>';
    if (note) h += '<div class="note">' + esc(note) + '</div>';
    if (err) h += '<div class="err">' + esc(err) + '</div>';
    h += '<div class="acts">';
    if (vals.length > 1) h += '<select>' + vals.map(function (v, i) { return '<option value="' + i + '"' + (i === sel ? ' selected' : '') + '>' + esc(v.label) + '</option>'; }).join('') + '</select>';
    h += '<button type="button" class="rmgo">' + esc(t('rmGo')) + '</button><button type="button" class="rmno">' + esc(t('rmNo')) + '</button></div>';
    box.innerHTML = h; box.hidden = false;
    var dd = box.querySelector('select');
    if (dd) dd.addEventListener('change', function () { sel = +dd.value; err = ''; draw(); });
    box.querySelector('.rmno').addEventListener('click', rmStop);
    box.querySelector('.rmgo').addEventListener('click', function () { rmSend(vals[sel].value, r, function (m) { err = m; draw(); }); });
  }
  draw();
}
function rmSend(value, r, fail) {
  if (rm.busy) return;
  rm.busy = true;
  var body = new URLSearchParams();
  body.append('value', value); body.append('from', String(r.from)); body.append('to', String(r.to));
  fetch('/api/history/remove', { method: 'POST', credentials: 'same-origin', body: body })
    .then(function (resp) { return resp.text().then(function (txt) { var j = {}; try { j = JSON.parse(txt); } catch (x) {} return { ok: resp.ok && j.ok, err: j.error || 'HTTP ' + resp.status }; }); })
    .then(function (res) {
      if (!rm) return;
      rm.busy = false;
      if (!res.ok) { fail(t('rmFail').replace('{e}', res.err)); return; }
      rmStop();
      histCache = {}; histCacheKeys = []; cmpEntry = null; lastRenderSig = null;   // past windows were cached
      lastRecMs = 0;                                                              // the records follow at the node's next cycle
      refresh(true);
    })
    .catch(function (e) { if (rm) { rm.busy = false; fail(t('rmFail').replace('{e}', String(e))); } });
}
// After every render: the button only where it makes sense (not rain, not while comparing, only with the node's clock); a pending mark follows its time
function rmRefresh() {
  CHARTS.forEach(function (c) {
    var e = rmEls[c.id], st = chartState[c.id];
    if (!e) return;
    var ok = !!(st && st.nowEpoch && !st.cmp && rmValues(c, st).length);
    e.btn.hidden = !ok;
    if (!ok && rm && rm.id === c.id) rmStop();
  });
  if (!rm || rm.i0 === null || rm.drag || !chartState[rm.id]) return;
  var st2 = chartState[rm.id], best = [0, 0];
  [rm.endA, rm.endB].forEach(function (end, k) {
    var bd = Infinity;
    st2.ageSec.forEach(function (age, i) { var d = Math.abs(st2.nowEpoch - age - end); if (d < bd) { bd = d; best[k] = i; } });
  });
  rm.i0 = best[0]; rm.i1 = best[1];
  rmPlace(CHARTS.filter(function (c) { return c.id === rm.id; })[0]);
}

var lastHist = null, lastCurrent = null, lastFetchMs = 0;
// Total of the bucketed amounts, null without any valid bucket
function rangeSum(arr) {
  var sum = null;
  (arr || []).forEach(function (v) { if (v !== null && v !== undefined) sum = (sum || 0) + v; });
  return sum;
}
// The range name once the buffer spans it, else the buffered span (e.g. "5.2h")
function rangeSumPeriod(data) {
  var a = data.ageSec || [], span = a.length ? a[0] - a[a.length - 1] + (data.bucketSec || 0) : 0;
  return span >= 0.95 * RANGES[timeRange].sec ? t(RANGES[timeRange].key) : durationLabel(span);
}
// Rain bars: buckets grouped by local hour (+ UTC offset) / day (ageSec is a bucket's end, hence -1 s)
function groupBuckets(ageSec, vals, nowMs, daily) {   // daily: per day, else per hour
  var key = [], sum = {};
  ageSec.forEach(function (a, i) {
    // the UTC offset keeps the two 02:xx hours of the autumn DST change apart
    var d = new Date(nowMs - a * 1000 - 1000), k = d.toDateString() + (daily ? '' : ' ' + d.getHours() + ' ' + d.getTimezoneOffset());
    key.push(k);
    if (has(vals[i])) sum[k] = (sum[k] || 0) + vals[i];
  });
  return { key: key, sum: sum };
}
function updateUpdatedLabel() {
  document.getElementById('updated').textContent = lastFetchMs ?
    t('updated') + ' ' + new Date(lastFetchMs).toLocaleTimeString(LOCALES[lang] || 'en-US') : '';
  // Badge: green "Live" while the event stream delivers, else grey with the polling interval; nothing with auto-refresh Off
  var b = document.getElementById('liveBadge');
  if (!lastFetchMs || autoRefreshSec <= 0) { b.hidden = true; return; }
  b.hidden = false;
  if (sseLive) {
    b.className = 'live on'; b.textContent = '\u25CF ' + t('live'); b.title = t('liveTip');
  } else {
    b.className = 'live poll';
    b.textContent = t('pollEvery').replace('{d}', autoRefreshSec < 60 ? autoRefreshSec + ' s' : (autoRefreshSec / 60) + ' min');
    b.title = t('pollTip');
  }
}

// --- Web UI options (node settings, /api/info "ui"): flash a tile when its value changes, show its age ---
var uiOpts = { flashOnChange: false, showAge: false }, cycleSec = 0, ageCur = null, ageRecvMs = 0, ageTimer = null;
var lastTileText = {}, noFlash = false, lastData = null, lastModels = [];
var CARD_GROUP = { temp: 'tempHum', humidityPct: 'tempHum', pressureQnh: 'pressure', windSpeed: 'wind', rainMm: 'rain', uvIndex: 'uv' };
function flashTile(el) {
  if (matchMedia('(prefers-reduced-motion: reduce)').matches) return;
  el.classList.remove('flash');
  void el.offsetWidth;   // restart the animation
  el.classList.add('flash');
}
document.addEventListener('animationend', function (e) { if (e.animationName === 'cardflash') e.target.classList.remove('flash'); });
// Age of a tile's value in seconds: the wireless sensor it comes from (sources.<group> = "radio:<ID>" ->
// rfSensors[].ageSec + time since the data arrived); a board value (or no source) has no stamp of its own ->
// time since the last measurement cycle (cycleSec - nextCycleInSec, from the same data); else since the data arrived.
function tileAgeSec(key, nowMs) {
  if (!ageCur) return null;
  var el = (nowMs - ageRecvMs) / 1000, src = (ageCur.sources || {})[CARD_GROUP[key]] || '';
  if (src.indexOf('radio:') === 0) {
    var id = src.slice(6), rf = ageCur.rfSensors || [];
    for (var i = 0; i < rf.length; i++) if (rf[i].id === id && has(rf[i].ageSec)) return rf[i].ageSec + el;
  }
  if (cycleSec > 0 && has(ageCur.nextCycleInSec) && ageCur.nextCycleInSec <= cycleSec)
    return (cycleSec - ageCur.nextCycleInSec + el) % cycleSec;
  return el;
}
function ageText(sec) {
  var n = Math.max(0, Math.floor(sec));
  return n < 60 ? t('ageS').replace('{n}', n) : n < 3600 ? t('ageM').replace('{n}', Math.floor(n / 60)) :
    t('ageH').replace('{n}', Math.floor(n / 3600));
}
function updateAges() {
  var now = Date.now();
  CARDS.forEach(function (c) {
    var ref = cardRefs[c.key];
    if (!ref.age || ref.container.style.display === 'none') return;
    var sec = tileAgeSec(c.key, now), txt = sec === null ? '' : ageText(sec);
    if (ref.age.textContent !== txt) ref.age.textContent = txt;
  });
}
function applyUiOpts(o) {
  uiOpts = { flashOnChange: !!o.flashOnChange, showAge: !!o.showAge };
  CARDS.forEach(function (c) {
    var ref = cardRefs[c.key];
    if (uiOpts.showAge && !ref.age) {
      ref.age = document.createElement('div'); ref.age.className = 'card-age';
      ref.container.insertBefore(ref.age, ref.spark);
    } else if (!uiOpts.showAge && ref.age) { ref.age.remove(); ref.age = null; }
  });
  if (ageTimer) { clearInterval(ageTimer); ageTimer = null; }
  if (uiOpts.showAge) { ageTimer = setInterval(updateAges, 1000); updateAges(); }
}
// /api/info: how far back the history reaches, whether the node's clock is set. A node without a clock
// ignores end= (it answers the current window) - the page then offers no past windows and hands the node
// this device's time (POST /api/time; the node decides, it refuses on the LAN while it has a fresh one).
// Re-checked while viewing, at most once a minute, so a node that rebooted without NTP gets the time again.
var lastInfoMs = 0;
function loadInfo() {
  lastInfoMs = Date.now();
  fetch('/api/info').then(function (r) { return r.ok ? r.json() : null; }).then(function (j) {
    if (!j) return;
    cycleSec = (j.measurement && j.measurement.cycleSec) || 0;
    if (j.ui) applyUiOpts(j.ui);   // an older firmware has none: both stay off
    // history.tiers (res, bucketSec, capacity): how far back data exists; without it no 30d / 1y / pan / compare
    var tiers = (j.history && j.history.tiers) || [];
    maxSpanSec = 0;
    tiers.forEach(function (x) { maxSpanSec = Math.max(maxSpanSec, x.capacity * x.bucketSec); });
    if (!maxSpanSec && (timeRange === '30d' || timeRange === '1y')) { timeRange = '7d'; endSec = null; refresh(true); }
    clockOk = !(j.measurement && j.measurement.clockSynced === false);   // an older firmware has no flag
    var qff = !!(j.measurement && j.measurement.pressureReduction === 'qff');
    if (qff !== pressQff) { pressQff = qff; translateDynamicTitles(); }
    if (!clockOk && endSec !== null) { endSec = null; cmpEntry = null; refresh(true); }
    updateRangeButtonLabel();
    if (!clockOk) offerTime();
  }).catch(function () {});
}
function offerTime() {
  var tb = new URLSearchParams(); tb.append('ms', String(Date.now()));
  fetch('/api/time', {method: 'POST', body: tb}).then(function (r) { return r.json(); }).then(function (j) {
    if (j && (j.result === 'set' || j.result === 'confirmed')) { clockOk = true; updateRangeButtonLabel(); }
  }).catch(function () {});
}
loadInfo();

// --- Now block: warnings, hero card details, tile sub-lines ---
function renderAlerts(current) {
  var al = [], w = current.warnings || {};
  if (current.weatherTrend === 'storm warning') al.push(['bad', '⚠', wtText(current.weatherTrend)]);
  [['frost', '❄'], ['fog', '☁'], ['sultry', '♨']].forEach(function (x) {
    if (w[x[0]]) al.push([x[0], x[1], t(x[0])]);
  });
  if (current.radioBatteryLow) al.push(['bad', '⚠', t('rfLow')]);
  (current.alarms || []).forEach(function (x) {   // active alarm rules (Settings → Alarms)
    al.push([x.priority >= 4 ? 'bad' : 'info', '🔔', esc(x.name)]);
  });
  var el = document.getElementById('alerts');
  el.innerHTML = al.map(function (a) {
    return '<span class="alert al-' + a[0] + '"><span aria-hidden="true">' + a[1] + '︎</span> ' + a[2] + '</span>';
  }).join('');
  el.style.display = al.length ? '' : 'none';
}
function renderNow(data, current, nowMs) {
  var R = cardRefs, pu = current.pressureUnit || '', pDec = isIn(pu) ? 2 : 1;
  // Hero: feels like, 1 h trend, today's min/max (the node's, else buckets since local midnight), weather trend
  var subs = [];
  if (has(current.feelsLike)) subs.push(t('feelsLike') + ' ' + current.feelsLike.toFixed(1) + '°');
  if (has(current.tempTrend1h)) subs.push(trendArrow(current.tempTrend1h, 0.3) + ' ' + sgn(current.tempTrend1h, 1) + '°/h');
  R.temp.sub.textContent = subs.join(' · ');
  var mid = new Date(nowMs); mid.setHours(0, 0, 0, 0);
  var since = (nowMs - mid.getTime()) / 1000, tv = [], hr = document.getElementById('hRange');
  if (has(current.tempMinToday) && has(current.tempMaxToday)) tv.push(current.tempMinToday, current.tempMaxToday);   // the node's true extremes
  else if (endSec === null) (data.temp || []).forEach(function (v, i) { if (has(v) && data.ageSec[i] <= since) tv.push(v); });   // older firmware: bucket means
  if (has(current.temp)) tv.push(current.temp);
  if (tv.length > 1) {
    var mn = Math.min.apply(null, tv), mx = Math.max.apply(null, tv);
    var pos = has(current.temp) && mx > mn ? (current.temp - mn) / (mx - mn) * 100 : 50;
    hr.innerHTML = '<span class="dim">' + t('todayCap') + '</span><span aria-label="' + t('min') + '">↓ ' + mn.toFixed(1) +
      '°</span><div class="record-track" aria-hidden="true"><div class="record-fill" style="left:' + pos +
      '%;background:#e2694f"></div></div><span aria-label="' + t('max') + '">↑ ' + mx.toFixed(1) + '°</span>';
    hr.style.display = '';
  } else hr.style.display = 'none';
  var wt = document.getElementById('wtrend');
  wt.innerHTML = current.weatherTrend ? ptArrow(current.pressureTendency) + ' ' + wtText(current.weatherTrend) : '';
  wt.style.display = current.weatherTrend ? '' : 'none';
  topEl.classList.toggle('nohero', R.temp.container.style.display === 'none');
  // Tiles beside the hero: column count for balanced rows, the last tile
  // widened to fill its row.
  var tiles = CARDS.filter(function (c) { return !c.hero && R[c.key].container.style.display !== 'none'; });
  var nT = tiles.length, cols = matchMedia('(max-width:720px)').matches ? 2 : nT <= 4 ? 2 : nT <= 6 ? 3 : 4, rem = nT % cols;
  cardsEl.style.setProperty('--cols', cols);
  tiles.forEach(function (c, i) {
    R[c.key].container.style.gridColumn = i === nT - 1 && rem && !topEl.className.match('nohero') ? 'span ' + (cols - rem + 1) : '';
  });

  if (has(current.dewPoint)) R.humidityPct.sub.textContent = t('dewPoint') + ' ' + current.dewPoint.toFixed(1) + '°';
  if (has(current.vpd)) R.humidityPct.sub2.textContent = 'VPD ' + current.vpd.toFixed(2) + ' ' + (current.vpdUnit || 'kPa');
  if (has(current.pressureTrend3h)) {
    var dp = current.pressureTrend3h;
    R.pressureQnh.sub.textContent = (ptArrow(current.pressureTendency) || trendArrow(dp, pDec > 1 ? 0.003 : 0.1)) + ' ' +
      sgn(dp, pDec) + ' ' + pu + ' ' + t('per3h');
    if (current.pressureTendency) R.pressureQnh.sub2.innerHTML = ptText(current.pressureTendency);
  }
  if (has(current.windDirDeg)) R.windSpeed.sub2.innerHTML = windArrow(current.windDirDeg) + ' ' +
    dirText(current.windDirDeg, current.windDirText) + ' ' + Math.round(current.windDirDeg) + '°';
  var rr = R.rainMm, rDec = isIn(current.rainUnit) ? 2 : 1;
  if (has(current.rainToday) && rr.container.style.display !== 'none') {
    var sum = rangeSum(data.rainMm);
    rr.num.textContent = current.rainToday.toFixed(rDec);
    rr.unit.textContent = ' ' + (current.rainUnit || '');
    rr.sub.textContent = t('todayCap') + (sum === null ? '' : ' · Σ ' + rangeSumPeriod(data) + ' ' + sum.toFixed(rDec));
  }
  if (has(current.rainRate)) rr.sub2.textContent = current.rainRate.toFixed(isIn(current.rainRateUnit) ? 2 : 1) + ' ' + (current.rainRateUnit || '');
  if (has(current.uvIndex)) R.uvIndex.sub.innerHTML = (has(current.lightLux) ? 'UVI ' + current.uvIndex.toFixed(1) + ' ' : '') + uvChip(current.uvIndex);
  var sun = [];
  if (has(current.lightLux)) sun.push('<small>' + luxText(current.lightLux) + '</small>');
  if (has(current.sunshineTodayMin)) sun.push('<span aria-hidden="true">\u2600\uFE0E</span> ' + minText(current.sunshineTodayMin));
  R.uvIndex.sub2.innerHTML = sun.join(' \u00b7 ');
}

// --- Panels: rain, derived values, system (PCB extras) ---
function renderPanels(current) {
  var tu = '°' + (current.tempUnit || ''), pu = ' ' + (current.pressureUnit || ''), pDec = isIn(pu.trim()) ? 2 : 1;
  var ru = ' ' + (current.rainUnit || ''), rDec = isIn(current.rainUnit) ? 2 : 1;
  function rain(key, label) { return has(current[key]) ? [t(label), current[key].toFixed(rDec) + ru] : null; }
  var lastRainSec = current.lastRain ? (Date.now() - Date.parse(current.lastRain)) / 1000 : NaN;

  // Today at a glance: a compact summary, all from /api/data's own "today" fields
  fillKv('todayList', 'todayPanel', [
    (has(current.tempMinToday) && has(current.tempMaxToday))
      ? [t('tMinMax'), current.tempMinToday.toFixed(1) + '…' + current.tempMaxToday.toFixed(1) + ' ' + tu] : null,
    has(current.gustMaxToday) ? [t('peakGust'), current.gustMaxToday.toFixed(1) + ' ' + (current.windUnit || '')] : null,
    rain('rainToday', 'rain'),
    has(current.sunshineTodayMin) ? [t('sunToday'), minText(current.sunshineTodayMin)] : null
  ]);

  fillKv('rainList', 'rainPanel', [
    has(current.rainRate) ? [t('rainRate'), current.rainRate.toFixed(isIn(current.rainRateUnit) ? 2 : 1) + ' ' + (current.rainRateUnit || '')] : null,
    rain('rain1h', 'last1h'), rain('rain24h', 'last24h'), rain('rainToday', 'todayCap'), rain('rainYesterday', 'yesterday'),
    rain('rainWeek', 'week'), rain('rainMonth', 'month'), rain('rainYear', 'year'), rain('rainSinceStart', 'sinceStart'),
    isNaN(lastRainSec) ? null : [t('lastRain'), agoLabel(Math.max(0, lastRainSec))]
  ]);

  var dp = current.pressureTrend3h;
  fillKv('moreList', 'morePanel', [
    has(current.dewPoint) ? [t('dewPoint'), current.dewPoint.toFixed(1) + ' ' + tu] : null,
    has(current.feelsLike) ? [t('feelsLike'), current.feelsLike.toFixed(1) + ' ' + tu] : null,
    has(current.cloudBase) ? [t('cloudBase'), Math.round(current.cloudBase) + ' ' + (current.cloudBaseUnit || '')] : null,
    has(current.vpd) ? [t('vpd'), current.vpd.toFixed(2) + ' ' + (current.vpdUnit || 'kPa')] : null,
    has(current.tempTrend1h) ? [t('tempTrend'), trendArrow(current.tempTrend1h, 0.3) + ' ' + sgn(current.tempTrend1h, 1) + ' ' + tu + '/h'] : null,
    has(dp) ? [t('pressTrend'), (ptArrow(current.pressureTendency) || trendArrow(dp, 0.1)) + ' ' + sgn(dp, pDec) + pu + ' ' + t('per3h')] : null,
    has(current.pressureAbs) ? [t('pressureAbs'), current.pressureAbs.toFixed(pDec) + pu] : null,
    has(current.uvIndex) ? [t('uvIndex'), current.uvIndex.toFixed(1) + uvChip(current.uvIndex)] : null,
    has(current.lightLux) ? [t('light'), luxText(current.lightLux)] : null,
    has(current.sunshineTodayMin) ? [t('sunToday'), minText(current.sunshineTodayMin)] : null,
    has(current.sunshineYesterdayMin) ? [t('sunYesterday'), minText(current.sunshineYesterdayMin)] : null
  ]);

  // System panel only with any PCB/LiPo/probe extra — CPU temperature alone isn't worth one
  var rows = [], v = current.victron, he = current.heater, fan = current.fan, w2 = current.wind2;
  if (has(current.batteryVolt)) rows.push([t('battery'), current.batteryVolt.toFixed(2) + ' V']);
  (current.ds18b20 || []).forEach(function (x, i) {
    if (i > 0 && has(x)) rows.push([t('ds18b20') + ' ' + (i + 1), x.toFixed(1) + ' °' + (current.ds18b20Unit || '')]);
  });
  if (v) {
    if (!v.valid) rows.push(['Victron', t('noDataShort')]);
    else {
      if (has(v.pvW)) rows.push([t('solar'), v.pvW + ' W' + (has(v.pvV) ? ' · ' + v.pvV.toFixed(1) + ' V' : '')]);
      var vb = [];
      if (has(v.batteryV)) vb.push(v.batteryV.toFixed(2) + ' V');
      if (has(v.batteryA)) vb.push(v.batteryA.toFixed(2) + ' A');
      if (has(v.socPct)) vb.push(v.socPct + ' %');
      if (vb.length) rows.push([t('victron'), vb.join(' · ')]);
      if (has(v.yieldTodayKWh)) rows.push([t('yieldToday'), v.yieldTodayKWh.toFixed(2) + ' kWh']);
    }
  }
  if (he) rows.push([t('heater'), (he.mode === 'auto' ? 'auto · ' : '') + t(he.on ? 'on' : 'off') + (has(he.dutyPct) ? ' · ' + he.dutyPct + ' %' : '')]);
  if (fan) rows.push([t('fan'), (fan.mode === 'auto' ? 'auto · ' : '') + t(fan.on ? 'on' : 'off') +
    (fan.on && has(fan.dutyPct) ? ' · ' + fan.dutyPct + ' %' : '') + (has(fan.rpm) ? ' · ' + fan.rpm + ' rpm' : '') +
    (fan.stalled ? ' · <span class="bad">' + t('stalled') + '</span>' : '')]);
  if (has(current.auxAnalogV)) rows.push([t('auxIn'), current.auxAnalogV.toFixed(3) + ' V']);
  if (has(current.auxPulses)) rows.push([t('auxPulses'), current.auxPulses + (has(current.auxPulsesTotal) ? ' · Σ ' + current.auxPulsesTotal : '')]);
  if (w2 && has(w2.speed)) rows.push([t('wind2'), w2.speed.toFixed(1) + ' / ' + (w2.gust || 0).toFixed(1) + ' ' + (lastHist.windUnit || '') +
    (has(w2.dirDeg) ? ' · ' + dirText(w2.dirDeg) + ' ' + Math.round(w2.dirDeg) + '°' : '')]);
  if (rows.length && has(current.cpuTemp)) rows.push([t('cpuTemp'), current.cpuTemp.toFixed(1) + ' °' + (current.cpuTempUnit || '')]);
  fillKv('sysList', 'sysPanel', rows);
}

// --- Wireless sensors: signal, age, battery, values (stale struck through), `sources` ---
function sigBars(rssi) {
  var n = rssi >= -70 ? 4 : rssi >= -80 ? 3 : rssi >= -90 ? 2 : rssi >= -100 ? 1 : 0, s = '';
  for (var i = 0; i < 4; i++) s += '<rect x="' + i * 4 + '" y="' + (10 - i * 3) + '" width="3" height="' + (3 + i * 3) + '" rx="0.5" fill="currentColor" opacity="' + (i < n ? 1 : 0.25) + '"/>';
  return '<svg class="sig" viewBox="0 0 16 13" role="img" aria-label="' + rssi + ' dBm">' + s + '</svg>';
}
function sensorKind(s) {
  if (s.protocol === 'MQTT' || s.protocol === 'REST' || s.protocol === 'TTN') return t('netKind');   // network sensor (MQTT / REST / TTN)
  // Fine Offset temperature probes share the Bresser pool-thermometer type 3: told apart by the model
  if (s.model === 'WN34' || s.model === 'WN30') return t('stKinds')[9];   // WN30: the WH31 frame without humidity
  if (s.type === 2 && !has(s.humidityPct)) return t('stKinds')[9];   // a thermo-hygro type without humidity (IT+ temperature-only ...); the JSON field is humidityPct
  if (s.model === 'WN38') return t('stKinds')[10];
  if (s.model === 'WN35') return t('stKinds')[11];
  if (s.model === 'WN32P') return t('stKinds')[12];   // WH25 / WH32B / WN32B family: indoor T, H, pressure
  if (s.model === 'WN32') return t('stKinds')[13];    // WH32 / WN32 / WN32EP: outdoor T, H
  if (s.model === 'LDS01') return t('stKinds')[14];   // laser distance (air gap)
  var ty = s.type;
  var i = [0, 1, 12, 13].indexOf(ty) >= 0 ? 0 : ty === 2 ? 1 : ty === 3 ? 2 : ty === 4 ? 3 : ty === 5 ? 4 :
          ty === 9 ? (has(s.lightningCount) ? 5 : 6) : [8, 10, 11].indexOf(ty) >= 0 ? 7 : 8;
  return t('stKinds')[i];
}
// One wireless sensor as a card (dashboard list and sensor page); link: the name opens the sensor page
function rfCard(s, src, U, names, link) {
    var html = '', stale = s.stale || [], vals = [];
    function val(key, text) { vals.push(stale.indexOf(key) >= 0 ? '<span class="st" title="' + t('stale') + '">' + text + '</span>' : '<span>' + text + '</span>'); }
    if (has(s.temp)) val('temp', s.temp.toFixed(1) + ' °' + U.tempUnit);
    if (has(s.humidityPct)) val('humidity', Math.round(s.humidityPct) + ' %');
    // direction as compass point + degrees (an arrow alone was read as a trend)
    if (has(s.windSpeed)) val('wind', s.windSpeed.toFixed(1) + ' / ' + (s.windGust || 0).toFixed(1) + ' ' + U.windUnit +
      (has(s.windDirDeg) ? ' · ' + dirText(s.windDirDeg) + ' ' + Math.round(s.windDirDeg) + '°' : ''));
    var rd = isIn(U.rainUnit) ? 2 : 1;
    if (has(s.rainToday)) val('rain', t('todayCap') + ' ' + s.rainToday.toFixed(rd) + ' ' + U.rainUnit);
    if (has(s.rain1h)) val('rain', '1 h ' + s.rain1h.toFixed(rd) + ' ' + U.rainUnit);
    // the sensor's own counter since its last battery change / reset - not a total of this node
    if (has(s.rainTotal)) val('rain', '<span class="dim">' + t('counter') + ' ' + s.rainTotal.toFixed(rd) + ' ' + U.rainUnit + '</span>');
    if (has(s.uvIndex)) val('uv', 'UV ' + s.uvIndex.toFixed(1));
    if (has(s.lightLux)) val('light', luxText(s.lightLux));
    if (has(s.soilMoisturePct)) val('soil', t('soil') + ' ' + s.soilMoisturePct + ' %');
    if (has(s.pressure)) val('', s.pressure.toFixed(isIn(U.pressureUnit) ? 2 : 1) + ' ' + U.pressureUnit);
    if (has(s.leak)) val('', s.leak ? '<b class="bad">' + t('leak') + '</b>' : '<span class="ok">' + t('dry') + '</span>');
    if (has(s.leafWetnessPct)) val('', t('leafWet') + ' ' + s.leafWetnessPct + ' %');
    if (has(s.conductivityUsCm)) val('', 'EC ' + s.conductivityUsCm + ' µS/cm');
    if (has(s.distanceMm)) val('', s.distanceMm + ' mm');   // LDS01 air gap; the card title names the quantity
    if (has(s.co2Ppm)) val('', 'CO₂ ' + s.co2Ppm + ' ppm');
    [['pm1', 'PM1'], ['pm25', 'PM2.5'], ['pm4', 'PM4'], ['pm10', 'PM10']].forEach(function (p) {
      if (has(s[p[0]])) val('', p[1] + ' ' + s[p[0]].toFixed(1) + ' µg/m³' + (p[0] === 'pm10' && s.pm10Estimated ? ' (' + t('est') + ')' : ''));
    });
    if (has(s.lightningCount)) {   // strikes from the counter's increments; the counter itself only small
      val('lightning', '<span aria-hidden="true">⚡︎</span> ' + t('lightning') + ' ' +
        (has(s.lightningToday) ? t('todayCap') + ' ' + s.lightningToday : '') +
        (has(s.lightning1h) ? ' · 1 h ' + s.lightning1h : '') +
        (s.lastLightning ? ' · ' + t('lastStrike') + ' ' + new Date(s.lastLightning).toLocaleTimeString(LOCALES[lang] || 'en-US', { hour: '2-digit', minute: '2-digit' }) : '') +
        (has(s.lightningDistKm) ? ' · ' + s.lightningDistKm + ' km' : ''));
      val('', '<span class="dim">' + t('counter') + ' ' + s.lightningCount + '</span>');
    }
    var provides = Object.keys(src).filter(function (g) { return src[g] === 'radio:' + s.id; });
    // slot = wireless sensor number 1-32 (ID-list order); 1-4 are the value-source choices
    // a ★ sensor (logical sensor): titled by its name, else its custom ID; with a name the custom ID is in the small line
    var label = s.displayName || s.customId;
    var sub = (s.displayName && s.customId ? esc(s.customId) + ' · ' : '') + (has(s.slot) ? '#' + s.slot + ' · ' : '') +
              [s.model, s.protocol].filter(Boolean).map(esc).join(' · ') + ' · ID ' + esc(s.id) +
              (s.ecowittId ? ' (Ecowitt ' + esc(s.ecowittId) + ')' : '') +
              (s.channel ? ' · ' + t('channel') + ' ' + s.channel : '');
    var age = s.ageSec;
    var net = s.protocol === 'MQTT' || s.protocol === 'REST' || s.protocol === 'TTN';   // network sensor: stale after its own window; no signal, except TTN's (its last uplink)
    var title = label ? esc(label) + ' <span class="dim">(' + sensorKind(s) + ')</span>' : sensorKind(s);
    if (link) title = '<a href="#sensor=' + encodeURIComponent(sensorKey(s)) + '" title="' + t('svOpen') + '">' + title + '</a>';
    html += '<div class="rf"><div class="rf-head"><b>' + title + '</b><span class="dim">' + sub + '</span></div>' +
      '<div class="rf-meta"><span>' + (net && s.protocol !== 'TTN' ? esc(s.protocol) : sigBars(s.rssi) + ' ' + s.rssi + ' dBm') + '</span>' +
      (has(age) ? '<span class="' + ((net ? s.stale : age > 300) ? 'warnc' : 'dim') + '">' + agoLabel(age) + '</span>' : '') +
      (has(s.batteryOk) ? '<span class="' + (s.batteryOk ? 'ok' : 'bad') + '">' + t(s.batteryOk ? 'batOk' : 'batLow') + '</span>' : '') +
      (has(s.batteryV) ? '<span>' + s.batteryV.toFixed(2) + ' V</span>' : '') +
      // reception watchdog (★ radio sensors): % of the expected packets in the last hour; poor = < 30 % over a full hour
      (has(s.reception) ? '<span class="' + (s.receptionPoor ? 'bad' : 'dim') + '" title="' + t('rxPct') + '">' +
        (s.receptionPoor ? '⚠ ' + t('rxPoor') + ' · ' : t('rxPct') + ' ') + s.reception + ' %</span>' : '') +
      // two transmitters on this radio ID: values mixed, reception unknown
      (s.idCollision ? '<span class="bad">⚠ ' + t('idCollision') + ' ' + t('idCollisionFix') + '</span>' : '') +
      (has(s.supercapV) ? '<span>' + t('supercap') + ' ' + s.supercapV.toFixed(1) + ' V</span>' : '') +
      (s.externalPower ? '<span>' + t('usbPower') + '</span>' : '') + '</div>' +
      (vals.length ? '<div class="rf-vals">' + vals.join('') + '</div>' : '') +
      (provides.length ? '<div class="rf-src"><span class="dim">' + t('supplies') + ':</span>' +
        provides.map(function (g) { return '<span class="chip acc">' + (names[g] || g) + '</span>'; }).join('') + '</div>' : '') +
      '</div>';
    return html;
}
// The order of the wireless sensor cards: the ★ sensors by their number (slot = ★ list order), then the others by radio ID
function rfOrder(list) {
  function hex(s) { var n = parseInt(s.id, 16); return isNaN(n) ? 0 : n; }
  return list.slice().sort(function (a, b) {
    if (!!a.mine !== !!b.mine) return a.mine ? -1 : 1;
    if (a.mine) return (has(a.slot) ? a.slot : 99) - (has(b.slot) ? b.slot : 99);
    return hex(a) - hex(b) || String(a.id).localeCompare(String(b.id));
  });
}
function renderSensors(current) {
  var list = current.rfSensors, src = current.sources || {}, U = UNIT_TARGETS[unitPref], names = t('srcNames');
  var panel = document.getElementById('rfPanel');
  if (!Array.isArray(list) || !list.length) { panel.style.display = 'none'; return; }
  panel.style.display = '';
  var html = '';
  rfOrder(list).forEach(function (s) { html += rfCard(s, src, U, names, true); });
  document.getElementById('rfList').innerHTML = html;
  var board = Object.keys(src).filter(function (g) { return src[g] === 'board'; });
  document.getElementById('rfBoard').innerHTML = board.length ? '<span class="dim">' + t('onBoard') + ':</span>' +
    board.map(function (g) { return '<span class="chip">' + (names[g] || g) + '</span>'; }).join('') : '';
}

// The board sensors (/api/data boardSensors: probes, I2C chips, PCB inputs) - one card each with its current values;
// the values come metric with their quantity and are converted like the records
var BD_DEC = { voltage: 2, current: 2, energy: 2, vpd: 2, co2: 0, distance: 0, number: 2 };
function renderBoard(current) {
  var list = current.boardSensors, panel = document.getElementById('bdPanel'), tg = UNIT_TARGETS[unitPref];
  if (!Array.isArray(list) || !list.length) { panel.style.display = 'none'; return; }
  panel.style.display = '';
  document.getElementById('bdList').innerHTML = list.map(function (b) {
    var vals = b.values || [], age = null;
    var units = vals.map(function (v) { age = age === null ? v.ageSec : Math.max(age, v.ageSec); return v.unit || ''; });
    var html = vals.map(function (v, i) {
      if (v.quantity === 'illuminance') return '<span>' + luxText(v.value) + '</span>';
      var d = has(BD_DEC[v.quantity]) ? BD_DEC[v.quantity] : 1;
      var cv = recConv({ quantity: v.quantity, unit: v.unit || '', decimals: d }, tg);
      // two values of one unit (INA volt / ADS ain1..4): the key says which
      var dup = units.indexOf(units[i]) !== units.lastIndexOf(units[i]) || !cv.u;
      return '<span>' + (dup ? '<span class="dim">' + esc(v.key) + '</span> ' : '') + cv.f(v.value) + (cv.u ? ' ' + esc(cv.u) : '') + '</span>';
    }).join('');
    var label = b.name || b.customId;
    var sub = (b.name ? esc(b.customId) : '');
    return '<div class="rf"><div class="rf-head"><b>' + esc(label) + (b.model ? ' <span class="dim">(' + esc(b.model) + ')</span>' : '') + '</b>' +
      (sub ? '<span class="dim">' + sub + '</span>' : '') + '</div>' +
      (age !== null ? '<div class="rf-meta"><span class="' + (age > 600 ? 'warnc' : 'dim') + '">' + agoLabel(age) + '</span></div>' : '') +
      (html ? '<div class="rf-vals">' + html + '</div>' : '') + '</div>';
  }).join('');
}

// rawHist: /api/history (trends, records, rose); rawCurrent: /api/data (now values)
function render(rawHist, rawCurrent) {
  lastHist = rawHist; lastCurrent = rawCurrent;
  var nowMs = Date.now();
  // Without a saved preference, follow the device's unit system on every refresh
  if (!unitPrefStored) {
    unitPref = (rawCurrent.tempUnit || rawCurrent.ds18b20Unit || rawHist.tempUnit) === 'F' ? 'imperial' : 'metric';
    updateUnitsButtonLabel();
  }
  // Metric wind unit = the device's (m/s, km/h or mph)
  var devWind = rawCurrent.windUnit || rawHist.windUnit;
  if (devWind === 'm/s' || devWind === 'km/h' || devWind === 'mph') UNIT_TARGETS.metric.windUnit = devWind;
  var data = applyUnitPref(rawHist);
  lastData = data;
  // the chart list (dashboard + history values); the sensor page adds the recorded values of its sensor that no chart shows
  var sensKey = routeKey(), sens = sensKey ? findSensor(sensKey, rawCurrent) : null;
  var models = buildCharts(DASH, rawHist, sens ? sens.internalId : null);
  lastModels = models;
  syncChartEls(models);
  var current = applyUnitPref(rawCurrent, rawHist);
  // /api/data's slot-indexed ds18b20 array -> ds18b20_0/_1/_2 like the history fields
  var curDs = current.ds18b20 || [];
  for (var dsI = 0; dsI < 3; dsI++) {
    current['ds18b20_' + dsI] = curDs[dsI] === undefined || curDs[dsI] === null ? null : curDs[dsI];
  }

  var empty = document.getElementById('empty');
  var n = (data.ageSec || []).length;
  empty.style.display = n === 0 ? 'block' : 'none';
  empty.textContent = t('noHistory');
  document.getElementById('coverage').textContent =
    n > 1 && endSec === null ? durationLabel(data.ageSec[0]) + ' ' + t('buffered') : '';
  var cmpData = cmpEntry ? applyUnitPref(cmpEntry.obj) : null;
  updateRangeButtonLabel();
  var cmpHas = !!cmpData && ['temp', 'humidityPct', 'pressureQnh', 'windSpeed', 'rainMm'].some(function (k) { return (cmpData[k] || []).some(has); });
  document.getElementById('hPrevTxt').textContent = t('cmpPrev') + (compareOn && !cmpHas ? ' (' + t('cmpNone') + ')' : '');

  renderAlerts(current);
  CARDS.forEach(function (c) {
    var arr = data[c.key] || [];
    var last = c.rangeSum ? rangeSum(arr) : current[c.currentKey || c.key];
    if (last === undefined) last = null;
    var ref = cardRefs[c.key];
    ref.sub.textContent = ''; ref.sub2.textContent = ''; ref.hovText = null;   // updateSparks() re-applies a running hover
    // No data now and none in the history (sensor absent): hide the card
    var spArr = arr, spW = false;
    if (c.altKey) {
      var alt = data[c.altKey] || [];
      if (alt.some(has)) { spArr = alt.map(function (v) { return has(v) ? v / LUX_PER_WM2 : null; }); spW = true; }
    }
    var hasData = last !== null || spArr.some(function (v) { return v !== null && v !== undefined; }) || arr.some(function (v) { return v !== null && v !== undefined; });
    var cardIdx = c.hero || !DASH.cards ? 0 : DASH.cards.indexOf(c.key);
    ref.container.style.display = hasData && cardIdx >= 0 ? '' : 'none';
    if (!c.hero && DASH.cards) ref.container.style.order = cardIdx;
    setTileLink(c.key, current);
    if (!hasData) return;
    var unit = (c.isTemp ? '°' : '') + (c.unit || current[c.unitKey] || data[c.unitKey] || '');
    var cardUnit = c.unit || current[c.unitKey] || data[c.unitKey] || '';
    ref.num.textContent = last === null ? '--' : last.toFixed(c.dec !== undefined ? c.dec : cardUnit.indexOf('in') === 0 ? 2 : 1);
    if (c.key === 'uvIndex') { var sm = sunCardMain(current, last); ref.num.textContent = sm.num; ref.unit.textContent = sm.unit; unit = sm.unit.trim(); }
    if (c.rangeSum) ref.sub.textContent = last === null ? '' : 'Σ ' + rangeSumPeriod(data);
    if (c.key !== 'uvIndex') ref.unit.textContent = last === null || !unit ? '' : (' ' + unit);
    if (c.secondaryKey) {
      var sec = current[c.secondaryKey];
      if (sec === undefined) sec = null;
      ref.sub.textContent = sec === null ? '' : (t(c.secondaryLabelKey) + ' ' + sec.toFixed(1) + ' ' + unit);
    }
    drawSpark(ref.spark, data.ageSec || [], spArr, histAnchorMs || nowMs, spW ? 0 : c.dec !== undefined ? c.dec : cardUnit.indexOf('in') === 0 ? 2 : 1, spW ? 'W/m\u00b2' : unit);
  });
  renderNow(data, current, nowMs);
  renderPanels(current);
  renderAstro(current);
  renderRecords();
  renderSensors(current);
  renderBoard(current);
  renderSensorView(current);
  // flash a tile whose displayed value changed (not on the first render, nor after a unit / range switch)
  var skipFlash = noFlash; noFlash = false;
  CARDS.forEach(function (c) {
    var ref = cardRefs[c.key];
    if (ref.container.style.display === 'none') { delete lastTileText[c.key]; return; }
    var txt = ref.num.textContent + ref.unit.textContent, old = lastTileText[c.key];
    lastTileText[c.key] = txt;
    if (uiOpts.flashOnChange && !skipFlash && old !== undefined && old !== txt) flashTile(ref.container);
  });
  if (uiOpts.showAge) updateAges();

  var hasWind = has(current.windSpeed) || (data.windDirDeg || []).some(has);
  document.getElementById('windPanel').style.display = hasWind ? '' : 'none';
  if (hasWind) drawCompass(data, current);
  buildRecords(data);

  var daily = timeRange !== '24h', anchor = histAnchorMs || nowMs, cmpByRef = {};
  if (cmpEntry && cmpEntry.obj.values && cmpHas) cmpEntry.obj.values.forEach(function (v) { cmpByRef[v.ref] = v; });
  var winByRef = {};
  (rawHist.values || []).forEach(function (v) { winByRef[v.ref] = v; });
  models.forEach(function (m) {
    var c = CHARTS.filter(function (x) { return x.id === m.id; })[0], container = chartContainerEls[m.id];
    var series = m.curves.filter(function (s) { return s.data.some(has); });
    // a chart keeps the curves with data; hidden once all are empty
    if (!series.length) { container.style.display = 'none'; delete chartState[m.id]; c.title = m.title; setChartTitle(c, m.title); return; }
    container.style.display = '';
    if (!series.some(function (s) { return s.axis === 0; })) series.forEach(function (s) { s.axis = 0; });   // the left axis is the first one in use
    var cmpAge = cmpEntry ? cmpEntry.obj.ageSec || [] : [], hasCmp = false;
    series.forEach(function (s) {
      if (!daily) { s.lo = null; s.hi = null; }   // the min..max band from 7 days on
      var cv = cmpByRef[s.ref];
      if (cv) { s.cmp = s.conv(cv.v); hasCmp = true; }
      if (s.bars) {
        s.grp = groupBuckets(data.ageSec || [], s.data, anchor, daily);
        if (s.cmp) s.cgrp = groupBuckets(cmpAge, s.cmp, cmpEntry.ms, daily);
      }
    });
    var title = m.title, first = series[0], bs = series.filter(function (s) { return s.bars; })[0];
    if (bs) {
      var total = rangeSum(bs.data);
      if (total !== null) title += ' \u00b7 \u03a3 ' + total.toFixed(bs.decimals) + ' ' + bs.unit + ' (' + rangeSumPeriod(data) + ')';
    }
    if (first.ref === 'station.qnh' && has(current.pressureTrend3h)) {
      title += ' \u00b7 ' + (ptArrow(current.pressureTendency) || '') + ' ' + sgn(current.pressureTrend3h, first.decimals) + ' ' + first.unit + ' ' + t('per3h');
    }
    c.title = title;
    setChartTitle(c, title);
    var dirV = series.some(function (s) { return s.ref === 'station.wind'; }) && winByRef['station.dir'] ? winByRef['station.dir'].v : null;
    chartState[m.id] = { nowEpoch: rawHist.nowEpoch, res: rawHist.res, ageSec: data.ageSec || [], series: series, anchorMs: anchor, minZero: m.zero, range: timeRange,
                         bucketSec: data.bucketSec || RANGES[timeRange].bucket,
                         cmp: hasCmp ? { ageSec: cmpAge, anchorMs: cmpEntry.ms } : null, shiftMs: RANGES[timeRange].sec * 1000, dir: dirV };
    drawChartFor(m.id);
  });
  updateTooltip();
  updateSparks();
  rmRefresh();
  if (!chartHashDone) scrollToChartHash();
}


// --- Sensor page: hash route #sensor=<custom ID or radio ID> on the same page ---
function sensorKey(s) { return s.customId || s.id; }
function findSensor(key, cur) {
  var l = (cur && cur.rfSensors) || [];
  for (var i = 0; i < l.length; i++) if (l[i].customId === key || l[i].id === key || l[i].internalId === key) return l[i];
  return null;
}
function routeKey() { var m = /^#sensor=(.+)$/.exec(location.hash); try { return m ? decodeURIComponent(m[1]) : null; } catch (e) { return null; } }
// value groups of /api/data "sources" -> the history charts of this page
var GROUP_REFS = { tempHum: ['station.temp', 'station.hum', 'station.dew'], wind: ['station.wind', 'station.gust', 'station.dir'], rain: ['station.rain', 'station.rain.rate'], uv: ['station.uv'], pressure: ['station.qnh'] };
// The values a card shows -> the first dashboard chart that draws one of them (the card's "\u203a"): the anchor "chart-<n>" or ''.
// Data-driven: dash = /api/dashboard ({ charts: [{ curves: [{ ref }] }] }), roles = dashRoleRefs() (the battery value's ref).
var CARD_REFS = { temp: ['station.temp'], humidityPct: ['station.hum'], pressureQnh: ['station.qnh'], windSpeed: ['station.wind'],
                  rainMm: ['station.rain'], uvIndex: ['station.uv', 'station.lux', 'station.solar'] };
function cardChartAnchor(key, dash, roles) {
  var refs = key === 'batteryVolt' ? (roles && roles.batteryVolt ? [roles.batteryVolt] : []) : CARD_REFS[key] || [], charts = (dash && dash.charts) || [];
  for (var i = 0; i < charts.length; i++) {
    if ((charts[i].curves || []).some(function (k) { return refs.indexOf(k.ref) >= 0; })) return chartAnchorId('d' + i);
  }
  return '';
}
function setTileLink(key, current) {
  var ref = cardRefs[key], src = (current.sources || {})[CARD_GROUP[key]] || '', s = null, anchor = cardChartAnchor(key, DASH, dashRoleRefs());
  if (anchor) {
    ref.tl.hidden = false;
    ref.tl.href = '#' + anchor;
    ref.tl.title = t('cardChart'); ref.tl.setAttribute('aria-label', t('cardChart'));
    return;
  }
  if (src.indexOf('radio:') === 0) s = findSensor(src.slice(6), current);
  if (!s) { ref.tl.hidden = true; return; }
  ref.tl.hidden = false;
  ref.tl.href = '#sensor=' + encodeURIComponent(sensorKey(s));
  ref.tl.title = t('svOpen'); ref.tl.setAttribute('aria-label', t('svOpen'));
}
function renderSensorView(current) {
  var key = routeKey(), on = key !== null;
  document.body.classList.toggle('sv', on);
  document.getElementById('sensorView').hidden = !on;
  if (!on) { document.getElementById('histHead').style.display = ''; return; }
  var body = document.getElementById('svBody'), s = findSensor(key, current);
  document.querySelectorAll('#charts .chart').forEach(function (c) { c.classList.remove('svon'); });
  if (!s) { body.innerHTML = '<p class="note">' + esc(key) + ': ' + t('svNone') + '</p>'; return; }
  var src = current.sources || {}, U = UNIT_TARGETS[unitPref], names = t('srcNames');
  var mine = Object.keys(src).filter(function (g) { return src[g] === 'radio:' + s.id; });
  var html = rfCard(s, src, U, names, false), ids = [], refs = [];
  mine.forEach(function (g) { (GROUP_REFS[g] || []).forEach(function (r) { refs.push(r); }); });
  // the charts that hold a value this sensor feeds (value sources) or records itself
  (lastModels || []).forEach(function (m) {
    if (m.curves.some(function (k) { return refs.indexOf(k.ref) >= 0 || k.ref.indexOf('@' + s.internalId + '.') === 0; })) ids.push(m.id);
  });
  var notes = '';
  if (!ids.length) notes = '<p class="note">' + t('svNoHist') + ' <a href="/api/settings?tab=values">' + t('svSettings') + '</a></p>';
  else notes = '<p class="note">' + t('svHistMain') + '</p>';
  body.innerHTML = '<div class="head"><h3>' + esc(s.displayName || s.customId || sensorKind(s)) + '</h3></div>' +
    '<div class="panel blk">' +
    [[t('svCustomId'), s.customId], [t('svRadioId'), s.id], [t('svModel'), [s.model, s.protocol].filter(Boolean).join(' / ')],
     [t('channel'), s.channel]].filter(function (r) { return r[1]; })
      .map(function (r) { return '<div class="kv"><span>' + r[0] + '</span><b>' + esc(r[1]) + '</b></div>'; }).join('') +
    '</div>' + html + notes;
  ids.forEach(function (id) { if (chartContainerEls[id]) chartContainerEls[id].classList.add('svon'); });
  document.getElementById('histHead').style.display = ids.length ? '' : 'none';
}
// #chart-<n>: scroll to that chart (once the charts exist; the settings page's "Show on the dashboard" link)
function chartHashEl() { var m = /^#chart-(\d+)$/.exec(location.hash); return m ? document.getElementById('chart-' + m[1]) : null; }
var chartHashDone = false;
function scrollToChartHash() { var e = chartHashEl(); if (e && e.style.display !== 'none') { e.scrollIntoView(); chartHashDone = true; } }
function applyRoute() {
  document.body.classList.toggle('sv', routeKey() !== null);
  if (chartHashEl()) { chartHashDone = false; scrollToChartHash(); return; }
  window.scrollTo(0, 0);
  if (!lastHist) return;
  render(lastHist, lastCurrent);   // the sensor page's charts depend on the route
}
window.addEventListener('hashchange', applyRoute);
document.getElementById('svBack').addEventListener('click', function (e) { e.preventDefault(); history.pushState(null, '', location.pathname + location.search); applyRoute(); });

// --- CSV export of the shown window (built in the browser from the history JSON, as displayed: chosen units) ---
function csvCell(v) { var x = String(v); return /[",\n\r]/.test(x) ? '"' + x.replace(/"/g, '""') + '"' : x; }
function isoLocal(ms) {
  var d = new Date(ms), p = function (n, w) { return ('00' + n).slice(-(w || 2)); }, off = -d.getTimezoneOffset(), a = Math.abs(off);
  return d.getFullYear() + '-' + p(d.getMonth() + 1) + '-' + p(d.getDate()) + 'T' + p(d.getHours()) + ':' + p(d.getMinutes()) + ':' + p(d.getSeconds()) +
    (off === 0 ? 'Z' : (off < 0 ? '-' : '+') + p(Math.floor(a / 60)) + ':' + p(a % 60));
}
function buildCsv() {
  var h = lastHist;
  if (!h || !(h.ageSec || []).length || !h.values) return null;
  var cols = [];   // [name [unit], converted array]
  h.values.forEach(function (v) {
    var cv = unitConv(v.unit), conv = function (a) { return a.map(function (x) { return x === null || x === undefined ? null : cv.fn(x); }); };
    var name = LABEL_KEYS[v.ref] ? t(LABEL_KEYS[v.ref]) : v.name, u = cv.unit ? ' [' + cv.unit + ']' : '';
    if (!v.v.some(has)) return;
    cols.push([name + u, conv(v.v)]);
    if (v.min && v.max) { cols.push([name + ' ' + t('min') + u, conv(v.min)]); cols.push([name + ' ' + t('max') + u, conv(v.max)]); }
  });
  var head = ['time_local', 'epoch_utc'].concat(cols.map(function (c) { return c[0]; }));
  var anchor = histAnchorMs || Date.now(), lines = [head.map(csvCell).join(',')];
  h.ageSec.forEach(function (age, i) {
    var ms = anchor - age * 1000;
    lines.push([isoLocal(ms), Math.round(ms / 1000)].concat(cols.map(function (c) { var v = c[1][i]; return has(v) ? Math.round(v * 1000) / 1000 : ''; })).join(','));
  });
  return lines.join('\r\n') + '\r\n';
}
function csvName() {
  var n = new Date(), p = function (x) { return ('0' + x).slice(-2); };
  return 'uwn-' + (location.hostname || 'node').replace(/[^A-Za-z0-9.-]/g, '_') + '-' + timeRange + '-' +
    n.getFullYear() + p(n.getMonth() + 1) + p(n.getDate()) + '-' + p(n.getHours()) + p(n.getMinutes()) + '.csv';
}
document.getElementById('csvBtn').addEventListener('click', function () {
  var csv = buildCsv();
  if (csv === null) return;
  var url = URL.createObjectURL(new Blob(['﻿', csv], { type: 'text/csv;charset=utf-8' })), a = document.createElement('a');
  a.href = url; a.download = csvName(); document.body.appendChild(a); a.click(); a.remove();
  setTimeout(function () { URL.revokeObjectURL(url); }, 4000);
});

// --- Sun & moon (/api/data astro, computed on the node) ---
function renderAstro(current) {
  var a = current.astro;
  if (!a) {   // no location (or clock not synced yet): a hint instead
    document.getElementById('astroList').innerHTML = '<small class="dim">' + t('astroHint') + '</small>';
    document.getElementById('astroPanel').style.display = '';
    return;
  }
  function hm(iso) { return iso ? new Date(iso).toLocaleTimeString(LOCALES[lang] || 'en-US', { hour: '2-digit', minute: '2-digit' }) : t('none'); }
  var dl = a.dayLengthMin;
  fillKv('astroList', 'astroPanel', [
    a.polar ? [t(a.polar === 'day' ? 'polarDay' : 'polarNight'), ''] : null,
    a.polar ? null : [t('sunrise') + ' / ' + t('sunset'), hm(a.sunrise) + ' / ' + hm(a.sunset)],
    (a.civilDawn || a.civilDusk) ? [t('twilight'), hm(a.civilDawn) + ' – ' + hm(a.civilDusk)] : null,
    [t('dayLength'), Math.floor(dl / 60) + ' h ' + ('0' + dl % 60).slice(-2) + ' min'],
    a.solarNoon ? [t('solarNoon'), hm(a.solarNoon)] : null,
    [t('sunElev'), a.sunElevation.toFixed(1) + '°'],
    // two rows: "heute keiner" on one line with the other time ran past the card (Dirk27, 2026-12-02)
    [t('moonrise'), hm(a.moonrise)],
    [t('moonset'), hm(a.moonset)],
    a.moonTransit ? [t('moonTransit'), hm(a.moonTransit)] : null,
    [t('moonPhase'), (t('phases')[a.moonPhaseIndex] || a.moonPhase) + ' · ' + a.moonIlluminationPct + ' %', 'txt']
  ]);
}

// A value of /api/records values[] (in the node's units) in the page's units: { f: number -> text, u: unit shown }
function recConv(v, tg) {
  var d = has(v.decimals) ? v.decimals : 1, q = v.quantity, fn = null, to = v.unit;
  if (q === 'temperature') { fn = convTemp; to = tg.tempUnit; }
  else if (q === 'wind_speed') { fn = convWind; to = tg.windUnit; }
  else if (q === 'precipitation') { fn = convMm; to = tg.rainUnit; }
  else if (q === 'precipitation_rate') { fn = convMm; to = tg.rainRateUnit; }
  else if (q === 'pressure') { fn = convPressure; to = tg.pressureUnit; }
  if (fn && to !== v.unit) d = (to === 'in' || to === 'in/h' || to === 'inHg') ? 2 : Math.max(d, 1);
  return { u: q === 'temperature' ? '°' + to : to,
           f: function (x) { return (fn ? fn(x, v.unit, to) : x).toFixed(d); } };
}
// --- Records (/api/records): min / max of today ... all time, converted like the cards ---
var lastRecords = null;
function renderRecords() {
  var r = lastRecords, panel = document.getElementById('xtPanel');
  if (!r || !r.valid) { panel.style.display = 'none'; return; }
  var tg = UNIT_TARGETS[unitPref];
  var P = ['today', 'yesterday', 'month', 'year', 'allTime'], PL = ['todayCap', 'yesterday', 'month', 'year', 'allTime'];
  var Q = [
    ['temperature', 'tempMin', 'tempMax', function (v) { return convTemp(v, r.tempUnit, tg.tempUnit).toFixed(1) + '°'; }],
    ['humidity', 'humidityMin', 'humidityMax', function (v) { return Math.round(v) + '%'; }],
    ['pressureQnh', 'pressureMin', 'pressureMax', function (v) { var x = convPressure(v, r.pressureUnit, tg.pressureUnit); return x.toFixed(tg.pressureUnit === 'inHg' ? 2 : 1); }],
    ['gust', null, 'gustMax', function (v) { return convWind(v, r.windUnit, tg.windUnit).toFixed(1); }],
    ['rainRate', null, 'rainRateMax', function (v) { return convMm(v, r.rainRateUnit, tg.rainRateUnit).toFixed(tg.rainUnit === 'in' ? 2 : 1); }],
    ['rainDay', null, 'rainDayMax', function (v) { return convMm(v, r.rainUnit, tg.rainUnit).toFixed(tg.rainUnit === 'in' ? 2 : 1); }]
  ];
  var unit = { temperature: '°' + tg.tempUnit, pressureQnh: tg.pressureUnit, gust: tg.windUnit, rainRate: tg.rainRateUnit, rainDay: tg.rainUnit };
  function cell(e, f) {
    if (!e) return '–';
    var when = e.time ? new Date(e.time).toLocaleString(LOCALES[lang] || 'en-US') : e.date;
    return '<span title="' + when + '">' + f(e.value) + '</span>';
  }
  var h = '<table><tr><th></th>' + PL.map(function (k) { return '<th>' + t(k) + '</th>'; }).join('') + '</tr>', rows = 0;
  Q.forEach(function (q) {
    var any = P.some(function (p) { return r[p] && ((q[1] && r[p][q[1]]) || r[p][q[2]]); });
    if (!any) return;
    rows++;
    h += '<tr><td>' + t(q[0]) + (unit[q[0]] ? ' <small>' + unit[q[0]] + '</small>' : '') + '</td>' + P.map(function (p) {
      var o = r[p] || {};
      return '<td>' + (q[1] ? cell(o[q[1]], q[3]) + ' / ' : '') + cell(o[q[2]], q[3]) + '</td>';
    }).join('') + '</tr>';
  });
  // the other values with records (Settings -> Values, column Records): converted by their quantity like the cards
  (r.values || []).forEach(function (v) {
    var cv = recConv(v, tg), any = P.some(function (p) { return v[p] && (v[p].min || v[p].max); });
    if (!any) return;
    rows++;
    h += '<tr><td>' + esc(v.name) + (cv.u ? ' <small>' + esc(cv.u) + '</small>' : '') + '</td>' + P.map(function (p) {
      var o = v[p] || {};
      return '<td>' + cell(o.min, cv.f) + ' / ' + cell(o.max, cv.f) + '</td>';
    }).join('') + '</tr>';
  });
  document.getElementById('xtList').innerHTML = h + '</table>';
  panel.style.display = rows ? '' : 'none';
}

// Skip re-rendering identical data (fast auto-refresh); ignore the per-second fields
var lastRenderSig = null;
function renderSignature(histText, current) {
  var c = Object.assign({}, current);
  delete c.nextCycleInSec; delete c.cpuTemp; delete c.freeHeapKiB; delete c.uptimeH; delete c.davis;
  if (c.rfSensors) c.rfSensors = c.rfSensors.map(function (x) { var o = Object.assign({}, x); delete o.ageSec; return o; });   // updateAges shows it
  if (c.boardSensors) c.boardSensors = c.boardSensors.map(function (b) { return (b.values || []).map(function (v) { return [v.key, v.value]; }); });   // the age alone: no re-render
  return histText + '|' + (cmpEntry ? cmpEntry.ms : 0) + '|' + JSON.stringify(c);
}
// Offline (installed app over https, the service worker answered from its cache)
function showOffline(cachedAt) {
  var el = document.getElementById('offline');
  if (!cachedAt) { el.style.display = 'none'; return; }
  el.innerHTML = '<span class="alert al-info">' + t('offline').replace('{t}',
    new Date(cachedAt).toLocaleString(LOCALES[lang] || 'en-US')) + '</span>';
  el.style.display = '';
}
// Service worker (web/sw.js): only in a secure context (https, e.g. behind a reverse proxy)
if ('serviceWorker' in navigator && window.isSecureContext) {
  navigator.serviceWorker.register('/sw.js').catch(function () {});
}
// Shared by the /api/data fetch and the /api/events stream: feed the current values in
var lastHistText = null;
function applyData(histText, current) {
  lastFetchMs = Date.now();
  ageCur = current; ageRecvMs = lastFetchMs;
  updateUpdatedLabel();
  var sig = renderSignature(histText, current);
  if (sig === lastRenderSig) return;
  lastRenderSig = sig;
  render(JSON.parse(histText), current);
}
var refreshBusy = 0, refreshStartMs = 0, lastRecMs = 0;
function refresh(force) {
  var now = Date.now();
  if (refreshBusy && force !== true && now - refreshStartMs < 15000) return;   // no overlapping fetches on a slow link
  if (now - lastInfoMs > 60000) loadInfo();
  // records separately (an older firmware without /api/records just hides the panel); they change slowly
  if (force === true || now - lastRecMs >= 60000) {
    lastRecMs = now;
    fetch('/api/records').then(function (r) { return r.ok ? r.json() : null; })
      .then(function (j) { lastRecords = j; renderRecords(); }).catch(function () {});
  }
  // the shown window is fetched again only while it ends now (and then at most every HIST_MIN_MS);
  // a past window never changes, it comes from the cache
  var seq = ++reqSeq, range = timeRange, end = endSec, key = winKey();
  refreshBusy = seq; refreshStartMs = now;
  // while the event stream delivers, the current values come from it (no /api/data poll), and the
  // history is re-fetched at most once a minute
  var live = sseLive && lastCurrent;
  var needHist = force === true || shownKey !== key || lastHistText === null ||
                 (end === null && now - lastHistFetchMs >= (live ? Math.max(HIST_MIN_MS[range], 60000) : HIST_MIN_MS[range]));
  Promise.all([
    needHist ? loadDash().then(function () { return loadHist(range, end, ''); }) : Promise.resolve(null),
    live ? Promise.resolve(lastCurrent) :
      fetch('/api/data').then(function (r) { showOffline(r.headers.get('X-UWN-Cached')); return r.json(); })
  ]).then(function (results) {
    if (seq !== reqSeq) return;             // the view changed meanwhile
    var e = results[0];
    if (e) {
      lastHistText = e.text; histAnchorMs = e.ms; histRes = e.obj.res || ''; shownKey = key; lastHistFetchMs = Date.now();
      return ensureCompare().then(function (c) { if (seq !== reqSeq) return; cmpEntry = c; applyData(lastHistText, results[1]); });
    }
    applyData(lastHistText, results[1]);
  }).catch(function (e) {
    var empty = document.getElementById('empty');
    empty.style.display = 'block';
    empty.textContent = t('failedLoad') + e;
  }).then(function () { if (refreshBusy === seq) refreshBusy = 0; });
}

// --- Live push: GET /api/events (Server-Sent Events, same JSON as /api/data). While it delivers,
// /api/data is not polled; on error or silence (> 45 s) polling resumes. The stream is closed while
// the page is hidden (the node serves only 3 subscribers). Needs auto-refresh not "Off".
var sse = null, sseLive = false, sseWatchdog = null, sseRetryTimer = null;
function sseSetLive(on) {
  if (sseLive === on) return;
  sseLive = on;
  updateUpdatedLabel();
}
function sseClose() {
  if (sse) { sse.close(); sse = null; }
  if (sseWatchdog) { clearTimeout(sseWatchdog); sseWatchdog = null; }
  if (sseRetryTimer) { clearTimeout(sseRetryTimer); sseRetryTimer = null; }
  sseSetLive(false);
}
function sseArmWatchdog() {
  if (sseWatchdog) clearTimeout(sseWatchdog);
  sseWatchdog = setTimeout(function () {   // "open" but silent: dead, poll, try again later
    sseClose();
    sseRetryTimer = setTimeout(sseOpen, 60000);
  }, 45000);
}
function sseOpen() {
  if (!window.EventSource || sse || document.hidden || autoRefreshSec <= 0) return;
  sse = new EventSource('/api/events');
  sseArmWatchdog();
  sse.onmessage = function (ev) {
    sseArmWatchdog();
    var cur;
    try { cur = JSON.parse(ev.data); } catch (e) { return; }
    if (lastHistText === null) return;      // first refresh() not done yet: it fetches the values itself
    sseSetLive(true);
    applyData(lastHistText, cur);
  };
  sse.addEventListener('ping', sseArmWatchdog);   // the node pings after 20 s without new values
  sse.onerror = function () {
    sseSetLive(false);                      // EventSource reconnects by itself; the next message resumes live
    if (sse && sse.readyState === 2) {      // CLOSED: a 503 / wrong content type is final, no auto-reconnect
      sseClose();
      sseRetryTimer = setTimeout(sseOpen, 30000);
    }
  };
}
document.addEventListener('visibilitychange', function () {
  if (document.hidden) sseClose();
  else { refresh(); sseOpen(); }
});
// Redraw from cached data on resize
window.addEventListener('resize', function () { if (lastHist) render(lastHist, lastCurrent); });
// Sync the buttons to the persisted preferences (autoRefresh builds its own options)
updateUnitsButtonLabel();
updateRangeButtonLabel();
updateTimeModeLabel();
applyRoute();
refresh();
applyAutoRefreshTimer();
sseOpen();
</script>
</body>
</html>
)HTML";
