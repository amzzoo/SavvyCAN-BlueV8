"""Safety checks using disposable local Git repositories, never GitHub/D1 tests."""
from datetime import datetime, timedelta, timezone
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

from tools import bluev8_backup as b


class Rules(unittest.TestCase):
    def test_excludes_credentials_sdk_backups_and_runtime(self):
        for name in ('.env', 'SDK/PCANBasic.h', 'x/key.pem',
                     'reports/D1_baseline_x/source/foo.cpp', 'reports/x.zip',
                     b.RUNTIME + '/state.json', 'build/app', 'captures/private.log'):
            self.assertTrue(b.excluded(name), name)
        for name in ('LICENSE', 'examples/candump.log', 'reports/D0_evidence/file.json'):
            self.assertFalse(b.excluded(name), name)

    def test_secret_match_never_exposes_bytes(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            (root / 'readme.md').write_text('credential ' + 'ghp_' + 'A' * 36)
            result = b.inventory(root)
            self.assertEqual(result['files'], {})
            self.assertEqual(result['risks'], [{'path': 'readme.md', 'reason': 'possible_secret'}])

    def test_missing_activation_stops_before_git(self):
        with tempfile.TemporaryDirectory() as td, patch.object(b, 'git') as git:
            with self.assertRaisesRegex(RuntimeError, 'NOT_ENABLED'):
                b.backup(Path(td))
            git.assert_not_called()

    def test_existing_developer_lock_is_never_removed(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            lock = root / b.RUNTIME / 'operation.lock'
            lock.mkdir(parents=True)
            with self.assertRaisesRegex(RuntimeError, 'operation_lock_present'):
                with b.operation_lock(root, 'backup'):
                    self.fail('entered a locked operation')
            self.assertTrue(lock.exists())

    def test_process_inspection_failure_stops(self):
        with patch.object(b.subprocess, 'run', return_value=subprocess.CompletedProcess([], 1, b'', b'')):
            with self.assertRaisesRegex(RuntimeError, 'process_visibility_unavailable'):
                b.processes_idle()

    def test_detects_active_git_process(self):
        with patch.object(b.subprocess, 'run', return_value=subprocess.CompletedProcess([], 0, b'19 /usr/bin/git\n', b'')):
            with self.assertRaisesRegex(RuntimeError, 'process_active'):
                b.processes_idle()

    def test_records_each_missed_slot_without_inventing_cause(self):
        tz = timezone(timedelta(hours=8))
        start = datetime(2026, 11, 5, 8, tzinfo=tz)
        end = datetime(2026, 11, 6, 10, tzinfo=tz)
        self.assertEqual(b.missed_slots(start, end), [
            '2026-11-05T09:00:00+08:00', '2026-11-05T21:00:00+08:00',
            '2026-11-06T09:00:00+08:00'])

    def test_symlink_and_oversize_are_not_read_as_candidates(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            (root / 'link').symlink_to('/does/not/exist')
            with (root / 'large').open('wb') as f:
                f.truncate(b.MAX_BYTES + 1)
            data = b.inventory(root)
            self.assertEqual(data['file_count'], 0)
            self.assertEqual(data['risks'][0]['reason'], 'non_regular_file')
            self.assertEqual(data['excluded'][0]['reason'], 'larger_than_5_MiB')


class GitSnapshots(unittest.TestCase):
    """Local file-transport pushes below are test fixtures, not a GitHub push."""
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='bluev8-backup-test-')
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name) / 'project'
        self.remote = Path(self.temp.name) / 'remote.git'
        self.root.mkdir()
        self.command('init', '-b', 'main')
        self.command('config', '--local', 'user.name', 'amzzoo')
        # Synthetic test identity; not the user's noreply address.
        self.command('config', '--local', 'user.email', 'fixture@example.invalid')
        for name in ('LICENSE', 'THIRD_PARTY_NOTICES.md', 'AGENTS.md', 'source.cpp'):
            (self.root / name).write_text('fixture\n')
        (self.root / '.gitignore').write_text(b.RUNTIME + '/\n')
        policy = b.inventory(self.root)
        b.save_json(self.root / b.AUDIT, policy)
        self.command('add', '-A')
        self.command('commit', '-m', 'Test fixture baseline')
        self.head = self.command('rev-parse', 'HEAD')
        subprocess.run(['/usr/bin/git', 'init', '--bare', str(self.remote)],
                       check=True, capture_output=True)
        self.command('remote', 'add', 'origin', str(self.remote))
        self.command('push', 'origin', 'main:main')
        self.activation = {
            'enabled': True, 'coordination_confirmed': True,
            'first_push_confirmed_at': b.now().isoformat(),
            'runner_sha256': b.digest(Path(b.__file__)),
            'audit_sha256': b.digest(self.root / b.AUDIT),
            'origin_url': str(self.remote),
            'verified_email_sha256': hashlib.sha256(b'fixture@example.invalid').hexdigest(),
        }
        b.save_json(self.root / b.RUNTIME / 'activation.json', self.activation)
        self.idle = patch.object(b, 'processes_idle')
        self.idle.start()
        self.addCleanup(self.idle.stop)

    def command(self, *args):
        p = subprocess.run(['/usr/bin/git', '-C', str(self.root), *args],
                           capture_output=True, check=True)
        return p.stdout.decode().strip()

    def test_no_changes_creates_no_commit_or_remote_backup_ref(self):
        b.backup(self.root)
        self.assertEqual(self.command('rev-parse', 'HEAD'), self.head)
        self.assertEqual(self.command('ls-remote', 'origin', b.BACKUP), '')
        self.assertEqual(json.loads((self.root / b.RUNTIME / 'last_run.json').read_text())['result'], 'NO_CHANGES')

    def test_changed_source_backs_up_without_touching_head_or_real_index(self):
        index_before = (self.root / '.git/index').read_bytes()
        (self.root / 'source.cpp').write_text('changed\n')
        b.backup(self.root)
        sha = self.command('ls-remote', 'origin', b.BACKUP).split()[0]
        self.assertNotEqual(sha, self.head)
        self.assertEqual(self.command('show', sha + ':source.cpp'), 'changed')
        self.assertEqual(self.command('rev-parse', 'HEAD'), self.head)
        self.assertEqual((self.root / '.git/index').read_bytes(), index_before)
        self.assertEqual(self.command('diff', '--cached', '--name-only'), '')
        b.backup(self.root)
        self.assertEqual(self.command('ls-remote', 'origin', b.BACKUP).split()[0], sha)

    def test_staged_user_work_is_preserved(self):
        (self.root / 'source.cpp').write_text('staged\n')
        self.command('add', 'source.cpp')
        index_before = (self.root / '.git/index').read_bytes()
        with self.assertRaisesRegex(RuntimeError, 'staging_area_is_not_empty'):
            b.backup(self.root)
        self.assertEqual((self.root / '.git/index').read_bytes(), index_before)

    def test_remote_backup_branch_changed_stops(self):
        self.command('push', 'origin', 'main:' + b.BACKUP)
        with self.assertRaisesRegex(RuntimeError, 'remote_backup_branch_changed'):
            b.backup(self.root)

    def test_unreviewed_file_stops(self):
        (self.root / 'unknown.md').write_text('needs review')
        with self.assertRaisesRegex(RuntimeError, 'unreviewed_new_files'):
            b.backup(self.root)

    def test_new_sensitive_candidate_stops(self):
        (self.root / 'source.cpp').write_text('ghp_' + 'B' * 36)
        with self.assertRaisesRegex(RuntimeError, 'content_risk'):
            b.backup(self.root)

    def test_approved_file_that_grows_too_large_stops(self):
        with (self.root / 'source.cpp').open('wb') as f:
            f.truncate(b.MAX_BYTES + 1)
        with self.assertRaisesRegex(RuntimeError, 'too_large'):
            b.backup(self.root)

    def test_auth_failure_stops_without_new_commit(self):
        original = b.git
        def no_auth(root, *args, **kwargs):
            if args[0] == 'ls-remote':
                raise RuntimeError('authentication_failed_fixture')
            return original(root, *args, **kwargs)
        with patch.object(b, 'git', side_effect=no_auth):
            with self.assertRaisesRegex(RuntimeError, 'authentication_failed_fixture'):
                b.backup(self.root)
        self.assertEqual(self.command('rev-parse', 'HEAD'), self.head)
        self.assertEqual(self.command('ls-remote', 'origin', b.BACKUP), '')

    def test_remote_main_ahead_stops(self):
        other_tree = self.command('rev-parse', 'HEAD^{tree}')
        ahead = self.command('commit-tree', other_tree, '-p', self.head, '-m', 'Remote-only fixture commit')
        self.command('push', 'origin', ahead + ':' + b.MAIN)
        with self.assertRaisesRegex(RuntimeError, 'remote_main_missing_ahead_or_diverged'):
            b.backup(self.root)

    def test_interrupted_push_requires_manual_review(self):
        original = b.git
        (self.root / 'source.cpp').write_text('pending\n')
        def reject_push(root, *args, **kwargs):
            if 'push' in args:
                raise RuntimeError('push_failed_fixture')
            return original(root, *args, **kwargs)
        with patch.object(b, 'git', side_effect=reject_push):
            with self.assertRaisesRegex(RuntimeError, 'push_failed_fixture'):
                b.backup(self.root)
        with self.assertRaisesRegex(RuntimeError, 'pending_local_backup'):
            b.backup(self.root)
        self.assertEqual(self.command('rev-parse', 'HEAD'), self.head)

    def test_local_email_change_stops(self):
        self.command('config', '--local', 'user.email', 'other@example.invalid')
        with self.assertRaisesRegex(RuntimeError, 'local_noreply_email_not_verified'):
            b.backup(self.root)

    def test_different_push_destination_stops(self):
        self.command('remote', 'set-url', '--push', 'origin', str(self.remote) + '-different')
        with self.assertRaisesRegex(RuntimeError, 'origin_changed'):
            b.backup(self.root)

    def test_git_clean_filter_cannot_replace_reviewed_bytes(self):
        (self.root / '.git/info/attributes').write_text('source.cpp filter=upper\n')
        self.command('config', '--local', 'filter.upper.clean', 'tr a-z A-Z')
        (self.root / 'source.cpp').write_text('reviewed lowercase\n')
        with self.assertRaisesRegex(RuntimeError, 'staged_content_differs'):
            b.backup(self.root)
        self.assertEqual(self.command('rev-parse', 'HEAD'), self.head)


if __name__ == '__main__':
    unittest.main(verbosity=2)
