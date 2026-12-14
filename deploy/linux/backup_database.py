import argparse
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import re
import secrets
import stat
import subprocess
import tempfile


DATABASE = 'smartmeet'
TABLES = tuple(sorted(('users', 'meeting_events', 'meeting_sessions', 'meeting_chat_messages',
    'meeting_transcripts', 'meeting_private_assistant_turns', 'meeting_summaries',
    'meeting_minutes', 'meeting_archives', 'meeting_participants', 'user_profiles')))
BACKUP_ROOT = Path('/opt/smartmeet/backups/database')
SOCKET = '/run/mysqld/mysqld.sock'
INSERT = re.compile(rb'^INSERT INTO `([a-z_]+)` VALUES ')


class BackupError(RuntimeError):
    pass


def mysql_command(program='mysql', credentials=None):
    options = ['--defaults-file='+str(credentials)] if credentials else ['--no-defaults']
    command = [program, *options, '--protocol=socket', '--socket='+SOCKET, '--default-character-set=utf8mb4']
    if not credentials:
        command.append('--user=root')
    return command


def invoke(command, stage, **options):
    environment = dict(os.environ)
    for name in ('MYSQL_PWD', 'MYSQL_HOST', 'MYSQL_TCP_PORT', 'MYSQL_UNIX_PORT'):
        environment.pop(name, None)
    try:
        result = subprocess.run(command, stderr=subprocess.PIPE, timeout=1800,
                                env=environment, **options)
    except (OSError, subprocess.TimeoutExpired):
        raise BackupError(stage+' failed; inspect the local MySQL service') from None
    if result.returncode:
        raise BackupError(stage+' failed; SQL, credentials and server stderr are not logged')
    return result


def query(statement):
    return invoke([*mysql_command(), '--batch', '--raw', '--skip-column-names'],
                  'metadata query', input=statement.encode(), stdout=subprocess.PIPE).stdout.decode().strip()


def schema_signature(database):
    if database != DATABASE and not re.fullmatch(r'smartmeet_restorecheck_[0-9a-f]{16}', database):
        raise BackupError('Database is outside the allowed verification scope')
    tables = query("SELECT TABLE_NAME,ENGINE,TABLE_TYPE FROM information_schema.TABLES WHERE TABLE_SCHEMA='"+database+"' AND TABLE_NAME<>'account_login_sessions' ORDER BY TABLE_NAME;")
    expected = '\n'.join(name+'\tInnoDB\tBASE TABLE' for name in TABLES)
    if tables != expected:
        raise BackupError('Expected all 11 application tables, using InnoDB and no views')
    extra = query("SELECT (SELECT COUNT(*) FROM information_schema.TRIGGERS WHERE TRIGGER_SCHEMA='"+database+"')+(SELECT COUNT(*) FROM information_schema.ROUTINES WHERE ROUTINE_SCHEMA='"+database+"')+(SELECT COUNT(*) FROM information_schema.EVENTS WHERE EVENT_SCHEMA='"+database+"');")
    if extra != '0':
        raise BackupError('Triggers, routines or events require a separately reviewed backup plan')
    statements = (
        "SELECT JSON_ARRAY(TABLE_NAME,TABLE_COLLATION) FROM information_schema.TABLES WHERE TABLE_SCHEMA='{database}' AND TABLE_NAME<>'account_login_sessions' ORDER BY TABLE_NAME;",
        "SELECT JSON_ARRAY(TABLE_NAME,COLUMN_NAME,ORDINAL_POSITION,COLUMN_TYPE,IS_NULLABLE,COLUMN_DEFAULT,EXTRA,COLLATION_NAME) FROM information_schema.COLUMNS WHERE TABLE_SCHEMA='{database}' AND TABLE_NAME<>'account_login_sessions' ORDER BY TABLE_NAME,ORDINAL_POSITION;",
        "SELECT JSON_ARRAY(TABLE_NAME,INDEX_NAME,NON_UNIQUE,SEQ_IN_INDEX,COLUMN_NAME,SUB_PART,INDEX_TYPE) FROM information_schema.STATISTICS WHERE TABLE_SCHEMA='{database}' AND TABLE_NAME<>'account_login_sessions' ORDER BY TABLE_NAME,INDEX_NAME,SEQ_IN_INDEX;",
        "SELECT JSON_ARRAY(TABLE_NAME,CONSTRAINT_NAME,COLUMN_NAME,ORDINAL_POSITION,REFERENCED_TABLE_NAME,REFERENCED_COLUMN_NAME) FROM information_schema.KEY_COLUMN_USAGE WHERE TABLE_SCHEMA='{database}' AND TABLE_NAME<>'account_login_sessions' ORDER BY TABLE_NAME,CONSTRAINT_NAME,ORDINAL_POSITION;",
        "SELECT JSON_ARRAY(TABLE_NAME,CONSTRAINT_NAME,UPDATE_RULE,DELETE_RULE) FROM information_schema.REFERENTIAL_CONSTRAINTS WHERE CONSTRAINT_SCHEMA='{database}' AND TABLE_NAME<>'account_login_sessions' ORDER BY TABLE_NAME,CONSTRAINT_NAME;",
    )
    cross_database = query("SELECT COUNT(*) FROM information_schema.KEY_COLUMN_USAGE WHERE TABLE_SCHEMA='"+database+"' AND REFERENCED_TABLE_SCHEMA<>'"+database+"';")
    if cross_database != '0':
        raise BackupError('Cross-database foreign keys are not supported')
    content = '\n'.join(query(statement.format(database=database)) for statement in statements)
    return hashlib.sha256(content.encode()).hexdigest()


def private_directory(directory, create=False):
    directory = Path(directory)
    if not directory.is_absolute() or any(path.is_symlink() for path in (directory, *directory.parents)):
        raise BackupError('Use an absolute directory without symbolic links')
    if create:
        directory.mkdir(mode=0o700, parents=True, exist_ok=True)
    metadata = directory.stat()
    if not stat.S_ISDIR(metadata.st_mode) or metadata.st_uid != 0 or stat.S_IMODE(metadata.st_mode) & 0o077:
        raise BackupError('Backup directory must be root-owned and private (0700)')
    return directory


def private_file(path):
    metadata = path.lstat()
    if not stat.S_ISREG(metadata.st_mode) or metadata.st_uid != 0 or metadata.st_nlink != 1 or stat.S_IMODE(metadata.st_mode) & 0o077:
        raise BackupError('Backup files must be root-owned, private and not linked')


def write_private(path, content):
    descriptor = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(descriptor, 'wb') as output:
        output.write(content)
        output.flush()
        os.fsync(output.fileno())


def dump_command(database, credentials=None):
    return [*mysql_command('mysqldump', credentials), '--single-transaction', '--quick',
        '--no-tablespaces', '--set-gtid-purged=OFF', '--hex-blob', '--order-by-primary',
        '--skip-extended-insert', '--skip-comments', '--skip-add-drop-table',
        '--skip-add-locks', '--skip-disable-keys', '--skip-triggers', '--skip-routines',
        '--skip-events', '--skip-lock-tables', database, *TABLES]


def dump_database(database, output, credentials=None):
    descriptor = os.open(output, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(descriptor, 'wb') as stream:
        invoke(dump_command(database, credentials), 'transactional export', stdout=stream)
        stream.flush()
        os.fsync(stream.fileno())
    if not output.stat().st_size:
        raise BackupError('Empty export was not published')


def fingerprints(path):
    hashes = {name: hashlib.sha256() for name in TABLES}
    counts = dict.fromkeys(TABLES, 0)
    file_hash = hashlib.sha256()
    with path.open('rb') as stream:
        for line in stream:
            file_hash.update(line)
            match = INSERT.match(line)
            if line.startswith(b'INSERT INTO ') and not match:
                raise BackupError('Unsupported insert format')
            if not match:
                continue
            table = match[1].decode('ascii')
            if table not in hashes or not line.endswith(b';\n'):
                raise BackupError('Unexpected table or incomplete insert')
            counts[table] += 1
            hashes[table].update(line)
    return file_hash.hexdigest(), {name: dict(rows=counts[name], sha256=hashes[name].hexdigest()) for name in TABLES}


def validate_manifest(value):
    digest = re.compile(r'^[0-9a-f]{64}$')
    if not isinstance(value, dict):
        raise BackupError('Malformed backup manifest')
    if value.get('format') != 1 or value.get('source') != DATABASE or value.get('dump') != 'data.sql':
        raise BackupError('Unsupported backup manifest')
    if not isinstance(value.get('sha256'), str) or not digest.fullmatch(value['sha256']) or not isinstance(value.get('schema_sha256'), str) or not digest.fullmatch(value['schema_sha256']):
        raise BackupError('Invalid backup checksums')
    tables = value.get('tables', {})
    if not isinstance(tables, dict) or set(tables) != set(TABLES):
        raise BackupError('Backup table list is incomplete')
    for entry in tables.values():
        if not isinstance(entry, dict) or type(entry.get('rows')) is not int or entry['rows'] < 0 or not isinstance(entry.get('sha256'), str) or not digest.fullmatch(entry['sha256']):
            raise BackupError('Invalid table fingerprint')
    return value


def create_backup(output_root=BACKUP_ROOT):
    root = private_directory(output_root, create=True)
    directory = root / (datetime.now(timezone.utc).strftime('%Y%m%dT%H%M%SZ')+'-'+secrets.token_hex(8))
    directory.mkdir(mode=0o700)
    signature = schema_signature(DATABASE)
    staged = directory/'data.sql.partial'
    dump_database(DATABASE, staged)
    if schema_signature(DATABASE) != signature:
        raise BackupError('Schema changed during export; partial backup was not published')
    digest, tables = fingerprints(staged)
    staged.rename(directory/'data.sql')
    manifest = dict(format=1, source=DATABASE, dump='data.sql', sha256=digest, tables=tables,
                    schema_sha256=signature, created_utc=datetime.now(timezone.utc).isoformat())
    write_private(directory/'manifest.json', json.dumps(manifest, sort_keys=True, indent=2).encode())
    return directory


def scratch_names(token):
    if not re.fullmatch(r'[0-9a-f]{16}', token):
        raise BackupError('Invalid isolated restore identity')
    return 'smartmeet_restorecheck_'+token, 'sm_restore_'+token


def isolated_restore(directory, manifest):
    database, user = scratch_names(secrets.token_hex(8))
    password = secrets.token_hex(24)
    database_created = user_created = False
    try:
        query('CREATE DATABASE `'+database+'` CHARACTER SET utf8mb4 COLLATE utf8mb4_unicode_ci;')
        database_created = True
        query("CREATE USER '"+user+"'@'localhost' IDENTIFIED BY '"+password+"';")
        user_created = True
        query("GRANT ALL PRIVILEGES ON `"+database+"`.* TO '"+user+"'@'localhost';")
        with tempfile.TemporaryDirectory(prefix='verification-', dir=directory) as temporary:
            work = Path(temporary)
            credentials = work/'mysql.cnf'
            write_private(credentials, ('[client]\nuser='+user+'\npassword='+password+'\n').encode())
            with (directory/'data.sql').open('rb') as source:
                invoke([*mysql_command(credentials=credentials), '--binary-mode=1', '--database='+database],
                       'isolated import', stdin=source, stdout=subprocess.DEVNULL)
            if schema_signature(database) != manifest['schema_sha256']:
                raise BackupError('Restored schema does not match the backup')
            restored = work/'restored.sql'
            dump_database(database, restored, credentials)
            _, actual = fingerprints(restored)
            if actual != manifest['tables']:
                raise BackupError('Restored row counts or content fingerprints differ')
            for table in TABLES:
                count = query('SELECT COUNT(*) FROM `'+database+'`.`'+table+'`;')
                if count != str(manifest['tables'][table]['rows']):
                    raise BackupError('Restored table count differs')
    finally:
        cleanup_failures = []
        if user_created:
            try:
                query("DROP USER '"+user+"'@'localhost';")
            except BackupError:
                cleanup_failures.append(user)
        if database_created:
            try:
                query('DROP DATABASE `'+database+'`;')
            except BackupError:
                cleanup_failures.append(database)
        if cleanup_failures:
            raise BackupError('Manual cleanup required for generated test objects: '+', '.join(cleanup_failures))


def verify_backup(directory):
    directory = private_directory(directory)
    manifest_path, data_path = directory/'manifest.json', directory/'data.sql'
    private_file(manifest_path)
    private_file(data_path)
    if manifest_path.stat().st_size > 1024*1024:
        raise BackupError('Manifest is too large')
    try:
        manifest = validate_manifest(json.loads(manifest_path.read_text()))
    except (ValueError, TypeError, AttributeError):
        raise BackupError('Malformed backup manifest') from None
    digest, tables = fingerprints(data_path)
    if digest != manifest['sha256'] or tables != manifest['tables']:
        raise BackupError('Backup checksum mismatch; no database was created')
    isolated_restore(directory, manifest)
    if fingerprints(data_path)[0] != digest:
        raise BackupError('Backup changed during verification')
    report = dict(ok=True, tables_verified=len(TABLES), isolated_database_removed=True,
                  production_imported=False, backup_sha256=digest)
    report_path = directory/('verified-'+secrets.token_hex(8)+'.json')
    write_private(report_path, json.dumps(report, sort_keys=True).encode())
    return report


def main():
    parser = argparse.ArgumentParser(description='Private MySQL backups and non-destructive restore drills')
    commands = parser.add_subparsers(dest='operation', required=True)
    backup = commands.add_parser('backup')
    backup.add_argument('--output-root', type=Path, default=BACKUP_ROOT)
    backup.add_argument('--verify', action='store_true')
    verify = commands.add_parser('verify')
    verify.add_argument('--backup', type=Path, required=True)
    arguments = parser.parse_args()
    if os.name != 'posix' or os.geteuid() != 0:
        parser.exit(1, 'Run on the Linux server with sudo; local socket authentication is required.\n')
    os.umask(0o077)
    try:
        if arguments.operation == 'backup':
            directory = create_backup(arguments.output_root)
            result = dict(ok=True, backup=str(directory), verified=False)
            if arguments.verify:
                result.update(verify_backup(directory), verified=True)
        else:
            result = verify_backup(arguments.backup)
        print(json.dumps(result, sort_keys=True))
    except BackupError as error:
        parser.exit(1, str(error)+'\n')
    except OSError:
        parser.exit(1, 'Backup/verification failed. Source data was not imported or replaced; check schema, disk, permissions and MySQL.\n')


if __name__ == '__main__':
    main()
