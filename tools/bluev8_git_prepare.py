#!/usr/bin/env python3
"""Restore genuine upstream Git metadata without checking out any files.

No push, commit, credential extraction, global config change or installation.
Run only in a terminal permitted to write this workspace's .git and use GitHub.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
try:
    from tools.bluev8_backup import operation_lock
except ModuleNotFoundError:
    from bluev8_backup import operation_lock

BASE = 'b085b6f6379f69052a66c6e2d2db6f6cd46af249'
TREE = '0dbf466f2a11e1c701da683a9fbf13aaa78e641d'
UPSTREAM = 'https://github.com/collin80/SavvyCAN.git'
ORIGIN = 'https://github.com/amzzoo/SavvyCAN-BlueV8.git'


def git(root, *args):
    env = dict(os.environ, GIT_TERMINAL_PROMPT='0', GCM_INTERACTIVE='Never')
    p = subprocess.run(['/usr/bin/git', '-C', str(root), *args],
                       env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                       timeout=600)
    if p.returncode:
        # Do not echo arbitrary helper/remote output that could contain a secret.
        raise RuntimeError('git {} failed (exit {}); inspect authentication/network locally'
                           .format(args[0], p.returncode))
    return p.stdout.decode().strip()


def verify_baselines(root):
    """Existing immutable backups, not newly invented upstream commit objects."""
    for manifest_name, prefix, field in [
        ('reports/BlueV8_D1_Integrity.json', '', 'final_manifest'),
        ('reports/D1_baseline_b085b6f6379f/manifest.json',
         'reports/D1_baseline_b085b6f6379f/source', 'files'),
    ]:
        data = json.loads((root / manifest_name).read_text())
        for name, entry in data[field].items():
            # This task explicitly extends .gitignore; all D1 implementation
            # inputs and original backup bytes must still match.
            if not prefix and name == '.gitignore':
                continue
            p = root / prefix / name
            if p.is_symlink() or not p.is_file():
                raise RuntimeError('Missing/linked baseline file: ' + name)
            if hashlib.sha256(p.read_bytes()).hexdigest() != entry['sha256']:
                raise RuntimeError('Baseline delta needs review: ' + name)


def prepare(root, email=None):
    verify_baselines(root)
    if email and (not email.endswith('@users.noreply.github.com') or
                  any(c.isspace() for c in email)):
        raise RuntimeError('Use the exact noreply address verified in GitHub Emails settings')
    if not (root / '.git').exists():
        git(root, 'init', '-b', 'main')
        git(root, 'config', '--local', 'bluev8.preparationState', 'initializing')
    elif git(root, 'config', '--local', '--get', 'bluev8.preparationState') != 'initializing':
        raise RuntimeError('Existing repository: inspect it manually; no reinitialization')
    for name, url in [('upstream', UPSTREAM), ('origin', ORIGIN)]:
        names = git(root, 'remote').splitlines()
        if name in names:
            if git(root, 'remote', 'get-url', name) != url:
                raise RuntimeError('Remote URL differs; manual review required: ' + name)
        else:
            git(root, 'remote', 'add', name, url)
    if git(root, 'for-each-ref', '--format=%(refname)', 'refs/heads') or git(root, 'ls-files', '--stage'):
        raise RuntimeError('Local branches or staged work already exist; inspect without changing them')
    git(root, 'config', '--local', 'user.name', 'amzzoo')
    git(root, 'config', '--local', 'user.useConfigOnly', 'true')
    if email:
        # Caller must supply the actual observed address; never synthesize one.
        git(root, 'config', '--local', 'user.email', email)
    git(root, 'config', '--local', 'push.default', 'nothing')
    git(root, 'config', '--local', 'fetch.prune', 'false')
    # Full history and tags, no --depth, filter, checkout, reset or synthetic root.
    git(root, 'ls-remote', '--symref', 'upstream', 'HEAD')
    git(root, 'fetch', '--tags', 'upstream',
        'refs/heads/*:refs/remotes/upstream/*')
    if git(root, 'rev-parse', '--is-shallow-repository') != 'false':
        raise RuntimeError('Shallow history is not acceptable')
    if git(root, 'rev-parse', BASE + '^{tree}') != TREE:
        raise RuntimeError('Upstream baseline tree differs')
    git(root, 'fsck', '--full')
    refs = git(root, 'for-each-ref', '--format=%(refname)', 'refs/heads')
    if refs:
        raise RuntimeError('A local branch already exists; inspect without moving it')
    git(root, 'update-ref', 'refs/heads/main', BASE, '0' * 40)
    git(root, 'symbolic-ref', 'HEAD', 'refs/heads/main')
    # No -u: initialize only the index; leave every working file untouched.
    git(root, 'read-tree', BASE)
    verify_baselines(root)
    git(root, 'config', '--local', 'bluev8.preparationState', 'baseline-restored')
    git(root, 'ls-remote', '--symref', 'origin', 'HEAD')
    # Receive-pack handshake only; no objects/refs are sent. This is not proof
    # that all server-side branch protections will allow an eventual real push.
    git(root, 'push', '--dry-run', '--porcelain', 'origin',
        'refs/heads/main:refs/heads/main')
    print('Baseline restored; receive-pack dry-run succeeded. No commit or push performed.')
    if not email:
        print('Local user.email is still unset: verified noreply address required before commits.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument('--verified-email', help='Exact address observed in GitHub Settings > Emails')
    args = parser.parse_args()
    try:
        with operation_lock(args.root.resolve(), 'Git metadata preparation'):
            prepare(args.root.resolve(), args.verified_email)
    except (RuntimeError, OSError, subprocess.TimeoutExpired) as error:
        parser.exit(1, str(error) + '\nNo push, checkout or reset was attempted.\n')
