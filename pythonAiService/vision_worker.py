import argparse
import os
from pathlib import Path
import sys
import threading


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--port', type=int, required=True)
    arguments = parser.parse_args()
    if not 1024 <= arguments.port <= 65535:
        parser.error('Invalid loopback port')
    for name in ('SMARTMEET_LLM_API_KEY', 'SMARTMEET_LLM_BASE_URL', 'SMARTMEET_LLM_MODEL', 'SMARTMEET_INTERNAL_KEY',
                 'SMARTMEET_SEGMENT_MODEL', 'SMARTMEET_DETECT_MODEL', 'SMARTMEET_SEGMENT_ENABLED', 'SMARTMEET_DETECT_ENABLED'):
        os.environ.pop(name, None)
    os.environ['SMARTMEET_AI_CONFIG'] = str(Path(__file__).with_name('vision_service.ini'))
    os.environ['SMARTMEET_AI_PROVIDER_MODE'] = 'local'
    os.environ['SMARTMEET_SERVICE_ROLE'] = 'vision'
    import uvicorn
    server = uvicorn.Server(uvicorn.Config('main:app', host='127.0.0.1', port=arguments.port,
                                         use_colors=False, timeout_graceful_shutdown=3))
    server.config.load()

    def watch_owner():
        if os.name == 'nt':
            import ctypes
            from ctypes import wintypes
            import msvcrt
            handle = msvcrt.get_osfhandle(sys.stdin.fileno())
            buffer = ctypes.create_string_buffer(1)
            consumed = wintypes.DWORD()
            ctypes.windll.kernel32.ReadFile(wintypes.HANDLE(handle), buffer, 1, ctypes.byref(consumed), None)
        else:
            os.read(sys.stdin.fileno(), 1)
        server.should_exit = True

    threading.Thread(target=watch_owner, daemon=True).start()
    server.run()


if __name__ == '__main__':
    main()
