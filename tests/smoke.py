#!/usr/bin/env python3
"""Exercise authentication, channels, framed media, and restart persistence."""
import base64
from contextlib import contextmanager
import json
from pathlib import Path
import random
import socket
import struct
import subprocess
import sys
import tempfile
import time
import zlib


class Peer:
    def __init__(self, sock):
        self.socket = sock
        self.socket.settimeout(5)
        self.file = sock.makefile("rb")

    def send(self, kind, **fields):
        self.socket.sendall(json.dumps({"type": kind, **fields}).encode() + b"\n")

    def kind(self, kind):
        for _ in range(150):
            line = self.file.readline()
            if not line:
                raise AssertionError(f"Disconnected while waiting for {kind}")
            message = json.loads(line)
            if message["type"] == kind:
                return message
        raise AssertionError(f"Did not receive {kind}")

    def close(self):
        self.file.close()
        self.socket.close()


@contextmanager
def launch(executable, data, count):
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        port = probe.getsockname()[1]
    server = subprocess.Popen(
        [str(executable), str(port), "127.0.0.1", str(data)], stdout=subprocess.DEVNULL
    )
    peers = []
    try:
        for _ in range(100):
            if server.poll() is not None:
                raise RuntimeError("Server failed to start")
            try:
                peers.append(Peer(socket.create_connection(("127.0.0.1", port), timeout=0.15)))
                break
            except OSError:
                time.sleep(0.05)
        else:
            raise RuntimeError("Server did not become ready")
        peers.extend(Peer(socket.create_connection(("127.0.0.1", port))) for _ in range(count - 1))
        yield peers
    finally:
        for peer in peers:
            peer.close()
        server.terminate()
        try:
            server.wait(timeout=3)
        except subprocess.TimeoutExpired:
            server.kill()
            server.wait()


def sign_in(peer, user, *, register=False):
    if register:
        peer.send("register", username=user, email=f"{user}@example.test", password="test-password")
        assert "successful" in peer.kind("notice")["text"]
    peer.send("login", username=user, password="test-password")
    assert peer.kind("welcome")["name"] == user
    assert peer.kind("channel_joined")["name"] == "general"


def sample_png():
    def chunk(kind, payload):
        return (struct.pack(">I", len(payload)) + kind + payload
                + struct.pack(">I", zlib.crc32(kind + payload)))

    width, height = 180, 100
    pixels = random.Random(7)
    scanlines = b"".join(b"\0" + pixels.randbytes(width * 4) for _ in range(height))
    return (b"\x89PNG\r\n\x1a\n"
            + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(scanlines))
            + chunk(b"IEND", b""))


def fetch(peer, attachment):
    content = bytearray()
    while len(content) < attachment["size"]:
        peer.send("media_get", id=attachment["id"], offset=len(content))
        start = len(content)
        for _ in range(13):
            message = json.loads(peer.file.readline())
            if message["type"] == "media_batch":
                assert message["offset"] == len(content) > start
                break
            assert message["type"] == "media_data" and message["id"] == attachment["id"]
            content.extend(base64.b64decode(message["data"], validate=True))
        else:
            raise AssertionError("Missing media batch boundary")
    return bytes(content)


def check(executable, start=launch):
    media = sample_png()
    with tempfile.TemporaryDirectory() as directory:
        data = Path(directory)
        with start(executable, data, 3) as (alice, bob, guest):
            guest.send("media_get", id="unknown", offset=0)
            assert "log in" in guest.kind("error")["text"]

            sign_in(alice, "Alice", register=True)
            sign_in(bob, "Bob", register=True)
            alice.send("create_channel", name="media")
            assert alice.kind("channel_joined")["name"] == "media"
            bob.send("join_channel", name="media")
            assert bob.kind("channel_joined")["name"] == "media"

            alice.socket.sendall(b'{"type":"chat",')
            alice.socket.sendall(b'"text":"Saved text"}\n')
            assert bob.kind("chat")["text"] == "Saved text"
            assert alice.kind("chat")["text"] == "Saved text"

            alice.send("media_begin", channel="media", name="sample.png", size=len(media), text="A caption")
            alice.kind("media_ready")
            for start_offset in range(0, len(media), 4096):
                payload = base64.b64encode(media[start_offset:start_offset + 4096]).decode()
                alice.send("media_chunk", data=payload)
            alice.send("media_finish")
            alice.kind("media_saved")

            message = bob.kind("chat")
            attachment = message["attachment"]
            assert message["text"] == "A caption" and attachment["mime"] == "image/png"
            assert fetch(bob, attachment) == media

            bob.send("join_channel", name="general")
            bob.kind("channel_joined")
            bob.send("media_get", id=attachment["id"], offset=0)
            assert bob.kind("media_error")["action"] == "download"

            alice.send("media_begin", channel="media", name="interrupted.png", size=len(media))
            alice.kind("media_ready")
            alice.send("media_chunk", data="invalid!")
            assert alice.kind("media_error")["action"] == "upload"
            guest.socket.sendall(b"x" * 8192)
            assert "large" in guest.kind("error")["text"]

        with start(executable, data, 1) as (alice,):
            sign_in(alice, "Alice")
            alice.send("join_channel", name="media")
            assert alice.kind("channel_joined")["name"] == "media"
            assert alice.kind("chat")["text"] == "Saved text"
            saved = alice.kind("chat")
            assert saved == message and fetch(alice, saved["attachment"]) == media
            assert len(list((data / "media").iterdir())) == 1
    print("PASS: authentication, channel access, text, chunked media, invalid input, restart persistence")


if __name__ == "__main__":
    check(Path(sys.argv[1] if len(sys.argv) > 1 else "build/chat_server").resolve())
