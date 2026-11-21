#!/usr/bin/env python3
"""Bounded, local GitHub polling; invokes Codex only on relevant changes.

Mac host: python3 tools/bluev8_review_watch.py --start
Inspect/stop: use --status / --stop. No launchd, cron, model API keys or installs.
Requires existing authenticated gh and the existing Codex local daemon/thread.
This starts only the Codex side; it cannot start or configure Claude's session.
"""
import argparse
import fcntl
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time
import unittest
import uuid
from urllib.parse import quote

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'reports/Development/backup-runtime/trc-review-watch'
STATE = RUNTIME / 'state.json'
STOP = RUNTIME / 'STOP'
REPO = 'amzzoo/SavvyCAN-BlueV8'
THREAD = '01a1ac0a-0ee4-7362-a26f-c177c6a95ffb'
BASELINES = {
    'claude/trc-fixes-audit-20261120': '0e22ab6e11ca352cc694ec52fbe36598efe2991d',
    'codex/d2-windows-claude-trc-20261120': 'ae54e8a099b701961a31a37f7a1ce99611776cf6',
}
OWN_FILES = {
    'PROJECT_STATUS.md', 'reports/Development/SESSION_HANDOFF.md',
    'tools/bluev8_review_watch.py',
    'reports/Audit/2026-11-20_TRC_Storage_Audit_Codex_Review.md',
    'reports/Audit/2026-11-21_TRC_Storage_Fixes_Codex_Review.md',
    'reports/Audit/2026-11-22_TRC_Fixes_Audit_Codex_Response.md',
}


def write_json(path, data):
    temporary = path.with_name(path.name + '.tmp-' + uuid.uuid4().hex)
    with temporary.open('x', encoding='utf-8') as out:
        json.dump(data, out, ensure_ascii=False, indent=2)
        out.flush()
        os.fsync(out.fileno())
    os.replace(temporary, path)


def load_json(path):
    return json.loads(path.read_text(encoding='utf-8'))


def classify(files):
    relevant = [f for f in files if f not in OWN_FILES]
    if not relevant:
        return None
    return 'discussion' if all(f.endswith('.md') for f in relevant) else 'code'


def reserve_round(state):
    if state['rounds'] >= 3 or state.get('pending'):
        raise RuntimeError('round limit reached or previous review still awaiting receipt')
    state['rounds'] += 1


def executable(name):
    found = shutil.which(name)
    known = Path.home() / '.local/bin' / name
    if not found and known.is_file():
        found = str(known)
    if not found:
        raise RuntimeError(f'{name} not found; no automatic installation')
    return found


def github(endpoint, proxy=None):
    env = os.environ.copy()
    if proxy:
        env.update(HTTPS_PROXY=proxy, HTTP_PROXY=proxy)
    result = subprocess.run(
        [executable('gh'), 'api', '--method', 'GET', endpoint],
        cwd=ROOT, env=env, capture_output=True, text=True, timeout=45)
    if result.returncode:
        raise RuntimeError('GitHub read failed: ' + result.stderr.strip()[:600])
    return json.loads(result.stdout)


def heads(proxy):
    rows = github(f'repos/{REPO}/branches?per_page=100', proxy)
    result = {r['name']: r['commit']['sha'] for r in rows}
    if any(branch not in result for branch in BASELINES):
        raise RuntimeError('expected branch missing; no automatic branch substitution')
    return result


def changes(base, head, proxy):
    comparison = github(f'repos/{REPO}/compare/{quote(base, safe="")}...{quote(head, safe="")}', proxy)
    if comparison['status'] not in ('ahead', 'identical'):
        raise RuntimeError('unexpected divergent/rewritten history; user review required')
    if len(comparison.get('files', [])) >= 300:
        raise RuntimeError('diff may be truncated; stop rather than omit files')
    files = []
    for item in comparison.get('files', []):
        files.append(item['filename'])
        if item.get('previous_filename'):
            files.append(item['previous_filename'])
    return files


def queue_review(event):
    receipt = RUNTIME / ('receipt-' + event['id'] + '.json')
    prompt = (
        '用户已授权的 BlueV8 定向轮询触发。先读 AGENTS 和主工作区 Checkpoint。'
        f"本轮事件见 {STATE} 的 pending（id={event['id']}）；只审列出的新提交。"
        'Claude负责R1/R2最小修复，你只审计并提交反馈，不改生产代码、不合并、不扩批或调用子代理。'
        f'本轮新增权限仅用于联网和完成GitHub轮询/定向复核；所有任务文件写入限定在 {ROOT} 内，'
        '禁止写项目目录外文件，不修改全局配置、Git凭据或系统服务。'
        '核对既有测试证据，不为收尾重跑旧CI；同一SHA不重复审。'
        f'完成并释放自有guard后写 {receipt}，JSON字段 event_id 与事件一致，'
        'result=reviewed或needs_user，next_phase=discussion或code；'
        '无未决问题或需用户决定时 stop=true，否则 false。该JSON只是轮询回执，不是第二个Checkpoint。'
    )
    result = subprocess.run(
        [executable('codex'), 'queue', '--thread', THREAD, '--message', prompt, '--resume'],
        cwd=ROOT, capture_output=True, text=True, timeout=60)
    # CLI may exit 0 even when resume failed; do not blindly enqueue again.
    if result.returncode or 'warning' in result.stderr.lower():
        raise RuntimeError('Codex queue/resume not confirmed (may already be queued): ' + result.stderr.strip()[:600])


def accept_receipt(state, receipt):
    if receipt.get('event_id') != state['pending']['id']:
        raise RuntimeError('receipt event mismatch')
    if receipt.get('result') not in ('reviewed', 'needs_user'):
        raise RuntimeError('unrecognized receipt result')
    phase = receipt.get('next_phase', state['phase'])
    if phase not in ('discussion', 'code'):
        raise RuntimeError('invalid receipt phase')
    if not isinstance(receipt.get('stop', False), bool):
        raise RuntimeError('invalid stop flag')
    state['phase'] = phase
    state['pending'] = None
    return receipt.get('stop', False) or receipt['result'] == 'needs_user' or state['rounds'] >= 3


def run(proxy):
    RUNTIME.mkdir(parents=True, exist_ok=True)
    with (RUNTIME / 'watcher.lock').open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        state = load_json(STATE) if STATE.exists() else {
            'rounds': 0, 'pending': None, 'phase': 'discussion',
            'heads': dict(BASELINES), 'expires_at': time.time() + 6 * 3600}
        if state.get('status') in ('stopped', 'error', 'timeout', 'complete'):
            raise RuntimeError('previous run ended; no automatic reset of round limit')
        state.update(pid=os.getpid(), status='watching')
        write_json(STATE, state)
        next_poll = 0
        try:
            while time.time() < state['expires_at'] and not STOP.exists():
                if state.get('pending'):
                    receipt = RUNTIME / ('receipt-' + state['pending']['id'] + '.json')
                    if receipt.exists():
                        if accept_receipt(state, load_json(receipt)):
                            state['status'] = 'complete'
                            break
                        state['status'] = 'watching'
                        next_poll = time.monotonic() + (600 if state['phase'] == 'discussion' else 1800)
                        write_json(STATE, state)
                elif time.monotonic() >= next_poll:
                    if state['rounds'] >= 3:
                        state['status'] = 'complete'
                        break
                    current = heads(proxy)
                    events = []
                    for branch, base in state['heads'].items():
                        head = current[branch]
                        if base == head:
                            continue
                        files = changes(base, head, proxy)
                        phase = classify(files)
                        state['heads'][branch] = head
                        if phase:
                            events.append({'branch': branch, 'base': base, 'head': head, 'files': files, 'phase': phase})
                    if events:
                        reserve_round(state)
                        if any(e['phase'] == 'code' for e in events):
                            state['phase'] = 'code'
                        event = {'id': uuid.uuid4().hex, 'changes': events}
                        state.update(pending=event, status='awaiting_review_receipt')
                        write_json(STATE, state)  # before queue: no duplicate wake after uncertain delivery
                        queue_review(event)
                    state['last_checked_at'] = time.time()
                    write_json(STATE, state)
                    next_poll = time.monotonic() + (600 if state['phase'] == 'discussion' else 1800)
                time.sleep(5)
            if state['status'] not in ('complete', 'error'):
                state['status'] = 'stopped' if STOP.exists() else 'timeout'
        except Exception as exc:
            state.update(status='error', error=str(exc))
            raise
        finally:
            write_json(STATE, state)


def self_test():
    class WatchTests(unittest.TestCase):
        def test_no_self_trigger(self):
            self.assertIsNone(classify(list(OWN_FILES)))
        def test_real_update(self):
            self.assertEqual(classify(['reports/Audit/new_ClaudeCode_Response.md']), 'discussion')
            self.assertEqual(classify(['connections/pcandiagnostics.cpp']), 'code')
        def test_three_round_limit(self):
            s = {'rounds': 0}
            for _ in range(3):
                reserve_round(s)
            with self.assertRaises(RuntimeError):
                reserve_round(s)
        def test_one_pending(self):
            with self.assertRaises(RuntimeError):
                reserve_round({'rounds': 1, 'pending': {'id': 'x'}})
        def test_receipt(self):
            s = {'rounds': 1, 'phase': 'discussion', 'pending': {'id': 'x'}}
            with self.assertRaises(RuntimeError):
                accept_receipt(s, {'event_id': 'wrong', 'result': 'reviewed'})
            self.assertFalse(accept_receipt(s, {'event_id': 'x', 'result': 'reviewed', 'next_phase': 'code'}))
            self.assertEqual(s['phase'], 'code')
            self.assertIsNone(s['pending'])
    result = unittest.TextTestRunner().run(unittest.defaultTestLoader.loadTestsFromTestCase(WatchTests))
    return 0 if result.wasSuccessful() else 1


def main():
    os.umask(0o077)
    parser = argparse.ArgumentParser(description=__doc__)
    group = parser.add_mutually_exclusive_group(required=True)
    for flag in ('check', 'start', 'run', 'status', 'stop', 'self-test'):
        group.add_argument('--' + flag, action='store_true')
    parser.add_argument('--proxy', help='task-local existing HTTPS proxy; never changes global config')
    args = parser.parse_args()
    if args.self_test:
        return self_test()
    if args.status:
        print(json.dumps(load_json(STATE), ensure_ascii=False, indent=2) if STATE.exists() else 'NOT STARTED')
        return 0
    if args.stop:
        RUNTIME.mkdir(parents=True, exist_ok=True)
        STOP.touch(exist_ok=True)
        print('Stop requested; an already queued model turn is not cancelled by this flag.')
        return 0
    if args.check or args.start:
        executable('codex')
        current = heads(args.proxy)  # fail before starting any background process
        print(json.dumps({b: current[b] for b in BASELINES}, indent=2))
        print('GitHub read OK; Codex wake requires a real update and a receipt, not merely exit 0.')
        if args.check:
            return 0
        if STATE.exists() or STOP.exists():
            raise RuntimeError('watch state already exists; inspect --status, do not reset automatically')
        RUNTIME.mkdir(parents=True, exist_ok=True)
        command = [sys.executable, str(Path(__file__).resolve()), '--run']
        if args.proxy:
            command += ['--proxy', args.proxy]
        if sys.platform == 'darwin' and Path('/usr/bin/caffeinate').exists():
            command = ['/usr/bin/caffeinate', '-i', '-s'] + command
        with (RUNTIME / 'watch.log').open('a') as log:
            child = subprocess.Popen(command, cwd=ROOT, stdout=log, stderr=log, start_new_session=True)
        print(f'Launched poller PID {child.pid}; inspect --status. Max 3 model wakes / 6 hours. Keep host running.')
        return 0
    run(args.proxy)
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except Exception as exc:
        print(str(exc), file=sys.stderr)
        sys.exit(1)
