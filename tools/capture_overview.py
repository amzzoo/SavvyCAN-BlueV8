#!/usr/bin/env python3
"""Overview of BlueV8 capture sessions (savvycan-cap#2: what the AFM disablers send).

    python -I tools/capture_overview.py <capture ZIP or session folder> ...

Reads each session's PEAK .trc inside a ZIP (without extracting it) or a folder, and prints:
  1. one line per session: send, ack or listen, seconds, error frames, the vehicle-state part of its name,
     and each ID as <R|T><id>:<frames>(<distinct payloads>u), most frames first; then, only when there are
     any, the sessions whose send record (send-session.jsonl) shows BlueV8 frames refused (queue full or
     over the send rate limit) with the settings of that session (savvycan-cap#5 7820385709: the GM logic
     sent 2571-2700 frames/s against a limit of 2000/s, so its answers waited about 1.25 s in a full queue
     or were refused, and a disabler never saw them in time);
  2. for listen sessions, one character per second: S = more than 20 frames that second, . = some, _ = none;
  3. savvycan-cap#4 18:34 ("关键是找到闭缸器发了哪些报文"): every frame received on a diagnostic request ID
     (OBD 0x7DF and 0x7E0-0x7E7, GMLAN 0x101, 29-bit 0x18DB33F1 and 0x18DAxxF1), so sent by another
     node, such as a disabler, never by BlueV8 (its own frames are Tx). The same ID and bytes again in a
     session make one line: first time, count, last time. Each is decoded as ISO-TP (single, first,
     consecutive or flow control frame) with the service name of a request.

Why the second part (savvycan-cap#3): in listen mode the PCAN does not acknowledge. With no other
active node on the bus, a sender repeats each frame without end, so the same frame shows hundreds of
times a second with error frames ("S"). Normal rates (".") mean some other node acknowledges, for
example a disabler that is plugged in even when it sends nothing. Send sessions, and ack sessions (the
ACK checkbox below Start), acknowledge themselves, so they never show this.

Standard library only; run it with -I on downloaded data (it never runs code from the input).
"""
import collections
import json
import os
import sys
import zipfile


SEND_RECORD = 'send-session.jsonl'


def sessions(path):
    """(name, lines of its .trc, text of its send-session.jsonl or None) for each session in a ZIP or a
    folder (one level of subfolders)."""
    if zipfile.is_zipfile(path):
        with zipfile.ZipFile(path) as z:
            names = {i.filename.replace('\\', '/'): i for i in z.infolist()}
            for info in sorted(z.infolist(), key=lambda i: i.filename):
                if info.filename.lower().endswith('.trc'):
                    parts = info.filename.replace('\\', '/').split('/')
                    name = parts[-2] if len(parts) > 1 else os.path.basename(path)
                    record = names.get('/'.join(parts[:-1] + [SEND_RECORD]))
                    yield (name, z.read(info).decode('utf-8', 'replace').splitlines(),
                           z.read(record).decode('utf-8', 'replace') if record else None)
        return
    folders = [path] + sorted(os.path.join(path, d) for d in os.listdir(path)
                              if os.path.isdir(os.path.join(path, d)))
    for folder in folders:
        record = os.path.join(folder, SEND_RECORD)
        text = None
        if os.path.isfile(record):
            with open(record, encoding='utf-8', errors='replace') as h:
                text = h.read()
        for f in sorted(os.listdir(folder)):
            if f.lower().endswith('.trc'):
                with open(os.path.join(folder, f), encoding='utf-8', errors='replace') as h:
                    yield os.path.basename(folder), h.read().splitlines(), text


def refusals(record):
    """'<n> of <submitted> refused: ...' from a send-session.jsonl text when it refused frames, else None."""
    settings, counters = {}, {}
    for line in (record or '').splitlines():
        try:
            entry = json.loads(line)
        except ValueError:
            continue
        if isinstance(entry, dict) and entry.get('type') == 'header':
            settings = entry.get('settings') or {}
        elif isinstance(entry, dict) and entry.get('type') == 'final':
            counters = entry.get('counters') or {}
    full, limited = counters.get('queue_full', 0), counters.get('rate_limited', 0)
    if not full and not limited:
        return None
    rate, queue = settings.get('max_frames_per_second'), settings.get('queue_capacity')
    text = '%d of %d refused: queue full %d, rate limited %d (Send rate limit %s, Queue %s' % (
        full + limited, counters.get('submitted', 0), full, limited, '%s/s' % rate if rate else 'unlimited', queue)
    if rate and queue:
        text += '; a full queue holds a frame %.2f s' % (queue / rate)
    return text + ')'


def frames(lines):
    """(ms, 'Rx'|'Tx'|'Error', id or None, payload or None) for each frame line of a PEAK trace."""
    for line in lines:
        if line.startswith(';'):
            continue
        p = line.split()
        if len(p) < 4:
            continue
        try:
            ms = float(p[1])
        except ValueError:
            continue
        if p[2] == 'Error':
            yield ms, 'Error', None, None
        elif p[2] in ('Rx', 'Tx'):
            try:
                dlc = int(p[4])
            except (IndexError, ValueError):
                continue
            yield ms, p[2], p[3], ' '.join(p[5:5 + dlc])


REQUEST_IDS = {'07DF', '0101'} | {'07E%X' % i for i in range(8)}
SERVICES = {0x01: 'current data', 0x02: 'freeze frame', 0x03: 'stored DTCs', 0x04: 'clear DTCs',
            0x07: 'pending DTCs', 0x09: 'vehicle information', 0x0A: 'permanent DTCs',
            0x10: 'diagnostic session control', 0x11: 'ECU reset', 0x14: 'clear diagnostic information',
            0x19: 'read DTC information', 0x1A: 'read data by identifier (GMLAN)', 0x20: 'return to normal (GMLAN)',
            0x22: 'read data by identifier', 0x23: 'read memory by address', 0x27: 'security access',
            0x28: 'communication control', 0x2C: 'define data identifier', 0x2E: 'write data by identifier',
            0x2F: 'input output control', 0x31: 'routine control', 0x34: 'request download',
            0x36: 'transfer data', 0x3B: 'write data by identifier (GMLAN)', 0x3E: 'tester present',
            0x85: 'control DTC setting', 0xA2: 'report programmed state (GMLAN)',
            0xA5: 'programming mode (GMLAN)', 0xA9: 'read DTC by status (GMLAN)',
            0xAA: 'read data by packet identifier (GMLAN)', 0xAE: 'device control (GMLAN)'}


def request_id(ident):
    """Whether a frame ID is a diagnostic request (tester to ECU) ID."""
    i = ident.upper().zfill(4)
    return i in REQUEST_IDS or i == '18DB33F1' or (len(i) == 8 and i.startswith('18DA') and i.endswith('F1'))


def decode(ident, data):
    """The ISO-TP frame type and, for a request, its service: e.g. 'single frame: 09 vehicle information, 02'."""
    try:
        b = [int(x, 16) for x in data.split()]
    except ValueError:
        return '?'
    if ident.upper().zfill(4) == '0101' and b[:1] == [0xFE]:
        b = b[1:]  # GMLAN functional requests: target address FE (all nodes) first
    if not b:
        return 'no data'
    kind, low = b[0] >> 4, b[0] & 15
    if kind == 0 and 1 <= low < len(b):
        rest = ' '.join('%02X' % x for x in b[2:1 + low])
        return 'single frame: %02X %s%s' % (b[1], SERVICES.get(b[1], 'service'), ', ' + rest if rest else '')
    if kind == 1 and len(b) > 2:
        return 'first frame of %d bytes: %02X %s' % ((low << 8) | b[1], b[2], SERVICES.get(b[2], 'service'))
    if kind == 2:
        return 'consecutive frame %d' % low
    if kind == 3 and len(b) > 2:
        status = {0: 'continue', 1: 'wait', 2: 'overflow'}.get(low, 'status %d' % low)
        return 'flow control: %s, block size %d, STmin %d' % (status, b[1], b[2])
    return 'not ISO-TP'


def label(name):
    """The vehicle-state part of a session name (between the time and _jsv/_send/_ack/_listen)."""
    rest = name.split('_', 2)[2] if name.count('_') >= 2 else name
    for end in ('_jsv', '_send_', '_ack_', '_listen_'):
        if end in rest:
            rest = rest.split(end)[0]
    return rest


def main(paths):
    timelines = []
    requests = []
    refused = []
    for path in paths:
        for name, lines, record in sessions(path):
            count = collections.Counter()
            payloads = collections.defaultdict(set)
            per_second = collections.Counter()
            seen = {}  # (id, data) of a received request -> [first ms, count, last ms]
            errors = 0
            last = 0.0
            for ms, kind, ident, data in frames(lines):
                last = max(last, ms)
                if kind == 'Error':
                    errors += 1
                    continue
                count[(kind, ident)] += 1
                payloads[(kind, ident)].add(data)
                if kind == 'Rx':
                    per_second[int(ms // 1000)] += 1
                    if request_id(ident):
                        s = seen.setdefault((ident, data), [ms, 0, ms])
                        s[1] += 1
                        s[2] = ms
            for (ident, data), (first, n, final) in sorted(seen.items(), key=lambda kv: kv[1][0]):
                requests.append((name[:17], first, n, final, ident, data))
            mode = next((m for m in ('send', 'ack', 'listen') if f'_{m}_' in name), '?')
            ids = ' '.join(f'{k[0]}{i}:{n}({len(payloads[(k, i)])}u)'
                           for (k, i), n in sorted(count.items(), key=lambda kv: (-kv[1], kv[0])))
            print(f'{name[:17]:17} {mode:6} {last / 1000:6.0f}s err={errors:<5} {label(name)[:28]:28} {ids}')
            r = refusals(record)
            if r:
                refused.append(f'{name[:17]} {r}')
            if mode == 'listen':
                seconds = int(last // 1000) + 1
                timelines.append((name[:17], label(name)[:12],
                                  ''.join('S' if per_second[s] > 20 else ('.' if per_second[s] else '_')
                                          for s in range(seconds))))
    if refused:
        print('\nBlueV8 frames refused (its answers wait in the queue or are lost; see send-session.jsonl)')
        print('\n'.join(refused))
    if timelines:
        print('\nlisten sessions, one character a second (S: over 20 frames, .: some, _: none)')
        for when, what, line in timelines:
            print(f'{when} {what:12} {line}')
    print('\nframes received on diagnostic request IDs (sent by another node, such as a disabler; never BlueV8)')
    for when, first, n, final, ident, data in requests:
        times = f'{first / 1000:8.3f}s' + (f' x{n} to {final / 1000:.3f}s' if n > 1 else '')
        print(f'{when} {times} {ident:>8} {data}  {decode(ident, data)}')
    if not requests:
        print('none')


if __name__ == '__main__':
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    main(sys.argv[1:])
