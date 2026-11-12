#!/usr/bin/env python3
"""Fail-closed, disabled-by-default BlueV8 snapshot backup preparation.

Backups use a separate ref and a temporary index: the development HEAD, branch
and staging area are never moved. Activation is a separate manual procedure.
"""
import argparse
from contextlib import contextmanager
from datetime import datetime, timedelta
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
import uuid

RUNTIME = 'reports/Development/backup-runtime'
AUDIT = 'reports/Development/GIT_BACKUP_AUDIT.json'
MAIN = 'refs/heads/main'
BACKUP = 'refs/heads/backup/automatic'
LOCAL_BACKUP = 'refs/bluev8/automatic-backup'
MAX_BYTES = 5 * 1024 * 1024
SECRET = [
    re.compile(rb'-----BEGIN (?:[A-Z]+ )*PRIVATE KEY-----'),
    re.compile(rb'\bgh[pousr]_[A-Za-z0-9]{30,}\b'),
    re.compile(rb'\bgithub_pat_[A-Za-z0-9_]{40,}\b'),
    re.compile(rb'\bAKIA[A-Z0-9]{16}\b'),
    re.compile(rb'https?://[^\s/:@]+:[^\s/@]+@'),
    re.compile(rb'(?i)\b(?:password|api[_-]?key|client[_-]?secret|access[_-]?token)\b\s*[:=]\s*["\x27][A-Za-z0-9_+/=-]{20,}["\x27]'),
]
BLOCKED_PARTS = {'.git', '.aws', '.ssh', '.codex', '.agents', '__pycache__',
                 'node_modules', '.pytest_cache', 'Restricted', 'sdk', 'SDK',
                 'captures', 'logs', 'CMakeFiles'}
BLOCKED_SUFFIXES = {'.zip', '.7z', '.gz', '.tar', '.pem', '.key', '.p12', '.pfx',
                    '.keystore', '.exe', '.dll', '.lib', '.so', '.dylib', '.a',
                    '.o', '.obj', '.pyc', '.dmp', '.core', '.dmg', '.app'}


def now():
    return datetime.now().astimezone()


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def excluded(name):
    p = Path(name)
    if any(c in BLOCKED_PARTS or c.startswith('PCAN-Basic') for c in p.parts):
        return True
    if name.startswith(RUNTIME + '/'):
        return True
    if name.startswith('reports/D1_baseline_') and '/source/' in name:
        return True
    return (p.name == '.DS_Store' or p.name.startswith('.env') or
            p.name in {'credentials.json', 'secrets.json', 'CMakeCache.txt',
                       'PCANBasic.h', 'PCANBasic.hpp', 'id_rsa', 'id_ed25519'} or
            p.suffix.lower() in BLOCKED_SUFFIXES or
            any(c.startswith(('cmake-build-', 'build-')) or c in {'build', '.dSYM'} for c in p.parts))


def inventory(root, include_audit=False):
    """Never read excluded credential/SDK files; report rules, not matched secrets."""
    files, skips, risks = {}, [], []
    for base, dirs, names in os.walk(root, followlinks=False):
        for d in list(dirs):
            rel = str((Path(base) / d).relative_to(root))
            if excluded(rel + '/_') or d in BLOCKED_PARTS:
                skips.append({'path': rel + '/', 'reason': 'excluded_directory'})
                dirs.remove(d)
            elif (Path(base) / d).is_symlink():
                risks.append({'path': rel, 'reason': 'symlink_directory'})
                dirs.remove(d)
        for n in sorted(names):
            p = Path(base) / n
            rel = str(p.relative_to(root))
            if rel == AUDIT and not include_audit:
                continue  # This manifest cannot contain its own byte hash.
            if excluded(rel):
                skips.append({'path': rel, 'reason': 'excluded_path'})
                continue
            if p.is_symlink() or not p.is_file():
                risks.append({'path': rel, 'reason': 'non_regular_file'})
                continue
            if p.stat().st_size > MAX_BYTES:
                skips.append({'path': rel, 'reason': 'larger_than_5_MiB'})
                continue
            data = p.read_bytes()
            if any(pattern.search(data) for pattern in SECRET):
                risks.append({'path': rel, 'reason': 'possible_secret'})
                continue
            binary = b'\0' in data
            files[rel] = {'sha256': hashlib.sha256(data).hexdigest(),
                          'bytes': len(data), 'binary': binary}
    return {'files': dict(sorted(files.items())), 'excluded': skips, 'risks': risks,
            'file_count': len(files), 'file_bytes': sum(e['bytes'] for e in files.values())}


def git(root, *args, index=None, check=True):
    env = dict(os.environ, GIT_TERMINAL_PROMPT='0', GCM_INTERACTIVE='Never')
    if index:
        env['GIT_INDEX_FILE'] = str(index)
    p = subprocess.run(['/usr/bin/git', '-C', str(root), *args], env=env,
                       capture_output=True, timeout=180)
    if check and p.returncode:
        reason = 'authentication_or_network_or_git_error'
        low = p.stderr.lower()
        if b'non-fast-forward' in low or b'rejected' in low:
            reason = 'remote_rejected'
        elif b'could not resolve' in low:
            reason = 'dns_unavailable'
        raise RuntimeError('{}: git {} exit {}'.format(reason, args[0], p.returncode))
    return p


def output(root, *args, **kwargs):
    return git(root, *args, **kwargs).stdout.decode().strip()


def save_json(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(mode='w', dir=path.parent, delete=False) as f:
        json.dump(data, f, indent=2, ensure_ascii=False)
        f.write('\n')
        f.flush()
        os.fsync(f.fileno())
        temp = Path(f.name)
    os.replace(temp, path)


def record(root, event):
    runtime = root / RUNTIME
    runtime.mkdir(parents=True, exist_ok=True)
    event = dict(event, actual_time=now().isoformat(), human_review=False, tests_passed=None)
    with (runtime / 'events.jsonl').open('a') as f:
        f.write(json.dumps(event, ensure_ascii=False) + '\n')
        f.flush()
        os.fsync(f.fileno())
    save_json(runtime / 'last_run.json', event)


def acquire_lock(root, owner):
    p = root / RUNTIME / 'operation.lock'
    p.parent.mkdir(parents=True, exist_ok=True)
    try:
        p.mkdir()
    except FileExistsError:
        raise RuntimeError('operation_lock_present; never automatically remove another session lock')
    token = uuid.uuid4().hex
    save_json(p / 'owner.json', {'owner': owner, 'token': token, 'started_at': now().isoformat()})
    return token


def release_lock(root, token):
    p = root / RUNTIME / 'operation.lock'
    if json.loads((p / 'owner.json').read_text())['token'] != token:
        raise RuntimeError('lock_owner_changed; do not remove it')
    (p / 'owner.json').unlink()
    p.rmdir()


@contextmanager
def operation_lock(root, owner):
    token = acquire_lock(root, owner)
    try:
        yield
    finally:
        release_lock(root, token)


def processes_idle():
    """Conservative extra check; the shared session lock is still mandatory."""
    p = subprocess.run(['/bin/ps', '-axo', 'pid=,comm='], capture_output=True, timeout=10)
    if p.returncode:
        raise RuntimeError('process_visibility_unavailable')
    active = {'git', 'codex', 'codex-cli', 'ctest', 'pytest', 'qmake', 'qmake6',
              'cmake', 'make', 'ninja', 'clang', 'clang++', 'gcc', 'g++'}
    for line in p.stdout.decode().splitlines():
        fields = line.strip().split(None, 1)
        if len(fields) == 2 and Path(fields[1]).name.lower() in active:
            raise RuntimeError('development_test_or_git_process_active')


def missed_slots(start, end):
    """The reason for a delay is UNKNOWN; do not invent sleep/power-off proof."""
    slots = []
    date = start.replace(hour=0, minute=0, second=0, microsecond=0)
    while date <= end:
        for hour in (9, 21):
            slot = date.replace(hour=hour)
            if start < slot < end - timedelta(minutes=5):
                slots.append(slot.isoformat())
        date += timedelta(days=1)
    return slots


def approved_snapshot(root, policy):
    data = inventory(root, include_audit=True)
    if data['risks']:
        raise RuntimeError('sensitive_or_linked_content_risk; review audit locally')
    allowed = dict(policy['files'])
    if (root / AUDIT).is_file():
        # backup() separately pins this exact file to its activation record.
        allowed[AUDIT] = {'sha256': digest(root / AUDIT)}
    if set(data['files']) - set(allowed):
        raise RuntimeError('unreviewed_new_files; renew the reviewed allowlist')
    for name in allowed:
        if (root / name).exists() and name not in data['files']:
            raise RuntimeError('approved_file_now_excluded_or_too_large: ' + name)
    for name, entry in data['files'].items():
        if (entry['binary'] or allowed[name].get('binary')) and entry['sha256'] != allowed[name]['sha256']:
            raise RuntimeError('changed_binary_requires_review: ' + name)
    for required in ('LICENSE', 'THIRD_PARTY_NOTICES.md', 'AGENTS.md'):
        if required not in data['files']:
            raise RuntimeError('required_notice_missing: ' + required)
    return data


def verify_staged_tree(root, tree, snapshot):
    """Clean filters/attributes must not substitute bytes after the file audit."""
    entries = git(root, 'ls-tree', '-rz', tree).stdout.split(b'\0')
    staged = {}
    for entry in entries:
        if not entry:
            continue
        metadata, name = entry.split(b'\t', 1)
        mode, kind, sha = metadata.split()
        name = name.decode()
        if kind != b'blob' or mode not in (b'100644', b'100755'):
            raise RuntimeError('non_regular_staged_entry')
        staged[name] = hashlib.sha256(git(root, 'cat-file', 'blob', sha.decode()).stdout).hexdigest()
    if staged != {n: e['sha256'] for n, e in snapshot['files'].items()}:
        raise RuntimeError('staged_content_differs_from_reviewed_snapshot')


def backup(root):
    runtime = root / RUNTIME
    activation_path = runtime / 'activation.json'
    if not activation_path.is_file():
        raise RuntimeError('NOT_ENABLED: no human-approved activation record')
    activation = json.loads(activation_path.read_text())
    if (not activation.get('enabled') or not activation.get('first_push_confirmed_at') or
            not activation.get('coordination_confirmed')):
        raise RuntimeError('NOT_ENABLED: first push/activation not confirmed')
    if activation.get('runner_sha256') != digest(Path(__file__)):
        raise RuntimeError('backup_runner_changed; review required')
    if activation.get('audit_sha256') != digest(root / AUDIT):
        raise RuntimeError('reviewed_allowlist_changed; review required')
    if now().utcoffset() != timedelta(hours=8):
        raise RuntimeError('system_timezone_changed; review 09:00/21:00 schedule')
    with operation_lock(root, 'automatic-backup'):
        state_path = runtime / 'state.json'
        state = json.loads(state_path.read_text()) if state_path.exists() else {}
        started = now()
        last = datetime.fromisoformat(state.get('last_attempt_at', activation['first_push_confirmed_at']))
        overdue = missed_slots(last, started)
        state['last_attempt_at'] = started.isoformat()
        save_json(state_path, state)
        if overdue:
            record(root, {'result': 'MISSED_OR_DELAYED', 'slots': overdue,
                          'reason': 'UNKNOWN; no success claimed for these scheduled times'})
        processes_idle()
        if not (root / '.git').is_dir():
            raise RuntimeError('normal_project_git_directory_required')
        for name in ('index.lock', 'HEAD.lock', 'packed-refs.lock', 'MERGE_HEAD',
                     'CHERRY_PICK_HEAD', 'REVERT_HEAD', 'rebase-merge', 'rebase-apply'):
            if (root / '.git' / name).exists():
                raise RuntimeError('git_operation_or_conflict_present: ' + name)
        if list((root / '.git' / 'refs').rglob('*.lock')):
            raise RuntimeError('git_ref_lock_present')
        if output(root, 'symbolic-ref', 'HEAD') != MAIN:
            raise RuntimeError('development_branch_is_not_main')
        head = output(root, 'rev-parse', 'HEAD')
        if git(root, 'diff', '--cached', '--quiet', check=False).returncode:
            raise RuntimeError('user_staging_area_is_not_empty')
        if output(root, 'ls-files', '--unmerged'):
            raise RuntimeError('unmerged_index')
        origin = output(root, 'remote', 'get-url', 'origin')
        push_urls = output(root, 'remote', 'get-url', '--push', '--all', 'origin').splitlines()
        if origin != activation.get('origin_url') or push_urls != [origin]:
            raise RuntimeError('origin_changed; review required')
        # Receive-pack must use this same transport; no tokens are extracted.
        advertised = output(root, 'ls-remote', 'origin', MAIN, BACKUP)
        refs = {line.split()[1]: line.split()[0] for line in advertised.splitlines()}
        remote_main = refs.get(MAIN)
        if not remote_main or git(root, 'merge-base', '--is-ancestor', remote_main,
                                   head, check=False).returncode:
            raise RuntimeError('remote_main_missing_ahead_or_diverged')
        previous = state.get('last_pushed_sha')
        if refs.get(BACKUP) != previous:
            raise RuntimeError('remote_backup_branch_changed; no automatic resolution')
        local = git(root, 'rev-parse', '--verify', LOCAL_BACKUP, check=False)
        if (local.stdout.decode().strip() if local.returncode == 0 else None) != previous:
            raise RuntimeError('pending_local_backup; inspect interrupted push manually')
        policy = json.loads((root / AUDIT).read_text())
        if output(root, 'config', '--local', 'user.name') != 'amzzoo':
            raise RuntimeError('local_commit_name_not_approved')
        email = output(root, 'config', '--local', 'user.email')
        if hashlib.sha256(email.encode()).hexdigest() != activation.get('verified_email_sha256'):
            raise RuntimeError('local_noreply_email_not_verified')
        snapshot = approved_snapshot(root, policy)
        tracked = set(output(root, 'ls-tree', '-r', '--name-only', head).splitlines())
        if tracked - (set(policy['files']) | {AUDIT}):
            raise RuntimeError('tracked_files_outside_approved_policy')
        with tempfile.TemporaryDirectory(prefix='index-', dir=runtime) as td:
            index = Path(td) / 'index'
            output(root, 'read-tree', head, index=index)
            paths = sorted(set(snapshot['files']) | tracked)
            git(root, 'add', '-A', '--', *paths, index=index)
            tree = output(root, 'write-tree', index=index)
            verify_staged_tree(root, tree, snapshot)
            compare = previous or head
            if tree == output(root, 'rev-parse', compare + '^{tree}'):
                record(root, {'result': 'NO_CHANGES', 'head_sha': head,
                              'last_pushed_sha': previous, 'push_result': 'NOT_NEEDED'})
                return
            # Recheck bytes/HEAD/staging before creating any commit or ref.
            if inventory(root, include_audit=True)['files'] != snapshot['files'] or output(root, 'rev-parse', 'HEAD') != head:
                raise RuntimeError('workspace_changed_during_snapshot')
            if git(root, 'diff', '--cached', '--quiet', check=False).returncode:
                raise RuntimeError('staging_changed_during_snapshot')
            parents = ['-p', previous or head]
            if previous and git(root, 'merge-base', '--is-ancestor', head, previous, check=False).returncode:
                parents += ['-p', head]
            commit = output(root, 'commit-tree', tree, *parents, '-m',
                            'Automatic BlueV8 backup snapshot at ' + started.isoformat(),
                            '-m', 'Snapshot only. No human review or test pass is implied. Codex-assisted backup tooling.')
        output(root, 'update-ref', LOCAL_BACKUP, commit, previous or '0' * 40)
        record(root, {'result': 'PENDING_PUSH', 'commit_sha': commit, 'push_result': 'NOT_YET'})
        # Explicit single backup ref. Never push main/all/tags/mirror or force.
        git(root, '-c', 'remote.origin.mirror=false', '-c', 'push.followTags=false',
            'push', '--porcelain', 'origin', LOCAL_BACKUP + ':' + BACKUP)
        confirmed = output(root, 'ls-remote', 'origin', BACKUP).split()
        if not confirmed or confirmed[0] != commit:
            raise RuntimeError('push_result_unconfirmed; inspect remote before retrying')
        state['last_pushed_sha'] = commit
        state['last_success_at'] = now().isoformat()
        save_json(state_path, state)
        record(root, {'result': 'PUSH_CONFIRMED', 'commit_sha': commit, 'push_result': 'PASS'})


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mode', choices=['audit', 'run', 'guard-acquire', 'guard-release'])
    parser.add_argument('--root', type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument('--owner', default='UNKNOWN')
    parser.add_argument('--token')
    args = parser.parse_args()
    root = args.root.resolve()
    if args.mode == 'audit':
        print(json.dumps(inventory(root), indent=2, ensure_ascii=False))
    elif args.mode == 'guard-acquire':
        print(acquire_lock(root, args.owner))
    elif args.mode == 'guard-release':
        release_lock(root, args.token)
    else:
        try:
            backup(root)
        except (RuntimeError, OSError, ValueError, subprocess.TimeoutExpired) as error:
            record(root, {'result': 'STOPPED', 'push_result': 'FAILED_OR_NOT_ATTEMPTED', 'error': str(error)})
            parser.exit(1, 'Backup stopped; see reports/Development/backup-runtime/last_run.json\n')
