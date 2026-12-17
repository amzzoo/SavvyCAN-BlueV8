#!/usr/bin/env python3
"""Overview of BlueV8 capture sessions (savvycan-cap#2: what the AFM disablers send).

    python -I tools/capture_overview.py <capture ZIP or session folder> ...

Reads each session's PEAK .trc inside a ZIP (without extracting it) or a folder, and prints:
  1. one line per session: send, ack or listen, seconds, error frames, the vehicle-state part of its name,
     and each ID as <R|T><id>:<frames>(<distinct payloads>u), most frames first;
  2. for listen sessions, one character per second: S = more than 20 frames that second, . = some, _ = none.

Why the second part (savvycan-cap#3): in listen mode the PCAN does not acknowledge. With no other
active node on the bus, a sender repeats each frame without end, so the same frame shows hundreds of
times a second with error frames ("S"). Normal rates (".") mean some other node acknowledges, for
example a disabler that is plugged in even when it sends nothing. Send sessions, and ack sessions (the
ACK checkbox below Start), acknowledge themselves, so they never show this.

Standard library only; run it with -I on downloaded data (it never runs code from the input).
"""
import collections
import os
import sys
import zipfile


def sessions(path):
    """(name, lines of its .trc) for each session in a ZIP or a folder (one level of subfolders)."""
    if zipfile.is_zipfile(path):
        with zipfile.ZipFile(path) as z:
            for info in sorted(z.infolist(), key=lambda i: i.filename):
                if info.filename.lower().endswith('.trc'):
                    parts = info.filename.replace('\\', '/').split('/')
                    name = parts[-2] if len(parts) > 1 else os.path.basename(path)
                    yield name, z.read(info).decode('utf-8', 'replace').splitlines()
        return
    folders = [path] + sorted(os.path.join(path, d) for d in os.listdir(path)
                              if os.path.isdir(os.path.join(path, d)))
    for folder in folders:
        for f in sorted(os.listdir(folder)):
            if f.lower().endswith('.trc'):
                with open(os.path.join(folder, f), encoding='utf-8', errors='replace') as h:
                    yield os.path.basename(folder), h.read().splitlines()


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


def label(name):
    """The vehicle-state part of a session name (between the time and _jsv/_send/_ack/_listen)."""
    rest = name.split('_', 2)[2] if name.count('_') >= 2 else name
    for end in ('_jsv', '_send_', '_ack_', '_listen_'):
        if end in rest:
            rest = rest.split(end)[0]
    return rest


def main(paths):
    timelines = []
    for path in paths:
        for name, lines in sessions(path):
            count = collections.Counter()
            payloads = collections.defaultdict(set)
            per_second = collections.Counter()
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
            mode = next((m for m in ('send', 'ack', 'listen') if f'_{m}_' in name), '?')
            ids = ' '.join(f'{k[0]}{i}:{n}({len(payloads[(k, i)])}u)'
                           for (k, i), n in sorted(count.items(), key=lambda kv: (-kv[1], kv[0])))
            print(f'{name[:17]:17} {mode:6} {last / 1000:6.0f}s err={errors:<5} {label(name)[:28]:28} {ids}')
            if mode == 'listen':
                seconds = int(last // 1000) + 1
                timelines.append((name[:17], label(name)[:12],
                                  ''.join('S' if per_second[s] > 20 else ('.' if per_second[s] else '_')
                                          for s in range(seconds))))
    if timelines:
        print('\nlisten sessions, one character a second (S: over 20 frames, .: some, _: none)')
        for when, what, line in timelines:
            print(f'{when} {what:12} {line}')


if __name__ == '__main__':
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    main(sys.argv[1:])
