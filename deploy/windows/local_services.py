import argparse
from dataclasses import dataclass
from datetime import datetime
import json
import os
from pathlib import Path
import signal
import socket
import subprocess
import threading
import time
import urllib.error
import urllib.request


@dataclass(frozen=True)
class Service:
    name: str
    directory: Path
    port: int
    identity: str
    config_variable: str
    config_name: str
    extra_arguments: tuple = ()

    @property
    def python(self):
        return self.directory / '.venv' / 'Scripts' / 'python.exe'


@dataclass
class OwnedService:
    service: Service
    process: subprocess.Popen
    log_directory: Path


def services(root, ai_port, meeting_port):
    if ai_port == meeting_port or any(not 1024 <= port <= 65535 for port in (ai_port, meeting_port)):
        raise ValueError('Services require different ports between 1024 and 65535')
    return (
        Service('ai', root / 'pythonAiService', ai_port, 'smartmeet-ai', 'SMARTMEET_AI_CONFIG', 'ai_service.ini'),
        Service('meeting', root / 'pythonMeetingService', meeting_port, 'smartmeet-meeting', 'SMARTMEET_MEETING_CONFIG',
                'meeting_service.ini', ('--timeout-graceful-shutdown', '120')),
    )


def port_open(port):
    try:
        with socket.create_connection(('127.0.0.1', port), timeout=0.5):
            return True
    except OSError:
        return False


def healthy(service):
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    try:
        with opener.open(f'http://127.0.0.1:{service.port}/healthz', timeout=2) as response:
            document = json.loads(response.read(65536))
            return response.status == 200 and isinstance(document, dict) and document.get('service') == service.identity
    except (OSError, ValueError, urllib.error.URLError):
        return False


def environment(service):
    if not service.python.is_file():
        raise RuntimeError(f'{service.name}: missing .venv; follow its README installation steps')
    values = os.environ.copy()
    path = Path(values.get(service.config_variable) or service.directory / service.config_name).expanduser().resolve()
    if not path.is_file():
        raise RuntimeError(f'{service.name}: configuration is missing; existing configurations are never overwritten')
    values[service.config_variable] = str(path)
    values['PYTHONUNBUFFERED'] = '1'
    values['PYTHONIOENCODING'] = 'utf-8'
    return values


def start(service, values, log_directory):
    command = [str(service.python), '-u', '-X', 'utf8', '-m', 'uvicorn', 'main:app', '--host', '127.0.0.1',
               '--port', str(service.port), '--no-use-colors', *service.extra_arguments]
    options = {'creationflags': subprocess.CREATE_NEW_PROCESS_GROUP} if os.name == 'nt' else {'start_new_session': True}
    with (log_directory / (service.name + '.out.log')).open('wb') as output, (log_directory / (service.name + '.err.log')).open('wb') as errors:
        process = subprocess.Popen(command, cwd=service.directory, env=values, stdin=subprocess.DEVNULL,
                                   stdout=output, stderr=errors, **options)
    return OwnedService(service, process, log_directory)


def wait_ready(owned, stopping, timeout):
    deadline = time.monotonic() + timeout
    while not stopping.is_set():
        if owned.process.poll() is not None:
            raise RuntimeError(f'{owned.service.name}: startup exited; inspect {owned.log_directory}')
        if healthy(owned.service):
            print(f'READY {owned.service.name}: http://127.0.0.1:{owned.service.port}', flush=True)
            return
        if time.monotonic() >= deadline:
            raise RuntimeError(f'{owned.service.name}: startup timed out; inspect {owned.log_directory}')
        stopping.wait(0.25)


def force_stop(owned):
    if owned.process.poll() is not None:
        return
    if os.name == 'nt':
        subprocess.run(['taskkill', '/PID', str(owned.process.pid), '/T', '/F'], stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL, creationflags=subprocess.CREATE_NO_WINDOW, timeout=10, check=False)
    else:
        os.killpg(owned.process.pid, signal.SIGKILL)
    if owned.process.poll() is None:
        owned.process.kill()
    owned.process.wait(timeout=10)


def stop_owned(owned_services, timeout=130):
    active = [owned for owned in owned_services if owned.process.poll() is None]
    if not active:
        return
    print('Stopping services started by this launcher; waiting for recorder cleanup...', flush=True)
    for owned in active:
        try:
            if os.name == 'nt':
                owned.process.send_signal(signal.CTRL_BREAK_EVENT)
            else:
                os.killpg(owned.process.pid, signal.SIGTERM)
        except OSError:
            print(f'{owned.service.name}: console signal unavailable; stopping its owned process tree', flush=True)
            force_stop(owned)
    deadline = time.monotonic() + timeout
    for owned in active:
        try:
            owned.process.wait(timeout=max(0.1, deadline - time.monotonic()))
        except subprocess.TimeoutExpired:
            print(f'{owned.service.name}: graceful shutdown timed out; stopping its owned process tree', flush=True)
            force_stop(owned)


def run(definitions, log_root, stopping, startup_timeout=60, shutdown_timeout=130):
    pending = []
    for service in definitions:
        if port_open(service.port):
            if not healthy(service):
                raise RuntimeError(f'Port {service.port} is occupied by an unrecognized or unhealthy service; nothing on that port was stopped')
            print(f'REUSE {service.name}: http://127.0.0.1:{service.port} (not owned; will not be stopped)', flush=True)
        else:
            pending.append((service, environment(service)))
    if not pending:
        print('Both services are already running. No additional window is needed.', flush=True)
        return
    log_directory = log_root / (datetime.now().strftime('%Y%m%d-%H%M%S-%f') + '-' + str(os.getpid()))
    log_directory.mkdir(parents=True, exist_ok=False)
    print(f'Logs: {log_directory}', flush=True)
    owned = []
    try:
        for service, values in pending:
            if stopping.is_set():
                return
            owned.append(start(service, values, log_directory))
        for entry in owned:
            wait_ready(entry, stopping, startup_timeout)
        if stopping.is_set():
            return
        print('Services ready. Keep ONLY this window open; Ctrl+C stops services started here.', flush=True)
        print('Ubuntu Go/MySQL/LiveKit must still be running; no LLM calls or recording are started automatically.', flush=True)
        while not stopping.wait(0.5):
            for entry in owned:
                if entry.process.poll() is not None:
                    raise RuntimeError(f'{entry.service.name}: service exited; inspect {log_directory}')
    finally:
        stop_owned(owned, shutdown_timeout)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--ai-port', type=int, default=18080)
    parser.add_argument('--meeting-port', type=int, default=18081)
    arguments = parser.parse_args()
    root = Path(__file__).resolve().parents[2]
    stopping = threading.Event()
    signal.signal(signal.SIGINT, lambda *_: stopping.set())
    if hasattr(signal, 'SIGBREAK'):
        signal.signal(signal.SIGBREAK, lambda *_: stopping.set())
    if os.name != 'nt':
        signal.signal(signal.SIGTERM, lambda *_: stopping.set())
    try:
        run(services(root, arguments.ai_port, arguments.meeting_port), root / 'build' / 'local-services', stopping)
    except (RuntimeError, OSError, ValueError, subprocess.SubprocessError) as error:
        print(f'Local services failed: {error}', flush=True)
        return 1
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
