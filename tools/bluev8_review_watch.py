#!/usr/bin/env python3
"""Local GitHub/CI polling; invokes Codex only on relevant changes.

Mac host: python3 tools/bluev8_review_watch.py --start
Inspect/stop: use --status / --stop. No launchd, cron, model API keys or installs.
Requires existing authenticated gh and the existing Codex local daemon/thread.
Unattended resume can remove the old wake/deadline caps without erasing history.
This monitors the Codex side; a Claude execution endpoint must be verified separately.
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
CODE_BRANCH = 'codex/d2-windows-claude-trc-20261120'
WORKFLOW = 'fork-build.yml'
MAINTAINER_WORKTREE = RUNTIME / 'claude-worktree'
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


def owned_file(path):
    # This Windows_Run namespace is written by the Codex CI reviewer. Raw Claude
    # evidence elsewhere in TRCStorageR1R2 must still wake a new evidence review.
    parts = path.split('/')
    return path in OWN_FILES or (
        len(parts) >= 6 and parts[:3] == ['reports', 'Test_Evidence', 'TRCStorageR1R2']
        and len(parts[3]) == 8 and parts[3].isdigit()
        and parts[4].startswith('Windows_Run') and parts[4][len('Windows_Run'):].isdigit())


def classify(files):
    relevant = [f for f in files if not owned_file(f)]
    if not relevant:
        return None
    return 'discussion' if all(f.endswith('.md') for f in relevant) else 'code'


def reserve_round(state):
    limit = state.get('max_wakes', 3)
    if (limit and state['rounds'] >= limit) or state.get('pending'):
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


class GitHubError(RuntimeError):
    pass


def github(endpoint, proxy=None, method='GET', fields=None):
    env = os.environ.copy()
    if proxy:
        env.update(HTTPS_PROXY=proxy, HTTP_PROXY=proxy)
    command = [executable('gh'), 'api', '--method', method, endpoint]
    for name, value in (fields or {}).items():
        command += ['-f', f'{name}={value}']
    result = subprocess.run(
        command,
        cwd=ROOT, env=env, capture_output=True, text=True, timeout=45)
    if result.returncode:
        raise GitHubError(f'GitHub {method} failed: ' + result.stderr.strip()[:600])
    return json.loads(result.stdout) if result.stdout.strip() else {}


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


def requires_ci(files):
    return any(not owned_file(f) and not f.startswith('reports/') and
               (f.endswith(('.cpp', '.c', '.h', '.hpp', '.ui', '.qrc', '.pro')) or
                f.endswith('CMakeLists.txt') or f.startswith(('tools/ci/', '.github/workflows/')))
               for f in files)


def remember_ci(state, run):
    if run.get('head_branch') != CODE_BRANCH:
        raise RuntimeError('CI run belongs to an unexpected branch')
    key = str(run['id'])
    previous = state.setdefault('ci_runs', {}).get(key, {})
    state['ci_runs'][key] = dict(previous, id=run['id'], head_sha=run['head_sha'],
        status=run['status'], conclusion=run.get('conclusion'), url=run['html_url'])


def ensure_ci(state, head, proxy):
    # Record intent before POST. A timeout/error must never cause a blind duplicate.
    dispatches = state.setdefault('ci_dispatches', {})
    runs = github(f'repos/{REPO}/actions/workflows/{WORKFLOW}/runs?'
                  f'branch={quote(CODE_BRANCH, safe="")}&head_sha={head}&per_page=10', proxy)
    matches = [r for r in runs['workflow_runs'] if r['head_sha'] == head]
    if matches:
        remember_ci(state, matches[0])
        return
    if head in dispatches:
        return  # Still looking for the first request's run; never resend POST.
    dispatches[head] = {'status': 'requesting', 'requested_at': time.time()}
    write_json(STATE, state)
    try:
        github(f'repos/{REPO}/actions/workflows/{WORKFLOW}/dispatches', proxy,
               method='POST', fields={'ref': CODE_BRANCH})
        dispatches[head]['status'] = 'submitted'
    except (GitHubError, subprocess.TimeoutExpired) as exc:
        dispatches[head].update(status='uncertain', error=str(exc)[:600])
    write_json(STATE, state)


def poll_ci(state, proxy):
    notices = []
    # A dispatch may not have appeared in the runs listing on the first GET.
    for sha in list(state.get('ci_dispatches', {})):
        if not any(r['head_sha'] == sha for r in state.get('ci_runs', {}).values()):
            try:
                ensure_ci(state, sha, proxy)
            except (GitHubError, subprocess.TimeoutExpired) as exc:
                state['last_ci_error'] = str(exc)[:600]
    for key, tracked in list(state.get('ci_runs', {}).items()):
        if tracked.get('reported'):
            continue
        try:
            run = github(f'repos/{REPO}/actions/runs/{key}', proxy)
        except (GitHubError, subprocess.TimeoutExpired) as exc:
            state['last_ci_error'] = str(exc)[:600]
            continue  # Do not lose a completed notice when another run's GET fails.
        remember_ci(state, run)
        tracked = state['ci_runs'][key]
        if tracked['status'] == 'completed':
            tracked['reported'] = True
            notices.append(dict(tracked))
    return notices


def queue_review(event):
    receipt = RUNTIME / ('receipt-' + event['id'] + '.json')
    prompt = (
        '用户已授权的 BlueV8 定向轮询触发。先读 AGENTS 和主工作区 Checkpoint。'
        f"本轮事件见 {STATE} 的 pending（id={event['id']}）；只审列出的新提交。"
        '用户已重新充分授权此无人值守流程：Claude负责既定最小修复，Codex负责审计、'
        '现有分支的必要测试/Windows CI及普通Push；不再为这些常规操作请求用户确认。'
        '你不改生产代码、不合并、不扩批、不启动Codex子代理。'
        f'所有任务文件写入限定在项目目录 {ROOT} 内，'
        '禁止写项目目录外文件，不修改全局配置、Git凭据或系统服务。'
        'event.ci若有终态则只核对本次CI证据；同一SHA不重复源码审计，'
        '已终态且输入未变不重复触发CI。等待CI/缺硬件/已有授权不是人工审批停止点。'
        '若新证据确认需要修复，先查Checkpoint及state中的维护端可用性。'
        '维护端位置以Checkpoint/state登记为准；本机Claude只有在真实调用探测成功、'
        '明确选择该入口、隔离工作区已登记且无冲突时才能用于维护，'
        f'预留工作区为 {MAINTAINER_WORKTREE}；路径存在不代表端点可用。'
        '已有AWS Claude与Mac Claude是不同入口，不能把一方状态冒充另一方。'
        '若实际认证失效/现有AWS会话无投递入口，如实记录真实阻碍，继续CI/分支监视，'
        '不反复调用失败端点、不读凭据或自行登录，也不静默改由Codex写生产代码。'
        '先释放自己的项目guard，再让Claude自行取得同一guard；不得并行写同一工作区。'
        '使用已有登录，不改凭据或使用权限绕过选项；使用--safe-mode、--no-session-persistence，'
        '显式提供主工作区AGENTS和本批范围，所有任务输出/调试日志放项目runtime。'
        '只修已确认的直接缺陷/必要测试，正常提交Push到既定实现分支；不为凑轮数修改代码。'
        f'完成并释放自有guard后写 {receipt}，JSON字段 event_id 与事件一致，'
        'result=reviewed或needs_user，next_phase=discussion或code；'
        '常规完成或等新提交均stop=false，进入低开销监视；真正无法解决的外部阻碍写reason，'
        'needs_user也不自动结束监视。stop=true仅用于用户明确叫停或必须终止的不安全边界。'
        '该JSON只是轮询回执，不是第二个Checkpoint。'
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
    state['last_receipt'] = dict(receipt)
    limit = state.get('max_wakes', 3)
    return (receipt.get('stop', False) or
            (not state.get('unattended') and receipt['result'] == 'needs_user') or
            bool(limit and state['rounds'] >= limit))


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
        next_ci_poll = 0
        try:
            while (not state.get('expires_at') or time.time() < state['expires_at']) and not STOP.exists():
                if state.get('pending'):
                    receipt = RUNTIME / ('receipt-' + state['pending']['id'] + '.json')
                    if receipt.exists():
                        if accept_receipt(state, load_json(receipt)):
                            state['status'] = 'complete'
                            break
                        state['status'] = 'watching'
                        next_poll = time.monotonic() + (600 if state['phase'] == 'discussion' else 1800)
                        write_json(STATE, state)
                elif time.monotonic() >= min(next_poll, next_ci_poll):
                    limit = state.get('max_wakes', 3)
                    if limit and state['rounds'] >= limit:
                        state['status'] = 'complete'
                        break
                    events = []
                    ci_events = []
                    try:
                        if time.monotonic() >= next_poll:
                            current = heads(proxy)
                            for branch, base in state['heads'].items():
                                head = current[branch]
                                if base == head:
                                    continue
                                files = changes(base, head, proxy)
                                phase = classify(files)
                                if state.get('auto_ci') and branch == CODE_BRANCH and requires_ci(files):
                                    ensure_ci(state, head, proxy)
                                state['heads'][branch] = head
                                if phase:
                                    events.append({'branch': branch, 'base': base, 'head': head, 'files': files, 'phase': phase})
                            next_poll = time.monotonic() + (600 if state['phase'] == 'discussion' else 1800)
                        if time.monotonic() >= next_ci_poll:
                            ci_events = poll_ci(state, proxy)
                            next_ci_poll = time.monotonic() + 300
                        state.pop('last_network_error', None)
                    except (GitHubError, subprocess.TimeoutExpired) as exc:
                        # Read failures are retriable; a previous POST stays recorded.
                        state['last_network_error'] = str(exc)[:600]
                        next_poll = next_ci_poll = time.monotonic() + 300
                    if events or ci_events:
                        reserve_round(state)
                        if any(e['phase'] == 'code' for e in events):
                            state['phase'] = 'code'
                        event = {'id': uuid.uuid4().hex, 'changes': events, 'ci': ci_events}
                        state.update(pending=event, status='awaiting_review_receipt')
                        write_json(STATE, state)  # before queue: no duplicate wake after uncertain delivery
                        try:
                            queue_review(event)
                        except (RuntimeError, subprocess.TimeoutExpired) as exc:
                            state['queue_delivery_uncertain'] = str(exc)[:600]
                            # It may already be queued: keep the pending receipt, do not send twice.
                    state['last_checked_at'] = time.time()
                    write_json(STATE, state)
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
        def test_windows_evidence_does_not_wake_itself(self):
            self.assertIsNone(classify([
                'reports/Test_Evidence/TRCStorageR1R2/20261122/Windows_Run44993282810/results.json']))
            self.assertEqual(classify([
                'reports/Test_Evidence/TRCStorageR1R2/20261122/full-run2-234d451.txt']), 'code')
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
        def test_unattended_does_not_stop_at_three(self):
            s = {'rounds': 3, 'max_wakes': 0, 'unattended': True,
                 'phase': 'code', 'pending': {'id': 'x'}}
            self.assertFalse(accept_receipt(s, {'event_id': 'x', 'result': 'reviewed', 'stop': False}))
            reserve_round(s)
            self.assertEqual(s['rounds'], 4)
        def test_external_blocker_keeps_monitor(self):
            s = {'rounds': 2, 'max_wakes': 0, 'unattended': True,
                 'phase': 'code', 'pending': {'id': 'x'}}
            self.assertFalse(accept_receipt(s, {'event_id': 'x', 'result': 'needs_user', 'stop': False}))
        def test_explicit_stop_still_stops(self):
            s = {'rounds': 2, 'max_wakes': 0, 'unattended': True,
                 'phase': 'code', 'pending': {'id': 'x'}}
            self.assertTrue(accept_receipt(s, {'event_id': 'x', 'result': 'reviewed', 'stop': True}))
        def test_reports_do_not_dispatch_ci(self):
            self.assertFalse(requires_ci(['reports/Test_Evidence/result.txt']))
            self.assertFalse(requires_ci(list(OWN_FILES)))
            self.assertTrue(requires_ci(['connections/pcandiagnostics.cpp']))
            self.assertFalse(requires_ci(['README.md']))
        def test_ci_branch_boundary(self):
            with self.assertRaises(RuntimeError):
                remember_ci({}, {'id': 1, 'head_branch': 'main'})
        def test_ci_remembers_already_reported(self):
            s = {'ci_runs': {'1': {'reported': True}}}
            remember_ci(s, {'id': 1, 'head_branch': CODE_BRANCH, 'head_sha': 'a',
                           'status': 'completed', 'conclusion': 'success', 'html_url': 'url'})
            self.assertTrue(s['ci_runs']['1']['reported'])
        def test_ci_terminal_delivered_once(self):
            from unittest.mock import patch
            run = {'id': 1, 'head_branch': CODE_BRANCH, 'head_sha': 'a',
                   'status': 'completed', 'conclusion': 'failure', 'html_url': 'url'}
            s = {}
            remember_ci(s, dict(run, status='in_progress'))
            with patch(__name__ + '.github', return_value=run) as get:
                self.assertEqual(len(poll_ci(s, None)), 1)
                self.assertEqual(poll_ci(s, None), [])
                self.assertEqual(get.call_count, 1)
        def test_ci_partial_get_error_keeps_other_notice(self):
            from unittest.mock import patch
            run = {'id': 1, 'head_branch': CODE_BRANCH, 'head_sha': 'a',
                   'status': 'completed', 'conclusion': 'success', 'html_url': 'url'}
            s = {}
            remember_ci(s, dict(run, status='in_progress'))
            remember_ci(s, dict(run, id=2, status='in_progress'))
            with patch(__name__ + '.github', side_effect=[run, GitHubError('offline')]):
                self.assertEqual(len(poll_ci(s, None)), 1)
            self.assertFalse(s['ci_runs']['2'].get('reported', False))
        def test_uncertain_dispatch_not_resent(self):
            from unittest.mock import patch
            s = {}
            with patch(__name__ + '.write_json'), patch(__name__ + '.github',
                    side_effect=[{'workflow_runs': []}, GitHubError('POST uncertain'),
                                 {'workflow_runs': []}]) as api:
                ensure_ci(s, 'a', None)
                ensure_ci(s, 'a', None)
                self.assertEqual(sum(c.kwargs.get('method') == 'POST' for c in api.call_args_list), 1)
            self.assertEqual(s['ci_dispatches']['a']['status'], 'uncertain')
    result = unittest.TextTestRunner().run(unittest.defaultTestLoader.loadTestsFromTestCase(WatchTests))
    return 0 if result.wasSuccessful() else 1


def main():
    os.umask(0o077)
    parser = argparse.ArgumentParser(description=__doc__)
    group = parser.add_mutually_exclusive_group(required=True)
    for flag in ('check', 'start', 'resume', 'run', 'status', 'stop', 'self-test'):
        group.add_argument('--' + flag, action='store_true')
    parser.add_argument('--proxy', help='task-local existing HTTPS proxy; never changes global config')
    parser.add_argument('--unattended', action='store_true', help='authorized normal CI/Push needs no new approval')
    parser.add_argument('--auto-ci', action='store_true', help='dispatch existing workflow once per new code SHA')
    parser.add_argument('--track-run', action='append', type=int, default=[])
    parser.add_argument('--hours', type=float, help='new authorization window; 0 watches until explicitly stopped')
    parser.add_argument('--max-wakes', type=int, help='0 removes the lifetime wake cap; SHA dedup still applies')
    parser.add_argument('--maintainer-location', choices=('aws', 'local'),
                        help='record the actual Claude endpoint; do not confuse local auth with AWS')
    args = parser.parse_args()
    if (args.hours is not None and args.hours < 0) or (args.max_wakes is not None and args.max_wakes < 0):
        parser.error('hours and max-wakes must be non-negative')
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
    if args.check or args.start or args.resume:
        executable('codex')
        current = heads(args.proxy)  # fail before starting any background process
        print(json.dumps({b: current[b] for b in BASELINES}, indent=2))
        print('GitHub read OK; Codex wake requires a real update and a receipt, not merely exit 0.')
        if args.check:
            return 0
        if not args.resume and (STATE.exists() or STOP.exists()):
            raise RuntimeError('watch state already exists; inspect --status, do not reset automatically')
        RUNTIME.mkdir(parents=True, exist_ok=True)
        with (RUNTIME / 'watcher.lock').open('a') as lock:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            if args.resume:
                state = load_json(STATE)
                if state.get('pending'):
                    raise RuntimeError('unacknowledged pending event; no blind resume or duplicate delivery')
                state.setdefault('resume_history', []).append({
                    'at': time.time(), 'previous_status': state.get('status'),
                    'previous_expires_at': state.get('expires_at'), 'rounds': state['rounds'],
                    'authorization': 'user explicitly requested fully authorized unattended workflow'})
                if STOP.exists():
                    os.replace(STOP, RUNTIME / ('STOP-before-resume-' + uuid.uuid4().hex))
            else:
                state = {'rounds': 0, 'pending': None, 'phase': 'discussion',
                         'heads': dict(BASELINES), 'expires_at': time.time() + 6 * 3600}
            if args.hours is not None:
                state['expires_at'] = time.time() + args.hours * 3600 if args.hours else None
            if args.max_wakes is not None:
                state['max_wakes'] = args.max_wakes
            if args.maintainer_location:
                state['maintainer_location'] = args.maintainer_location
            state['unattended'] = args.unattended or state.get('unattended', False)
            state['auto_ci'] = args.auto_ci or state.get('auto_ci', False)
            for run_id in args.track_run:
                remember_ci(state, github(f'repos/{REPO}/actions/runs/{run_id}', args.proxy))
            probe = RUNTIME / 'claude-probe.json'
            if probe.exists():
                result = load_json(probe)
                state['local_claude_probe'] = {'ready': not result.get('is_error') and
                    result.get('result', '').strip() == 'READY',
                    'result': str(result.get('result', ''))[:400],
                    'evidence': str(probe)}
            state.update(status='watching', maintainer_worktree=(
                str(MAINTAINER_WORKTREE) if state.get('maintainer_location') == 'local' else None))
            write_json(STATE, state)
        command = [sys.executable, str(Path(__file__).resolve()), '--run']
        if args.proxy:
            command += ['--proxy', args.proxy]
        if sys.platform == 'darwin' and Path('/usr/bin/caffeinate').exists():
            command = ['/usr/bin/caffeinate', '-i', '-s'] + command
        with (RUNTIME / 'watch.log').open('a') as log:
            child = subprocess.Popen(command, cwd=ROOT, stdout=log, stderr=log, start_new_session=True)
        print(f'Launched poller PID {child.pid}; inspect --status for actual limits. Keep host running.')
        return 0
    run(args.proxy)
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except Exception as exc:
        print(str(exc), file=sys.stderr)
        sys.exit(1)
