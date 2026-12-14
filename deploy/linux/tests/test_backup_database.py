import copy
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch


ROOT = Path(__file__).resolve().parents[3]
SPECIFICATION = importlib.util.spec_from_file_location('backup_database', ROOT/'deploy/linux/backup_database.py')
backup = importlib.util.module_from_spec(SPECIFICATION)
SPECIFICATION.loader.exec_module(backup)
ARTIFACTS = ROOT/'build/deployment-checks'
ARTIFACTS.mkdir(parents=True, exist_ok=True)


class BackupChecks(unittest.TestCase):

    def test_restorable_archive_excludes_login_credentials(self):
        self.assertNotIn('account_login_sessions', backup.TABLES)
        queries = []
        def metadata(statement):
            queries.append(statement)
            if 'TABLE_NAME,ENGINE,TABLE_TYPE' in statement:
                return '\n'.join(name+'\tInnoDB\tBASE TABLE' for name in backup.TABLES)
            if 'TRIGGERS' in statement or 'SELECT COUNT(*)' in statement:
                return '0'
            return 'fixture'
        with patch.object(backup, 'query', side_effect=metadata):
            backup.schema_signature('smartmeet')
        for statement in queries:
            if 'JSON_ARRAY(TABLE_NAME' in statement or 'TABLE_NAME,ENGINE' in statement:
                self.assertIn("TABLE_NAME<>'account_login_sessions'", statement)
    def directory(self):
        temporary = tempfile.TemporaryDirectory(prefix='backup-check-', dir=ARTIFACTS)
        self.addCleanup(temporary.cleanup)
        result = Path(temporary.name).resolve()
        self.assertEqual(result.parent, ARTIFACTS.resolve())
        return result

    def fixture(self, directory):
        source = directory/'data.sql'
        source.write_bytes(b"CREATE TABLE `users` (`id` int);\nINSERT INTO `users` VALUES (1,'escaped\\ntext');\n")
        digest, tables = backup.fingerprints(source)
        manifest = dict(format=1, source='smartmeet', dump='data.sql', sha256=digest,
                        schema_sha256='a'*64, tables=tables)
        (directory/'manifest.json').write_text(json.dumps(manifest))
        return manifest

    def test_export_is_consistent_explicit_and_not_database_switching(self):
        command = backup.dump_command('smartmeet')
        for option in ('--single-transaction', '--skip-lock-tables', '--skip-extended-insert', '--order-by-primary', '--set-gtid-purged=OFF'):
            self.assertIn(option, command)
        self.assertNotIn('--databases', command)
        self.assertNotIn('--all-databases', command)
        self.assertNotIn('--password', ' '.join(command))
        self.assertEqual(command[-len(backup.TABLES):], list(backup.TABLES))

    def test_row_fingerprints_cover_empty_tables_and_escaped_newlines(self):
        directory = self.directory()
        initial = self.fixture(directory)
        self.assertEqual(initial['tables']['users']['rows'], 1)
        self.assertEqual(initial['tables']['user_profiles']['rows'], 0)
        with (directory/'data.sql').open('ab') as output:
            output.write(b"INSERT INTO `user_profiles` VALUES ('alice','preset:2');\n")
        digest, rows = backup.fingerprints(directory/'data.sql')
        self.assertNotEqual(digest, initial['sha256'])
        self.assertEqual(rows['user_profiles']['rows'], 1)

    def test_unexpected_tables_and_incomplete_rows_are_rejected(self):
        directory = self.directory()
        source = directory/'data.sql'
        for content in (b'INSERT INTO `mysql_user` VALUES (1);\n', b'INSERT INTO `users` VALUES (1)', b'INSERT INTO users VALUES (1);\n'):
            source.write_bytes(content)
            with self.assertRaises(backup.BackupError):
                backup.fingerprints(source)

    def test_manifest_cannot_override_source_or_dump_path(self):
        value = self.fixture(self.directory())
        for key, changed in (('source', 'mysql'), ('dump', '../another.sql'), ('tables', {}), ('schema_sha256', None)):
            invalid = copy.deepcopy(value)
            invalid[key] = changed
            with self.assertRaises(backup.BackupError):
                backup.validate_manifest(invalid)
        value['tables']['users']['rows'] = True
        with self.assertRaises(backup.BackupError):
            backup.validate_manifest(value)

    def test_scratch_identifiers_never_accept_production_or_sql(self):
        for token in ('smartmeet', 'mysql', '../other', 'a'*15, "a'*16; DROP DATABASE smartmeet"):
            with self.assertRaises(backup.BackupError):
                backup.scratch_names(token)
        database, user = backup.scratch_names('f'*16)
        self.assertTrue(database.startswith('smartmeet_restorecheck_'))
        self.assertTrue(user.startswith('sm_restore_'))

    def test_failed_command_never_exposes_stderr_or_credentials(self):
        result = subprocess.CompletedProcess(['mysql'], 1, stderr=b'private-body-and-password')
        with patch.object(backup.subprocess, 'run', return_value=result):
            with self.assertRaises(backup.BackupError) as failure:
                backup.invoke(['mysql'], 'import', stdout=subprocess.PIPE)
        self.assertNotIn('private-body', str(failure.exception))

    def test_corruption_is_detected_before_creating_a_database(self):
        directory = self.directory()
        self.fixture(directory)
        with (directory/'data.sql').open('ab') as output:
            output.write(b'-- corrupted\n')
        with patch.object(backup, 'private_directory', return_value=directory), patch.object(backup, 'private_file'), patch.object(backup, 'isolated_restore') as restore:
            with self.assertRaises(backup.BackupError):
                backup.verify_backup(directory)
            restore.assert_not_called()

    def test_import_failure_cleans_only_newly_created_objects(self):
        directory = self.directory()
        manifest = self.fixture(directory)
        statements = []
        with patch.object(backup, 'query', side_effect=lambda statement: statements.append(statement) or ''), patch.object(backup, 'invoke', side_effect=backup.BackupError('synthetic import failure')):
            with self.assertRaises(backup.BackupError):
                backup.isolated_restore(directory, manifest)
        removed = [statement for statement in statements if statement.startswith('DROP')]
        self.assertEqual(len(removed), 2)
        self.assertTrue(removed[0].startswith("DROP USER 'sm_restore_"))
        self.assertTrue(removed[1].startswith('DROP DATABASE `smartmeet_restorecheck_'))
        self.assertFalse(any('DROP DATABASE `smartmeet`' in statement for statement in statements))
        self.assertFalse(list(directory.glob('verification-*')))

    def test_existing_database_collision_is_not_deleted(self):
        directory = self.directory()
        manifest = self.fixture(directory)
        with patch.object(backup, 'query', side_effect=backup.BackupError('synthetic collision')) as query:
            with self.assertRaises(backup.BackupError):
                backup.isolated_restore(directory, manifest)
        self.assertEqual(query.call_count, 1)
        self.assertTrue(query.call_args.args[0].startswith('CREATE DATABASE'))

    def test_existing_user_collision_keeps_that_user(self):
        directory = self.directory()
        manifest = self.fixture(directory)
        statements = []
        def execute(statement):
            statements.append(statement)
            if statement.startswith('CREATE USER'):
                raise backup.BackupError('synthetic user collision')
            return ''
        with patch.object(backup, 'query', side_effect=execute):
            with self.assertRaises(backup.BackupError):
                backup.isolated_restore(directory, manifest)
        self.assertFalse(any(statement.startswith('DROP USER') for statement in statements))
        self.assertEqual(sum(statement.startswith('DROP DATABASE') for statement in statements), 1)

    def test_incomplete_export_does_not_publish_manifest(self):
        directory = self.directory()
        def failing_export(database, output):
            output.write_bytes(b'partial sensitive contents')
            raise backup.BackupError('synthetic export failure')
        with patch.object(backup, 'private_directory', return_value=directory), patch.object(backup, 'schema_signature', return_value='a'*64), patch.object(backup, 'dump_database', side_effect=failing_export):
            with self.assertRaises(backup.BackupError):
                backup.create_backup(directory)
        self.assertFalse(list(directory.glob('*/manifest.json')))
        self.assertFalse(list(directory.glob('*/data.sql')))

    @unittest.skipUnless(os.name == 'posix' and hasattr(os, 'geteuid') and os.geteuid() == 0, 'Linux root file-ownership check')
    def test_public_directories_and_symbolic_paths_are_rejected(self):
        directory = self.directory()
        directory.chmod(0o755)
        with self.assertRaises(backup.BackupError):
            backup.private_directory(directory)
        directory.chmod(0o700)
        self.assertEqual(backup.private_directory(directory), directory)
        link = directory/'linked'
        link.symlink_to(directory, target_is_directory=True)
        with self.assertRaises(backup.BackupError):
            backup.private_directory(link)

    @unittest.skipUnless(os.name == 'posix' and hasattr(os, 'geteuid') and os.geteuid() == 0, 'Linux root file-ownership check')
    def test_public_linked_files_cannot_be_imported(self):
        directory = self.directory()
        source = directory/'data.sql'
        backup.write_private(source, b'private fixture')
        backup.private_file(source)
        source.chmod(0o644)
        with self.assertRaises(backup.BackupError):
            backup.private_file(source)
        source.chmod(0o600)
        link = directory/'symbolic.sql'
        link.symlink_to(source)
        with self.assertRaises(backup.BackupError):
            backup.private_file(link)
        os.link(source, directory/'hardlinked.sql')
        with self.assertRaises(backup.BackupError):
            backup.private_file(source)

    def test_successful_drill_uses_limited_importer_and_writes_receipt(self):
        directory = self.directory()
        self.fixture(directory)
        commands = []
        def metadata(statement):
            if statement.startswith('SELECT COUNT(*)'):
                return '1' if statement.endswith('.`users`;') else '0'
            return ''
        def replay(database, destination, credentials):
            self.assertTrue(database.startswith('smartmeet_restorecheck_'))
            self.assertTrue(credentials.is_file())
            destination.write_bytes((directory/'data.sql').read_bytes())
        def importer(command, stage, **options):
            commands.append(command)
            return subprocess.CompletedProcess(command, 0)
        with patch.object(backup, 'private_directory', return_value=directory), patch.object(backup, 'private_file'), patch.object(backup, 'schema_signature', return_value='a'*64), patch.object(backup, 'query', side_effect=metadata), patch.object(backup, 'dump_database', side_effect=replay), patch.object(backup, 'invoke', side_effect=importer):
            result = backup.verify_backup(directory)
        self.assertTrue(result['ok'])
        self.assertFalse(result['production_imported'])
        self.assertIn('--binary-mode=1', commands[0])
        self.assertNotIn('--user=root', commands[0])
        self.assertTrue(any(argument.startswith('--defaults-file=') for argument in commands[0]))
        self.assertFalse(list(directory.glob('verification-*')))
        self.assertEqual(len(list(directory.glob('verified-*.json'))), 1)


if __name__ == '__main__':
    unittest.main()
