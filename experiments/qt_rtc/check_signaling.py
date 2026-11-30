"""Negative authorization checks against a running local Go server. No tokens logged."""
import base64
import json
import os
import secrets
import socket
import time
import urllib.error
import urllib.parse
import urllib.request
import websocket


def main():
    name = "rtc_smoke_" + secrets.token_hex(4) + "a"
    password = secrets.token_urlsafe(24)
    room = "rtc_check_" + secrets.token_hex(4)
    identity = room + "_" + name
    ws = websocket.create_connection(os.environ.get("SMARTMEET_SIGNAL_URL", "ws://192.168.16.132:9001"),
                                     timeout=5, http_proxy_host=None, http_no_proxy=["*"])

    def exchange(request, kind, transport=None):
        transport = transport or ws
        transport.send(json.dumps(request))
        for _ in range(12):
            response = json.loads(transport.recv())
            if response.get("type") in ((kind,) if isinstance(kind, str) else kind):
                return response
        raise AssertionError("Expected response type missing: " + kind)

    print("Temporary test user:", name)
    try:
        assert exchange({"type": "rtc_token"}, "rtc_error")["code"] == "auth_required"
        exchange({"type": "auth_register", "user": name, "password": password}, "auth_registered")
        exchange({"type": "auth_login", "user": name, "password": password}, "auth_ok")
        assert exchange({"type": "rtc_token"}, "rtc_error")["code"] == "not_joined"
        assert exchange({"type": "join", "room": room, "stream": room + "_victim"}, "join_error")["code"] == "identity_mismatch"
        exchange({"type": "join", "room": room, "stream": identity}, "members")
        assert exchange({"type": "rtc_token", "room": "other"}, "rtc_error")["code"] == "room_mismatch"
        assert exchange({"type": "rtc_token", "stream": room + "_victim"}, "rtc_error")["code"] == "identity_mismatch"
        response = exchange({"type": "rtc_token", "room": room, "stream": identity, "request_id": "scope-test"}, "rtc_token")
        part = response["token"].split(".")[1]
        claims = json.loads(base64.urlsafe_b64decode(part + "=" * (-len(part) % 4)))
        assert response["request_id"] == "scope-test" and claims["sub"] == identity
        assert claims["video"]["room"] == room and claims["video"]["canPublishData"] is False
        assert 0 < claims["exp"] - time.time() <= 301
        media = urllib.parse.urlsplit(response["url"])
        base = urllib.parse.urlunsplit(("https" if media.scheme == "wss" else "http", media.netloc, "", "", ""))
        opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))

        def status(path, token=""):
            headers = {"Authorization": "Bearer " + token} if token else {}
            try:
                with opener.open(urllib.request.Request(base+path, headers=headers), timeout=3) as result:
                    return result.status
            except urllib.error.HTTPError as error:
                return error.code

        old_token = response["token"]
        assert status("/rtc/validate", old_token) == 200
        assert status("/rtc/validate") == 401
        assert status("/twirp/livekit.RoomService/ListRooms", old_token) == 404
        ws.send(json.dumps({"type": "leave"}))
        assert exchange({"type": "rtc_token"}, "rtc_error")["code"] == "not_joined"
        assert status("/rtc/validate", old_token) == 403
        exchange({"type": "join", "room": room, "stream": identity}, "members")
        renewed = exchange({"type": "rtc_token"}, "rtc_token")
        assert status("/rtc/validate", renewed["token"]) == 200
        assert status("/rtc/validate", old_token) == 403
        second = websocket.create_connection(os.environ.get("SMARTMEET_SIGNAL_URL", "ws://192.168.16.132:9001"),
                                             timeout=5, http_proxy_host=None, http_no_proxy=["*"])
        try:
            login = {"type": "auth_login", "user": name, "password": password}
            assert exchange(login, "auth_fail", second)["code"] == "account_in_use"
            assert status("/rtc/validate", renewed["token"]) == 200
            exchange({"type": "rtc_token"}, "rtc_token")
            repeat = exchange({"type": "join", "room": room, "stream": identity}, "members")
            assert repeat["room"] == room
            assert status("/rtc/validate", renewed["token"]) == 200
            ws.close()
            for attempt in range(20):
                result = exchange(login, ("auth_ok", "auth_fail"), second)
                if result["type"] == "auth_ok":
                    break
                assert result["code"] == "account_in_use"
                time.sleep(0.1)
            else:
                raise AssertionError("Account was not released after the original client disconnected")
        finally:
            second.close()
        # The local deployment keeps the actual SFU HTTP API on loopback only.
        try:
            bypass = socket.create_connection((media.hostname, 7885), timeout=2)
        except OSError:
            pass
        else:
            bypass.close()
            raise AssertionError("Internal SFU port is reachable from the client")
        print("PASS: unauthenticated/not-joined/spoofed/cross-room/after-leave requests rejected; scoped token issued.")
        print("PASS: RTC validates current membership; old tokens rejected after leave/rejoin; internal SFU port unreachable.")
        print("PASS: duplicate login rejected without evicting original; repeated join preserves media; login succeeds after disconnect.")
    finally:
        ws.close()


if __name__ == "__main__":
    main()
