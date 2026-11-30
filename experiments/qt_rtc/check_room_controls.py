"""Exercise roles and cooperative share-stop acknowledgement on the local server."""
import json
import os
import secrets
import time
import websocket


class Peer:
    def __init__(self, name, room):
        self.name, self.room = name, room
        self.identity = room + "_" + name
        self.password = secrets.token_urlsafe(24)
        self.socket = websocket.create_connection(os.environ.get("SMARTMEET_SIGNAL_URL", "ws://192.168.16.132:9001"),
                                                   timeout=11, http_proxy_host=None, http_no_proxy=["*"])
        self.send(type="auth_register", user=name, password=self.password)
        self.wait("auth_registered")
        self.send(type="auth_login", user=name, password=self.password)
        self.wait("auth_ok")
        self.send(type="join", room=room, stream=self.identity)
        self.wait("members")

    def send(self, **message):
        self.socket.send(json.dumps(message))

    def wait(self, kind, **fields):
        deadline = time.monotonic()+12
        while time.monotonic() < deadline:
            message = json.loads(self.socket.recv())
            if message.get("type") == kind and all(message.get(key) == value for key, value in fields.items()):
                return message
        raise AssertionError("Response missing: "+kind)

    def command(self, target, action, kind="cmd_result", **fields):
        self.send(type="cmd", room=self.room, to=target.identity, action=action)
        return self.wait(kind, action=action, to=target.identity, **fields)

    def snapshot(self):
        self.send(type="join", room=self.room, stream=self.identity)
        message = self.wait("members")
        self.send(type="ping")
        while True:
            received = json.loads(self.socket.recv())
            if received.get("type") == "pong":
                return {member["stream"]:member for member in message["members"]}
            if received.get("type") == "members":
                message = received


def main():
    prefix = "rtc_smoke_"+secrets.token_hex(4)
    room = "roles_"+secrets.token_hex(4)
    peers = []
    try:
        host = Peer(prefix+"a",room); peers.append(host)
        cohost = Peer(prefix+"b",room); peers.append(cohost)
        member = Peer("rtc_smoke_"+secrets.token_hex(4)+"a",room); peers.append(member)
        print("Temporary users:", *(peer.name for peer in peers))
        cohost.command(cohost,"set_host","cmd_error",code="forbidden")
        host.command(cohost,"set_cohost",state="applied")
        cohost.command(member,"set_host","cmd_error",code="forbidden")
        cohost.command(host,"stop_share","cmd_error",code="forbidden")
        host.command(member,"set_host",state="applied")
        host.command(cohost,"set_cohost","cmd_error",code="forbidden")
        member.command(cohost,"unset_cohost",state="applied")
        cohost.command(host,"mute_audio","cmd_error",code="forbidden")
        member.command(cohost,"set_cohost",state="applied")
        member.socket.close()
        for attempt in range(20):
            states = cohost.snapshot()
            if states[cohost.identity]["role"] == "host": break
            time.sleep(0.1)
        else: raise AssertionError("Cohost did not inherit host")
        assert states[host.identity]["role"] == "member"
        host.send(type="update", share=True)
        host.snapshot()
        request = cohost.command(host,"stop_share",state="requested")
        host.wait("ctrl",action="stop_share",request_id=request["request_id"])
        assert cohost.snapshot()[host.identity]["share"] is True
        host.send(type="update", share=False, share_request_id="stale-request")
        host.snapshot()
        assert cohost.snapshot()[host.identity]["share"] is True
        host.send(type="update", share=False, share_request_id=request["request_id"])
        cohost.wait("cmd_result",action="stop_share",state="applied",request_id=request["request_id"])
        assert cohost.snapshot()[host.identity]["share"] is False
        host.send(type="update",share=True)
        host.snapshot()
        request = cohost.command(host,"stop_share",state="requested")
        cohost.wait("cmd_error",action="stop_share",code="share_stop_timeout",request_id=request["request_id"])
        assert cohost.snapshot()[host.identity]["share"] is True
        request = cohost.command(host,"stop_share",state="requested")
        host.wait("ctrl",action="stop_share",request_id=request["request_id"])
        host.socket.close()
        cohost.wait("cmd_error",action="stop_share",code="target_left",request_id=request["request_id"])
        print("PASS: role transfer, revoked privileges, cohost succession, confirmed share stop, stale replies, timeout and departure.")
    finally:
        for peer in peers: peer.socket.close()


if __name__ == "__main__":
    main()
