#!/usr/bin/env python3
"""Exercise host-to-Mac file offers through the real helper process and IPC."""
import base64
import http.server
import json
import os
from pathlib import Path
import queue
import ssl
import struct
import subprocess
import sys
import tempfile
import threading
import time
from urllib.parse import unquote, urlsplit


def encoded(data):
    return base64.b64encode(data).decode("ascii")


class Host(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        self.server.requests.put(self.path)
        if self.path == self.server.stall_path:
            self.server.release_stall.wait(timeout=30)
            return
        if self.path == self.server.fail_path:
            self.send_response(410)
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        content = self.server.files.get(self.path)
        if content is None:
            self.send_error(404)
            return
        self.send_response(200)
        self.send_header("Content-Length", str(len(content)))
        self.end_headers()
        self.wfile.write(content)

    def log_message(self, *_args):
        pass


def wait_until(predicate, description, timeout=10):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if predicate():
            return
        time.sleep(0.01)
    raise RuntimeError("timed out waiting for " + description)


def run_case(executable, cert, key, server, root, failure, stall=False):
    cache = root / "cache"
    observation = root / "clipboard.json"
    env = dict(os.environ, QT_QPA_PLATFORM="offscreen", TMPDIR=str(root),
               MOONLIGHT_TEST_CACHE=str(cache), MOONLIGHT_TEST_OBSERVATION=str(observation))
    stderr = tempfile.TemporaryFile(mode="w+t")
    proc = subprocess.Popen([executable], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                            stderr=stderr, env=env, text=True, bufsize=1)
    messages = queue.Queue()

    def read_stdout():
        for line in proc.stdout:
            messages.put(line)

    stdout_reader = threading.Thread(target=read_stdout, daemon=True)
    stdout_reader.start()

    def send(obj):
        obj["version"] = 1
        proc.stdin.write(json.dumps(obj, separators=(",", ":")) + "\n")
        proc.stdin.flush()

    def logs_contain(text):
        stderr.flush()
        stderr.seek(0)
        return text in stderr.read()

    offer_id = "a" * 64
    folder = "资料 Folder"
    data = b"host folder content\n"
    top = b"independent top level file\n"
    prefix = "/api/v1/file-transfer/" + offer_id + "/"
    server.requests = queue.Queue()
    server.files = {prefix + "1": data, prefix + "3": b"", prefix + "4": top}
    server.fail_path = prefix + "4" if failure else None
    server.stall_path = prefix + "1" if stall else None
    server.release_stall = threading.Event()
    offer = {"version": 2, "id": offer_id, "type": "files", "source": "clipboard",
             "total_size": len(data) + len(top), "expires_in": 3600,
             "files": [{"path": folder, "size": 0, "dir": True},
                       {"path": folder + "/文件 one.txt", "size": len(data), "dir": False},
                       {"path": folder + "/empty dir", "size": 0, "dir": True},
                       {"path": folder + "/empty.bin", "size": 0, "dir": False},
                       {"path": "top.txt", "size": len(top), "dir": False}]}
    payload = json.dumps(offer, ensure_ascii=False, separators=(",", ":")).encode()
    frame = bytes((1, 4)) + struct.pack("<II", 0, len(payload)) + payload
    try:
        send({"type": "configure", "sequence": 1, "host": {
            "address": "127.0.0.1", "httpsPort": server.server_port,
            "serverCertPem": encoded(cert), "clientCertPem": encoded(cert),
            "clientKeyPem": encoded(key)}})
        ready = json.loads(messages.get(timeout=10))
        assert ready["type"] == "ready" and ready["sequence"] == 1, ready
        wait_until(observation.exists, "initial clipboard snapshot")
        assert json.loads(observation.read_text())["text"] == "existing local clipboard"
        observation.unlink()
        send({"type": "hostFrame", "sequence": 2, "payload": encoded(frame)})
        if stall:
            assert server.requests.get(timeout=5) == prefix + "1"
            wait_until(lambda: list(cache.glob("item-*")), "stalled staging directory")
        elif failure:
            wait_until(lambda: logs_contain("host file download failed"), "failed download")
            assert not observation.exists(), "partial download was published to the clipboard"
            wait_until(lambda: not cache.exists() or not list(cache.glob("item-*")),
                       "failed temporary directory cleanup")
        else:
            wait_until(observation.exists, "published clipboard URLs")
            snapshot = json.loads(observation.read_text())
            urls = snapshot["urls"]
            assert len(urls) == 2, snapshot
            paths = []
            for url in urls:
                parsed = urlsplit(url)
                assert parsed.scheme == "file" and not parsed.netloc, url
                path = Path(unquote(parsed.path)).resolve()
                assert path.is_relative_to(cache.resolve()), path
                paths.append(path)
            by_name = {path.name: path for path in paths}
            assert set(by_name) == {folder, "top.txt"}, by_name
            assert (by_name[folder] / "文件 one.txt").read_bytes() == data
            assert (by_name[folder] / "empty.bin").read_bytes() == b""
            assert (by_name[folder] / "empty dir").is_dir()
            assert by_name["top.txt"].read_bytes() == top
            receipt = json.loads(messages.get(timeout=5))
            assert receipt["type"] == "localFrame", receipt
            expected = struct.pack("<BBII", 1, 6, 0, 64) + offer_id.encode("ascii")
            assert base64.b64decode(receipt["payload"]) == expected
        if not stall:
            requests = [server.requests.get(timeout=5) for _ in range(3)]
            assert requests == [prefix + "1", prefix + "3", prefix + "4"], requests
        send({"type": "stop", "sequence": 3})
        proc.stdin.close()
        assert proc.wait(timeout=10) == 0
        # Drain stdout before checking that the helper did not echo the offer.
        stdout_reader.join(timeout=5)
        assert not stdout_reader.is_alive(), "stdout reader did not finish"
        assert messages.empty(), "unexpected echo or receipt after failure or stop"
        if stall:
            assert not list(cache.glob("item-*")), "stalled staging directory survived stop"
            assert not observation.exists(), "stalled transfer was published"
        elif not failure:
            # Finder may paste after helper shutdown; published files must survive it.
            assert by_name["top.txt"].read_bytes() == top
    except Exception:
        stderr.seek(0)
        print(stderr.read(), file=sys.stderr)
        raise
    finally:
        server.release_stall.set()
        if proc.poll() is None:
            proc.kill()
            proc.wait(timeout=5)
        if not proc.stdin.closed:
            proc.stdin.close()
        proc.stdout.close()
        stderr.close()


def main():
    if len(sys.argv) != 2:
        raise SystemExit("usage: smoke.py /path/to/clipboard_helper_inbound_mock")
    fixtures = Path(__file__).resolve().parents[1] / "clipboard_payload_routing" / "fixtures"
    cert = (fixtures / "server.pem").read_bytes()
    key = (fixtures / "server-key.pem").read_bytes()
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Host)
    tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    tls.load_cert_chain(fixtures / "server.pem", fixtures / "server-key.pem")
    server.socket = tls.wrap_socket(server.socket, server_side=True)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            success = root / "success"
            failure = root / "failure"
            stalled = root / "stalled"
            success.mkdir()
            failure.mkdir()
            stalled.mkdir()
            run_case(sys.argv[1], cert, key, server, success, False)
            run_case(sys.argv[1], cert, key, server, failure, True)
            run_case(sys.argv[1], cert, key, server, stalled, False, stall=True)
        print("clipboard_helper_inbound_mock=passed")
    finally:
        server.shutdown()
        server.server_close()


if __name__ == "__main__":
    main()
