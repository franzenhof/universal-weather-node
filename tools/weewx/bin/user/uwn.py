# Universal Weather Node - WeeWX 5 driver
# Copyright (c) 2024 Gerhard Massenbichler
# MIT License (see LICENSE). Python standard library only, Python 3.7+.
"""WeeWX driver for the Universal Weather Node (firmware 4.x, WeeWX output).

How the data gets into WeeWX (record_generation = hardware):

  * The node builds the archive records itself (/api/weewx/records, and
    "event: archive" on /api/weewx/live). WeeWX does not rebuild them from
    loop packets.
  * genLoopPackets() reads the SSE stream /api/weewx/live and yields the
    "loop" events. "archive" events are not yielded; they go into a small
    buffer. The connection lives in the driver object, because the WeeWX
    engine breaks out of genLoopPackets() after each archive period and
    calls it again.
  * At the end of every archive period StdArchive (hardware mode) calls
    genArchiveRecords(lastgood_ts). It gets the buffered records newer than
    lastgood_ts; if the buffer has none, the driver asks /records.
  * At start WeeWX calls genStartupRecords(since_ts): the driver pages
    through /records. After every reconnect the gap is closed the same way,
    from the newest dateTime seen. A record is handed out only once per call
    and never with dateTime <= since_ts.

Everything is METRICWX (usUnits 17). Keys are WeeWX column names.
soilMoist1-4 and leafWet1-2 are percent, not centibar / leaf wetness count.

Free columns (Settings > Outputs > WeeWX > Free columns on the node, firmware
4.2.6 and later): /api/weewx lists them with "free": true and the WeeWX unit
of their value. A column WeeWX does not know yet gets the unit group of that
unit (group_for_unit); a column WeeWX knows keeps its group. The column has
to be in the database (weectl database add-column NAME), else WeeWX drops it.
"""
import argparse
import collections
import http.client
import json
import logging
import socket
import ssl
import sys
import time

try:
    import weewx
    import weewx.drivers
    import weewx.units
    _Base = weewx.drivers.AbstractDevice
    _ConfEditor = weewx.drivers.AbstractConfEditor
    _IOError = weewx.WeeWxIOError
except ImportError:                      # standalone: test mode, unit tests
    weewx = None
    _Base = object
    _ConfEditor = object

    class _IOError(IOError):
        pass

log = logging.getLogger(__name__)

DRIVER_NAME = 'UWN'
DRIVER_VERSION = '1.1.0'
US_UNITS = 17                            # weewx.METRICWX
BUFFER_MAX = 5000                        # archive records kept for genArchiveRecords

# The [UWN] section of weewx.conf: written by `weectl extension install`
# (install.py) and by `weectl station reconfigure --driver=user.uwn`.
# Every key with its default; the driver uses the same defaults when a key is missing.
CONF_STANZA = """
[UWN]
    # Universal Weather Node. Switch on the WeeWX output on the node
    # (Settings > Outputs > WeeWX) and set the archive interval there.
    driver = user.uwn

    # Name or IP address of the node (required, no default)
    host = 192.168.1.50

    # Web port of the node (default 80; with https = True the default is 443)
    port = 80

    # Use HTTPS (default False)
    https = False

    # Check the node's certificate (default True). False accepts the node's
    # self-signed certificate: the connection stays encrypted, but the node
    # is not verified. Needed with https = True unless the node has a
    # certificate your system trusts.
    verify_tls = True

    # Seconds without any data before reconnecting (default 45; the node
    # sends a ping every 20 s)
    timeout = 45

    # Longest wait between reconnects in seconds (default 60)
    max_backoff = 60

    # At the end of an archive period: seconds to wait for the node's record
    # of that period (default 20; it follows the loop packet that ends the
    # period by about a second)
    archive_wait = 20

    # Records per request when reading /api/weewx/records (default 500, the
    # node allows at most 500)
    page_limit = 500
"""

if weewx is not None:
    # The node sends these columns as percent; WeeWX's own groups are
    # centibar / count, the reception columns signal1-8 have none. Not
    # converted, only labelled.
    for _col in ('soilMoist1', 'soilMoist2', 'soilMoist3', 'soilMoist4',
                 'leafWet1', 'leafWet2',
                 'signal1', 'signal2', 'signal3', 'signal4',
                 'signal5', 'signal6', 'signal7', 'signal8'):
        try:
            weewx.units.obs_group_dict[_col] = 'group_percent'
        except Exception:                # a unit table without that group
            pass


# The node's units of a free column -> the WeeWX group whose METRICWX unit it
# is (the node sends no other units; "" = no group fits: left without one).
UNIT_GROUPS = {
    'degree_C': 'group_temperature', 'percent': 'group_percent', 'mbar': 'group_pressure',
    'volt': 'group_volt', 'amp': 'group_amp', 'watt': 'group_power', 'ppm': 'group_fraction',
    'microgram_per_meter_cubed': 'group_concentration', 'lux': 'group_illuminance',
    'meter_per_second': 'group_speed', 'meter': 'group_altitude', 'mm': 'group_rain',
    'mm_per_hour': 'group_rainrate', 'uv_index': 'group_uv', 'degree_compass': 'group_direction',
}


def free_groups(fields, known):
    """The groups to register for the free columns of /api/weewx "fields":
    {column: group} for each free column with a unit that has a group and a
    name not in `known` (WeeWX's obs_group_dict)."""
    out = {}
    for f in fields or ():
        if not isinstance(f, dict) or not f.get('free'):
            continue
        name, group = f.get('name'), UNIT_GROUPS.get(f.get('unit') or '')
        if name and group and name not in known:
            out[name] = group
    return out


def loader(config_dict, engine):
    return UWN(**config_dict[DRIVER_NAME])


def confeditor_loader():
    return UWNConfEditor()


def _to_bool(v):
    return str(v).strip().lower() in ('1', 'true', 'yes', 'on')


# ---------------------------------------------------------------- helpers

class HttpError(Exception):
    """The node answered with a status other than 200."""

    def __init__(self, status, message='', retry_after=None):
        Exception.__init__(self, 'HTTP %d %s' % (status, message))
        self.status = status
        self.message = message
        self.retry_after = retry_after


class Backoff(object):
    """2, 4, 8 ... up to `maximum` seconds; Retry-After wins if it is longer."""

    def __init__(self, first=2, maximum=60):
        self.first, self.maximum, self._next = first, maximum, first

    def reset(self):
        self._next = self.first

    def fail(self, retry_after=None):
        delay = self._next
        self._next = min(self._next * 2, self.maximum)
        if retry_after:
            delay = max(delay, min(float(retry_after), 300.0))
        return delay


class SSEParser(object):
    """Feed it bytes as they arrive; feed() returns [(event, data), ...]."""

    def __init__(self):
        self._buf = b''
        self._event = None
        self._data = []

    def feed(self, chunk):
        self._buf += chunk
        out = []
        while True:
            cut = [i for i in (self._buf.find(b'\n'), self._buf.find(b'\r')) if i >= 0]
            if not cut:
                break
            i = min(cut)
            if self._buf[i:i + 2] == b'\r\n':
                line, self._buf = self._buf[:i], self._buf[i + 2:]
            elif self._buf[i:] == b'\r':          # \r at the end: \n may follow
                break
            else:
                line, self._buf = self._buf[:i], self._buf[i + 1:]
            ev = self._line(line.decode('utf-8', 'replace'))
            if ev:
                out.append(ev)
        return out

    def _line(self, line):
        if line == '':
            if not self._data and self._event is None:
                return None
            ev = (self._event or 'message', '\n'.join(self._data))
            self._event, self._data = None, []
            return ev
        if line.startswith(':'):
            return None
        name, _, value = line.partition(':')
        if value.startswith(' '):
            value = value[1:]
        if name == 'event':
            self._event = value
        elif name == 'data':
            self._data.append(value)
        return None


def as_record(d):
    """Archive record: usUnits + dateTime + interval; None if unusable."""
    if not isinstance(d, dict) or 'dateTime' not in d or 'interval' not in d:
        return None
    rec = dict((k, v) for k, v in d.items() if v is not None)
    rec['dateTime'] = int(rec['dateTime'])
    rec['interval'] = int(rec['interval'])
    rec['usUnits'] = US_UNITS
    return rec


def as_loop(d):
    """Loop packet: a dict without `interval` (any `interval` is dropped)."""
    if not isinstance(d, dict) or 'dateTime' not in d:
        return None
    pkt = dict((k, v) for k, v in d.items() if v is not None and k != 'interval')
    pkt['dateTime'] = int(pkt['dateTime'])
    pkt['usUnits'] = US_UNITS
    return pkt


def page_records(get_json, since, limit=500):
    """Yield archive records with dateTime > since, oldest first, page by page."""
    since = int(since or 0)
    while True:
        page = get_json('/api/weewx/records?since=%d&limit=%d' % (since, limit))
        newest = since
        for raw in page.get('records', []):
            rec = as_record(raw)
            if rec is None or rec['dateTime'] <= newest:
                continue                          # boundary duplicate / bad record
            newest = rec['dateTime']
            yield rec
        if not page.get('more') or newest <= since:
            return                                # done, or no progress: stop
        since = newest


class NodeClient(object):
    """Plain or HTTPS access to the node (http.client)."""

    def __init__(self, host, port=80, https=False, verify_tls=True, timeout=45):
        self.host, self.port, self.https = host, int(port), https
        self.verify_tls, self.timeout = verify_tls, float(timeout)

    def _conn(self):
        if self.https:
            ctx = ssl.create_default_context()
            if not self.verify_tls:               # self-signed node certificate
                ctx.check_hostname = False
                ctx.verify_mode = ssl.CERT_NONE
            return http.client.HTTPSConnection(self.host, self.port, timeout=self.timeout, context=ctx)
        return http.client.HTTPConnection(self.host, self.port, timeout=self.timeout)

    def _get(self, path):
        conn = self._conn()
        try:
            conn.request('GET', path, headers={'User-Agent': 'weewx-uwn/' + DRIVER_VERSION})
            resp = conn.getresponse()
            if resp.status != 200:
                text = resp.read(300).decode('utf-8', 'replace').strip()
                ra = resp.getheader('Retry-After')
                raise HttpError(resp.status, text, float(ra) if ra and ra.isdigit() else None)
        except Exception:
            conn.close()
            raise
        return conn, resp

    def get_json(self, path):
        conn, resp = self._get(path)
        try:
            return json.loads(resp.read().decode('utf-8'))
        finally:
            conn.close()

    def open_stream(self, path):
        """Returns an object with read() (bytes, b'' = closed) and close()."""
        conn, resp = self._get(path)
        return _Stream(conn, resp)


class _Stream(object):
    def __init__(self, conn, resp):
        self._conn, self._resp = conn, resp

    def read(self):
        return self._resp.read1(4096)

    def close(self):
        self._conn.close()


# ----------------------------------------------------------------- driver

class UWN(_Base):
    hardware_name = 'UWN'

    def __init__(self, **stn_dict):
        self.host = stn_dict['host']
        https = _to_bool(stn_dict.get('https', False))
        self.client = stn_dict.get('client') or NodeClient(
            self.host, stn_dict.get('port') or (443 if https else 80), https,
            _to_bool(stn_dict.get('verify_tls', True)), stn_dict.get('timeout', 45))
        self.page_limit = int(stn_dict.get('page_limit', 500))
        self.backoff = Backoff(2, int(stn_dict.get('max_backoff', 60)))
        self.archive_hook = None                  # test mode: called per archive event
        self._interval = None                     # minutes, from /api/weewx
        self._seen_ts = 0                         # newest archive dateTime known
        self._archive = {}                        # dateTime -> record, not yet handed out
        self._stream = None
        self._parser = None
        self._pending = collections.deque()
        self._last_loop_ts = 0                    # dateTime of the newest loop packet handed out
        self.archive_wait = int(stn_dict.get('archive_wait', 20))   # s to wait for the archive event
        log.info('UWN driver %s, node %s', DRIVER_VERSION, self.host)

    # -- WeeWX API --

    @property
    def archive_interval(self):
        if self._interval is None:
            try:
                info = self.client.get_json('/api/weewx')
            except (HttpError, OSError, ValueError, http.client.HTTPException) as e:
                raise _IOError('UWN node %s is not reachable (%s); check host / port and that the node is on'
                               % (self.host, e))
            if not info.get('enabled'):
                raise _IOError('The WeeWX output of node %s is off: switch it on in Settings > Outputs > WeeWX'
                               % self.host)
            self._interval = int(info['interval'])
            log.info('UWN archive interval %d min', self._interval)
            self._free_columns(info.get('fields'))
        return self._interval * 60

    def _free_columns(self, fields):
        free = [f.get('name') for f in fields or () if isinstance(f, dict) and f.get('free') and f.get('name')]
        if not free:
            return
        known = weewx.units.obs_group_dict if weewx is not None else {}
        for name, group in sorted(free_groups(fields, known).items()):
            if weewx is not None:
                weewx.units.obs_group_dict[name] = group
            log.info('UWN free column %s: unit group %s', name, group)
        log.info('UWN free columns %s - each must be a column of the database '
                 '(weectl database add-column NAME), else WeeWX drops it', ', '.join(free))

    def genLoopPackets(self):
        while True:
            pkt = self._next_loop()
            if pkt is not None:
                yield pkt

    def genStartupRecords(self, since_ts):
        for rec in self._fetch(since_ts):
            yield rec

    def genArchiveRecords(self, since_ts):
        since = int(since_ts or 0)
        self._await_archive()
        for ts in [t for t in self._archive if t <= since]:
            del self._archive[ts]                 # already stored by WeeWX
        step = (self._interval or 1) * 60
        if not self._archive or (since and min(self._archive) - since > step):
            # nothing buffered, or a gap before the oldest buffered record (a failed gap fill): ask the node
            for rec in self._fetch(since):
                self._archive[rec['dateTime']] = rec
        recs = [self._archive[t] for t in sorted(self._archive)]
        self._archive = {}
        for rec in recs:
            yield rec

    # -- records over HTTP --

    def _fetch(self, since):
        """Records newer than `since` from /records (errors are logged, not raised)."""
        try:
            for rec in page_records(self.client.get_json, since, self.page_limit):
                self._seen_ts = max(self._seen_ts, rec['dateTime'])
                yield rec
        except (HttpError, OSError, ValueError, http.client.HTTPException) as e:
            log.warning('UWN: could not read records from %s after %s: %s', self.host, since, e)

    def _add_archive(self, rec):
        if rec['dateTime'] <= self._seen_ts:
            return                                # duplicate (gap fill and live overlap)
        self._seen_ts = rec['dateTime']
        self._archive[rec['dateTime']] = rec
        while len(self._archive) > BUFFER_MAX:
            del self._archive[min(self._archive)]
        if self.archive_hook:
            self.archive_hook(rec)

    def _await_archive(self):
        """WeeWX breaks the loop on the first loop packet after the period end, but the node
        sends its archive event after that loop event: read the stream (keeping loop events)
        until the record of the period that just ended is in."""
        step = (self._interval or 0) * 60
        if not step or not self._last_loop_ts or self.archive_wait <= 0:
            return
        expected = self._last_loop_ts // step * step
        deadline = time.monotonic() + self.archive_wait
        try:
            while self._stream is not None and self._seen_ts < expected and time.monotonic() < deadline:
                keep = collections.deque()
                for event, data in self._pending:
                    if event == 'archive':
                        self._take_archive(data)
                    else:
                        keep.append((event, data))
                self._pending = keep
                if self._seen_ts >= expected:
                    break
                chunk = self._stream.read()
                if not chunk:
                    break                         # lost: _next_loop reports it and reconnects
                self._pending.extend(self._parser.feed(chunk))
        except (OSError, ValueError, http.client.HTTPException):
            pass                                  # _next_loop sees the same error on its next read

    def _take_archive(self, data):
        try:
            rec = as_record(json.loads(data))
        except ValueError:
            log.warning('UWN: bad archive event ignored: %.80s', data)
            return
        if rec:
            self._add_archive(rec)

    def _fill_gap(self):
        """After a (re)connect: is the output still on, then page /records."""
        info = self.client.get_json('/api/weewx')
        if not info.get('enabled'):
            raise HttpError(409, 'WeeWX output is off')
        if self._interval is not None and int(info['interval']) != self._interval:
            log.warning('UWN: the node changed its archive interval (%d -> %d min); '
                        'restart WeeWX to use the new one', self._interval, info['interval'])
        if self._seen_ts:
            n = 0
            for rec in page_records(self.client.get_json, self._seen_ts, self.page_limit):
                self._add_archive(rec)
                n += 1
            if n:
                log.info('UWN: %d records filled in after the reconnect', n)

    # -- SSE --

    def _sleep(self, seconds):
        time.sleep(seconds)

    def _connect(self):
        self._stream = self.client.open_stream('/api/weewx/live')
        self._parser = SSEParser()
        try:
            self._fill_gap()                      # live first, then the gap: no hole
        except Exception:
            self._drop()
            raise
        log.info('UWN: live stream from %s open', self.host)

    def _drop(self):
        if self._stream:
            try:
                self._stream.close()
            except Exception:
                pass
        self._stream = self._parser = None

    def _next_loop(self):
        """Blocks until a loop event; archive events are buffered on the way."""
        while True:
            try:
                while self._pending:
                    event, data = self._pending.popleft()
                    if event not in ('loop', 'archive'):
                        continue                  # ping
                    if event == 'archive':
                        self._take_archive(data)
                        continue
                    try:
                        d = json.loads(data)
                    except ValueError:
                        log.warning('UWN: bad %s event ignored: %.80s', event, data)
                        continue
                    pkt = as_loop(d)
                    if pkt:
                        self._last_loop_ts = pkt['dateTime']
                        return pkt
                if self._stream is None:
                    self._connect()
                chunk = self._stream.read()
                if not chunk:
                    raise ConnectionError('the node closed the stream')
                self.backoff.reset()
                self._pending.extend(self._parser.feed(chunk))
            except HttpError as e:
                self._drop()
                if e.status == 409:
                    log.error('UWN: the WeeWX output of node %s is off. Switch it on in '
                              'Settings > Outputs > WeeWX; retrying every minute.', self.host)
                    self._sleep(60)
                elif e.status == 503:
                    delay = self.backoff.fail(e.retry_after)
                    log.warning('UWN: node %s is busy (another live client over the other protocol, or no memory); retry in %d s',
                                self.host, delay)
                    self._sleep(delay)
                else:
                    delay = self.backoff.fail(e.retry_after)
                    log.warning('UWN: node %s answered %s; retry in %d s', self.host, e, delay)
                    self._sleep(delay)
            except (OSError, ValueError, http.client.HTTPException) as e:
                self._drop()
                delay = self.backoff.fail()
                if isinstance(e, socket.timeout):
                    e = 'no data for %d s' % self.client.timeout
                log.warning('UWN: connection to %s lost (%s); reconnecting in %d s', self.host, e, delay)
                self._sleep(delay)

    def closePort(self):
        self._drop()


class UWNConfEditor(_ConfEditor):
    @property
    def default_stanza(self):
        return CONF_STANZA

    def prompt_for_settings(self):
        settings = {}
        settings['host'] = self._prompt('host', '192.168.1.50')
        settings['port'] = self._prompt('port', '80')
        return settings


# -------------------------------------------------------------- test mode

def main(argv=None):
    ap = argparse.ArgumentParser(description='Print what the Universal Weather Node sends (no WeeWX needed).')
    ap.add_argument('--host', required=True)
    ap.add_argument('--port', type=int, default=None, help='default 80, or 443 with --https')
    ap.add_argument('--https', action='store_true')
    ap.add_argument('--insecure', action='store_true', help='accept a self-signed certificate')
    ap.add_argument('--since', type=int, default=0, help='records after this Unix time')
    ap.add_argument('--pages', type=int, default=3, help='record pages to print (limit 5 each)')
    ap.add_argument('--records-only', action='store_true', help='do not open the live stream')
    args = ap.parse_args(argv)
    logging.basicConfig(level=logging.INFO, format='%(asctime)s %(levelname)s %(message)s')

    client = NodeClient(args.host, args.port or (443 if args.https else 80), args.https, not args.insecure)
    drv = UWN(host=args.host, client=client)
    print('/api/weewx:', json.dumps(client.get_json('/api/weewx'), indent=1))
    since, shown = args.since, 0
    while shown < args.pages:
        page = client.get_json('/api/weewx/records?since=%d&limit=5' % since)
        print('/api/weewx/records?since=%d:' % since, json.dumps(page))
        shown += 1
        if not page.get('more') or page['next'] <= since:
            break
        since = page['next']
    if args.records_only:
        return 0
    drv.archive_hook = lambda rec: print('archive', json.dumps(rec))
    drv._seen_ts = max(since, 0)
    print('live (Ctrl-C to stop)')
    try:
        for pkt in drv.genLoopPackets():
            print('loop   ', json.dumps(pkt))
    except KeyboardInterrupt:
        pass
    finally:
        drv.closePort()
    return 0


if __name__ == '__main__':
    sys.exit(main())
