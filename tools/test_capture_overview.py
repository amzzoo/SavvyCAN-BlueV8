"""Tests of tools/capture_overview.py. Run: python -I tools/test_capture_overview.py."""
import contextlib
import io
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import capture_overview as c  # noqa: E402

TRACE = """;$FILEVERSION=1.1
;   Message Number
     1)       100.0  Tx         07DF  8  02 09 02 AA AA AA AA AA
     2)       105.0  Rx         07E8  8  10 14 49 02 01 32 54 32
     3)       106.0  Rx         07E0  8  30 00 00 00 00 00 00 00
     4)       107.0  Tx         07E0  8  30 00 03 00 00 00 00 00
     5)      5050.9  Rx     18DA11F1  8  02 09 02 00 00 00 00 00
     6)      6000.0  Rx         0101  8  FE 01 3E 00 00 00 00 00
     7)      7000.0  Rx         0101  8  FE 01 3E 00 00 00 00 00
     8)      8000.0  Rx         0101  8  FE 01 3E 00 00 00 00 00
     9)      9000.0  Rx         07E0  8  10 0B 2E F1 90 41 42 43
    10)      9001.0  Rx         07E0  8  21 44 45 46 47 48 49 00
    11)      9500.0  Rx         045A  8  01 02 03 04 05 06 07 08
    12)      9600.0  Rx     18DB33F1  8  03 22 F1 90 00 00 00 00
    13)      9700.0  Rx     18DAF110  8  03 7F 22 31 00 00 00 00
"""


class CaptureOverviewTest(unittest.TestCase):
    def run_on(self, trace, record=None):
        with tempfile.TemporaryDirectory() as root:
            session = os.path.join(root, '20261218_10-00-00_KeyRun_disabler-Carbyte_listen_S01_10s')
            os.mkdir(session)
            with open(os.path.join(session, 'x.trc'), 'w', encoding='utf-8') as f:
                f.write(trace)
            if record is not None:
                with open(os.path.join(session, 'send-session.jsonl'), 'w', encoding='utf-8') as f:
                    f.write(record)
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                c.main([root])
            return out.getvalue()

    def test_requests_of_other_nodes(self):
        # savvycan-cap#4 18:34: what a disabler sends. Only frames received on request IDs; BlueV8's own
        # (Tx), ECU answers (0x7E8, 0x18DAF110) and other IDs (0x45A) are not listed.
        out = self.run_on(TRACE)
        lines = out.split('frames received on diagnostic request IDs')[1].strip().splitlines()[1:]
        self.assertEqual(len(lines), 6, out)
        self.assertIn('0.106s     07E0 30 00 00 00 00 00 00 00  flow control: continue, block size 0, STmin 0',
                      lines[0])
        self.assertIn('5.051s 18DA11F1 02 09 02 00 00 00 00 00  single frame: 09 vehicle information, 02', lines[1])
        # the same frame again: one line with its count and last time; GMLAN FE (all nodes) skipped
        self.assertIn('6.000s x3 to 8.000s     0101 FE 01 3E', lines[2])
        self.assertIn('single frame: 3E tester present', lines[2])
        self.assertIn('first frame of 11 bytes: 2E write data by identifier', lines[3])
        self.assertIn('consecutive frame 1', lines[4])
        self.assertIn('18DB33F1 03 22 F1 90 00 00 00 00  single frame: 22 read data by identifier, F1 90', lines[5])
        self.assertNotIn('07E8', '\n'.join(lines))
        self.assertNotIn('18DAF110', '\n'.join(lines))

    def test_none(self):
        out = self.run_on(';$FILEVERSION=1.1\n     1)       100.0  Rx         045A  8  01 02 03 04 05 06 07 08\n')
        self.assertTrue(out.rstrip().endswith('never BlueV8)\nnone'), out)

    def test_refused_frames(self):
        # savvycan-cap#5 7820385709: the logic sent more than the send rate limit, so the queue stayed full
        # and the answers to a disabler waited 1.25 s or were refused. Listed with the session's settings.
        header = '{"type":"header","settings":{"max_frames_per_second":2000,"queue_capacity":2506}}'
        final = '{"type":"final","counters":{"submitted":185799,"queue_full":23135,"rate_limited":18548}}'
        out = self.run_on(TRACE, header + '\n' + final + '\n')
        self.assertIn('BlueV8 frames refused', out)
        self.assertIn('20261218_10-00-00 41683 of 185799 refused: queue full 23135, rate limited 18548 '
                      '(Send rate limit 2000/s, Queue 2506; a full queue holds a frame 1.25 s)', out)
        unlimited = '{"type":"header","settings":{"max_frames_per_second":0,"queue_capacity":256}}'
        out = self.run_on(TRACE, unlimited + '\n' + final.replace('"rate_limited":18548', '"rate_limited":0') + '\n')
        self.assertIn('23135 of 185799 refused: queue full 23135, rate limited 0 (Send rate limit unlimited, '
                      'Queue 256)', out)
        # nothing refused, no record, or a record cut short: no such section
        for record in (header + '\n' + final.replace('23135', '0').replace('18548', '0') + '\n', None,
                       header + '\n{"type":"fin'):
            self.assertNotIn('BlueV8 frames refused', self.run_on(TRACE, record), record)

    def test_request_ids(self):
        for ident in ('07DF', '07E0', '07E7', '0101', '101', '18DB33F1', '18DA10F1', '18da11f1'):
            self.assertTrue(c.request_id(ident), ident)
        for ident in ('07E8', '07EF', '045A', '18DAF110', '18DB33F2', '0100'):
            self.assertFalse(c.request_id(ident), ident)


if __name__ == '__main__':
    unittest.main()
