# Unit tests for bin/user/uwn.py: no network, no WeeWX.
import importlib.util
import json
import os
import sys
import unittest
from pathlib import Path

here = Path(__file__).resolve().parent.parent
spec = importlib.util.spec_from_file_location('uwn', str(here / 'bin/user/uwn.py'))
uwn = importlib.util.module_from_spec(spec)
sys.modules['uwn'] = uwn
spec.loader.exec_module(uwn)


def rec(t, **kw):
    d = {'dateTime': t, 'interval': 5, 'outTemp': 1.5}
    d.update(kw)
    return d


class FakeClient(object):
    def __init__(self, records=(), info=None):
        self.records = list(records)
        self.info = info or {'enabled': True, 'interval': 5}
        self.calls = []
        self.streams = []            # queue of streams or exceptions for open_stream
        self.page = 2

    def get_json(self, path):
        self.calls.append(path)
        if path.startswith('/api/weewx/records'):
            q = dict(p.split('=') for p in path.split('?')[1].split('&'))
            since, limit = int(q['since']), min(int(q['limit']), self.page)
            rs = [r for r in self.records if r['dateTime'] > since]
            out = rs[:limit]
            return {'usUnits': 17, 'records': out, 'more': len(rs) > limit,
                    'next': out[-1]['dateTime'] if out else since}
        return self.info

    def open_stream(self, path):
        s = self.streams.pop(0)
        if isinstance(s, Exception):
            raise s
        return s


class FakeStream(object):
    def __init__(self, chunks):
        self.chunks = list(chunks)
        self.closed = False

    def read(self):
        return self.chunks.pop(0) if self.chunks else b''

    def close(self):
        self.closed = True


def sse(event, d):
    return ('event: %s\ndata: %s\n\n' % (event, json.dumps(d))).encode()


def driver(client):
    d = uwn.UWN(host='x', client=client)
    d.slept = []
    d._sleep = d.slept.append
    return d


class SSEParserTest(unittest.TestCase):
    def test_split_across_reads(self):
        p = uwn.SSEParser()
        data = b'event: loop\ndata: {"a":1}\n\nevent: ping\ndata: 1\n\n'
        out = []
        for i in range(len(data)):              # byte by byte
            out += p.feed(data[i:i + 1])
        self.assertEqual(out, [('loop', '{"a":1}'), ('ping', '1')])

    def test_crlf_comment_multiline_default_event(self):
        p = uwn.SSEParser()
        out = p.feed(b': hello\r\ndata: a\r\ndata: b\r\n\r\nevent: x\r\ndata: 1\r\n\r\n')
        self.assertEqual(out, [('message', 'a\nb'), ('x', '1')])

    def test_incomplete_event_waits(self):
        p = uwn.SSEParser()
        self.assertEqual(p.feed(b'event: loop\ndata: {"a"'), [])
        self.assertEqual(p.feed(b':1}\n\n'), [('loop', '{"a":1}')])


class ConversionTest(unittest.TestCase):
    def test_record_and_loop(self):
        r = uwn.as_record({'dateTime': 100, 'interval': 5, 'outTemp': 2.0, 'rain': None})
        self.assertEqual(r, {'dateTime': 100, 'interval': 5, 'outTemp': 2.0, 'usUnits': 17})
        self.assertIsNone(uwn.as_record({'dateTime': 100, 'outTemp': 2.0}))      # no interval: not an archive record
        l = uwn.as_loop({'dateTime': 100, 'outTemp': 2.0})
        self.assertEqual(l, {'dateTime': 100, 'outTemp': 2.0, 'usUnits': 17})
        self.assertNotIn('interval', uwn.as_loop({'dateTime': 1, 'interval': 5}))
        self.assertIsNone(uwn.as_loop({'outTemp': 1}))


class PagingTest(unittest.TestCase):
    def test_pages_and_dedupe(self):
        c = FakeClient([rec(300), rec(600), rec(900), rec(1200), rec(1500)])
        got = [r['dateTime'] for r in uwn.page_records(c.get_json, 300, 2)]
        self.assertEqual(got, [600, 900, 1200, 1500])
        self.assertEqual(len(c.calls), 2)

    def test_boundary_duplicate_skipped(self):
        pages = [{'records': [rec(600), rec(900)], 'more': True, 'next': 900},
                 {'records': [rec(900), rec(1200)], 'more': False, 'next': 1200}]
        got = [r['dateTime'] for r in uwn.page_records(lambda p: pages.pop(0), 0, 2)]
        self.assertEqual(got, [600, 900, 1200])

    def test_empty_page_and_no_progress(self):
        self.assertEqual(list(uwn.page_records(lambda p: {'records': [], 'more': False, 'next': 5}, 5)), [])
        n = []
        def stuck(p):
            n.append(p)
            return {'records': [], 'more': True, 'next': 5}
        self.assertEqual(list(uwn.page_records(stuck, 5)), [])
        self.assertEqual(len(n), 1)             # more=true without progress: no endless loop


class BackoffTest(unittest.TestCase):
    def test_doubling_cap_reset_retry_after(self):
        b = uwn.Backoff(2, 60)
        self.assertEqual([b.fail() for _ in range(7)], [2, 4, 8, 16, 32, 60, 60])
        b.reset()
        self.assertEqual(b.fail(), 2)
        self.assertEqual(b.fail(retry_after=30), 30)
        self.assertEqual(b.fail(retry_after=1), 8)
        self.assertEqual(b.fail(retry_after=9999), 300)


class DriverTest(unittest.TestCase):
    def test_archive_interval(self):
        self.assertEqual(driver(FakeClient()).archive_interval, 300)
        with self.assertRaises(uwn._IOError):
            driver(FakeClient(info={'enabled': False})).archive_interval

    def test_free_columns(self):
        fields = [{'name': 'outTemp', 'unit': 'degree_C'},                       # fixed: never touched
                  {'name': 'co2', 'unit': 'ppm', 'free': True},                  # WeeWX knows it: keeps its group
                  {'name': 'snowDepth', 'unit': 'meter', 'free': True},
                  {'name': 'gardenTemp', 'unit': 'degree_C', 'free': True},
                  {'name': 'yieldToday', 'unit': '', 'free': True},              # kWh: no group fits
                  {'name': 'odd', 'unit': 'furlong', 'free': True}, 'junk', {'free': True}]
        self.assertEqual(uwn.free_groups(fields, {'co2': 'group_fraction'}),
                         {'snowDepth': 'group_altitude', 'gardenTemp': 'group_temperature'})
        self.assertEqual(uwn.free_groups(None, {}), {})
        d = driver(FakeClient(info={'enabled': True, 'interval': 5, 'fields': fields}))
        self.assertEqual(d.archive_interval, 300)                                 # the fields do not disturb the start

    def test_startup_records(self):
        c = FakeClient([rec(300), rec(600), rec(900)])
        d = driver(c)
        self.assertEqual([r['dateTime'] for r in d.genStartupRecords(300)], [600, 900])
        self.assertTrue(all(r['usUnits'] == 17 for r in d.genStartupRecords(0)))
        self.assertEqual(d._seen_ts, 900)

    def test_loop_archive_buffer_and_dedupe(self):
        c = FakeClient([rec(300), rec(600)])
        d = driver(c)
        list(d.genStartupRecords(0))            # WeeWX has 300, 600
        c.streams.append(FakeStream([sse('loop', {'dateTime': 610, 'outTemp': 3.0}),
                                     sse('archive', rec(600)),      # known: dropped
                                     sse('archive', rec(900)),
                                     b'event: ping\ndata: 1\n\n',
                                     sse('loop', {'dateTime': 620, 'outTemp': 3.1})]))
        g = d.genLoopPackets()
        p1, p2 = next(g), next(g)
        self.assertEqual((p1['dateTime'], p1['usUnits'], 'interval' in p1), (610, 17, False))
        self.assertEqual(p2['dateTime'], 620)
        # a new generator (the engine restarts it each period) keeps the same connection
        self.assertEqual(len(c.streams), 0)
        self.assertEqual([r['dateTime'] for r in d.genArchiveRecords(600)], [900])
        self.assertEqual(list(d.genArchiveRecords(900)), [])    # buffer empty, node has nothing newer

    def test_archive_event_after_the_breaking_loop_packet(self):
        # the node sends the archive event after the loop event that closes the period;
        # WeeWX breaks the loop on that packet and asks at once
        c = FakeClient([rec(300)])
        d = driver(c)
        d._interval = 5
        list(d.genStartupRecords(0))
        c.streams.append(FakeStream([sse('loop', {'dateTime': 624, 'outTemp': 3.0}),
                                     sse('archive', rec(600)),
                                     sse('loop', {'dateTime': 654, 'outTemp': 3.1})]))
        g = d.genLoopPackets()
        self.assertEqual(next(g)['dateTime'], 624)
        self.assertEqual([r['dateTime'] for r in d.genArchiveRecords(300)], [600])
        self.assertEqual(next(g)['dateTime'], 654)       # the loop event kept its place

    def test_archive_wait_ends_when_the_stream_ends(self):
        c = FakeClient([rec(300)])
        d = driver(c)
        d._interval = 5
        list(d.genStartupRecords(0))
        c.streams.append(FakeStream([sse('loop', {'dateTime': 624})]))
        next(d.genLoopPackets())
        self.assertEqual(list(d.genArchiveRecords(300)), [])

    def test_archive_falls_back_to_records(self):
        c = FakeClient([rec(300), rec(600), rec(900)])
        d = driver(c)
        self.assertEqual([r['dateTime'] for r in d.genArchiveRecords(300)], [600, 900])
        self.assertEqual(list(d.genArchiveRecords(900)), [])

    def test_archive_never_at_or_before_since(self):
        d = driver(FakeClient())
        d._add_archive(uwn.as_record(rec(300)))
        d._add_archive(uwn.as_record(rec(600)))
        d._add_archive(uwn.as_record(rec(600)))   # duplicate event
        self.assertEqual([r['dateTime'] for r in d.genArchiveRecords(300)], [600])

    def test_reconnect_fills_gap_without_duplicates(self):
        c = FakeClient([rec(300), rec(600), rec(900), rec(1200)])
        d = driver(c)
        list(d.genStartupRecords(0))
        d._seen_ts = 600                         # WeeWX knows up to 600
        c.streams.append(FakeStream([sse('loop', {'dateTime': 1})]))   # then EOF
        c.streams.append(FakeStream([sse('archive', rec(1200)), sse('loop', {'dateTime': 2})]))
        g = d.genLoopPackets()
        self.assertEqual(next(g)['dateTime'], 1)
        self.assertEqual(next(g)['dateTime'], 2)           # EOF -> backoff -> reconnect
        self.assertEqual(d.slept, [2])
        self.assertEqual([r['dateTime'] for r in d.genArchiveRecords(600)], [900, 1200])

    def test_archive_gap_before_buffer_is_fetched(self):
        c = FakeClient([rec(300), rec(600), rec(900), rec(1200)])
        d = driver(c)
        d._interval = 5
        d._seen_ts = 900
        d._add_archive(uwn.as_record(rec(1200)))   # live event after a failed gap fill: 600 and 900 are missing
        self.assertEqual([r['dateTime'] for r in d.genArchiveRecords(300)], [600, 900, 1200])

    def test_busy_409_and_errors(self):
        c = FakeClient()
        d = driver(c)
        c.streams += [uwn.HttpError(503, 'busy', 10), uwn.HttpError(409, 'off'),
                      OSError('refused'), FakeStream([sse('loop', {'dateTime': 5})])]
        self.assertEqual(next(d.genLoopPackets())['dateTime'], 5)
        self.assertEqual(d.slept, [10, 60, 4])    # Retry-After wins, 409 = fixed 60 s, then plain backoff
        self.assertEqual(d.backoff.fail(), 2)     # reset after data arrived

    def test_bad_json_ignored(self):
        c = FakeClient()
        d = driver(c)
        c.streams.append(FakeStream([b'event: loop\ndata: {oops\n\n', sse('loop', {'dateTime': 7})]))
        self.assertEqual(next(d.genLoopPackets())['dateTime'], 7)

    def test_port_follows_https(self):
        self.assertEqual(uwn.UWN(host='n').client.port, 80)
        self.assertEqual(uwn.UWN(host='n', https='True').client.port, 443)
        self.assertEqual(uwn.UWN(host='n', https='True', port='8443').client.port, 8443)

    def test_conf_stanza_holds_the_driver_defaults(self):
        # the [UWN] section written by install.py / reconfigure: every key, each
        # with the value the driver also uses when the key is missing
        keys = dict(l.split('=', 1) for l in uwn.CONF_STANZA.splitlines()
                    if '=' in l and not l.strip().startswith('#'))
        keys = {k.strip(): v.strip() for k, v in keys.items()}
        self.assertEqual(keys.pop('driver'), 'user.uwn')
        self.assertIn('host', keys)
        self.assertEqual(set(keys), {'host', 'port', 'https', 'verify_tls', 'timeout',
                                     'max_backoff', 'archive_wait', 'page_limit'})

        def state(d):
            c = d.client
            return (c.port, c.https, c.verify_tls, c.timeout, d.backoff.maximum, d.archive_wait, d.page_limit)
        self.assertEqual(state(uwn.UWN(**keys)), state(uwn.UWN(host=keys['host'])))

    def test_version_matches_installer_and_zip(self):
        text = (here / 'install.py').read_text()
        self.assertIn("version='%s'" % uwn.DRIVER_VERSION, text)
        sys.path.insert(0, str(here))
        import build_zip
        self.assertEqual(build_zip.version(), uwn.DRIVER_VERSION)

    def test_committed_zip_matches_sources(self):
        sys.path.insert(0, str(here))
        import build_zip
        import tempfile
        committed = here / ('weewx-uwn-%s.zip' % uwn.DRIVER_VERSION)
        self.assertTrue(committed.exists(), 'run python3 tools/weewx/build_zip.py and commit the ZIP')
        with tempfile.TemporaryDirectory() as d:
            fresh = build_zip.build(d)
            self.assertEqual(fresh.read_bytes(), committed.read_bytes(),
                             'the ZIP is older than the driver files: run python3 tools/weewx/build_zip.py')


if __name__ == '__main__':
    unittest.main()
