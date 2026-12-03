#!/usr/bin/env python3
"""Exercise the production helper's IPC and network with a mocked Finder pasteboard."""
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


def encoded(data):
    return base64.b64encode(data).decode("ascii")


class Host(http.server.BaseHTTPRequestHandler):
    received = queue.Queue()

    def do_POST(self):
        length = int(self.headers.get("Content-Length", "0"))
        self.received.put((self.path, self.rfile.read(length),
                           self.headers.get("X-File-Transfer-Error")))
        self.send_response(200)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def log_message(self, *_args):
        pass


def check_stop_without_eof(executable, env):
    # Unlike the preceding test, leave stdin open after stop; a reader stuck
    # in getline must not prevent an otherwise successful helper shutdown.
    stderr = tempfile.TemporaryFile(mode="w+t")
    proc = subprocess.Popen([executable], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                            stderr=stderr, env=env, text=True, bufsize=1)
    messages = queue.Queue()
    threading.Thread(target=lambda: [messages.put(line) for line in proc.stdout],
                     daemon=True).start()
    try:
        proc.stdin.write('{"version":1,"type":"ping","sequence":9}\n')
        proc.stdin.flush()
        response = json.loads(messages.get(timeout=10))
        assert response["type"] == "pong" and response["sequence"] == 9, response
        proc.stdin.write('{"version":1,"type":"stop","sequence":10}\n')
        proc.stdin.flush()
        assert proc.wait(timeout=10) == 0
        stderr.seek(0)
        assert "forcing stdin reader termination" not in stderr.read()
    except Exception:
        stderr.seek(0)
        print(stderr.read(), file=sys.stderr)
        raise
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait(timeout=5)
        proc.stdin.close()
        proc.stdout.close()
        stderr.close()


def main():
    if len(sys.argv) != 2:
        raise SystemExit("usage: smoke.py /path/to/clipboard_helper_finder_mock")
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
            file = Path(tmp) / "copied.txt"
            data = b"Finder mock file contents\n"
            file.write_bytes(data)
            env = dict(os.environ, QT_QPA_PLATFORM="offscreen", MOONLIGHT_TEST_FILE=str(file))
            stderr = tempfile.TemporaryFile(mode="w+t")
            proc = subprocess.Popen([sys.argv[1]], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                    stderr=stderr, env=env, text=True, bufsize=1)
            messages = queue.Queue()
            threading.Thread(target=lambda: [messages.put(line) for line in proc.stdout],
                             daemon=True).start()

            def send(obj):
                obj["version"] = 1
                proc.stdin.write(json.dumps(obj, separators=(",", ":")) + "\n")
                proc.stdin.flush()

            def receive():
                try:
                    return json.loads(messages.get(timeout=10))
                except queue.Empty as exc:
                    raise RuntimeError("helper did not respond in time") from exc

            try:
                send({"type": "configure", "sequence": 1, "host": {
                    "address": "127.0.0.1", "httpsPort": server.server_port,
                    "serverCertPem": encoded(cert), "clientCertPem": encoded(cert),
                    "clientKeyPem": encoded(key)}})
                ready = receive()
                assert ready["type"] == "ready" and ready["sequence"] == 1, ready
                local = receive()
                assert local["type"] == "localFrame", local
                frame = base64.b64decode(local["payload"], validate=True)
                assert frame[0:2] == bytes((1, 4)), "expected a file offer, not icon or text"
                length = struct.unpack_from("<I", frame, 6)[0]
                assert length == len(frame) - 10
                offer = json.loads(frame[10:])
                assert len(offer["files"]) == 1
                assert offer["files"][0]["path"] == "copied.txt"
                assert str(file).encode() not in frame
                ticket = "0" * 31 + "1"
                pull = json.dumps({"ticket": ticket, "id": offer["id"], "index": 0,
                                   "offset": 0, "length": len(data)},
                                  separators=(",", ":")).encode()
                host_frame = bytes((1, 5)) + struct.pack("<II", 0, len(pull)) + pull
                send({"type": "hostFrame", "sequence": 2, "payload": encoded(host_frame)})
                path, body, error = Host.received.get(timeout=10)
                assert path == "/api/v1/file-transfer/chunk/" + ticket
                assert body == data and error is None
                # Match the real client shutdown: send stop, then close stdin.
                send({"type": "stop", "sequence": 3})
                proc.stdin.close()
                assert proc.wait(timeout=10) == 0
            except Exception:
                stderr.seek(0)
                print(stderr.read(), file=sys.stderr)
                raise
            finally:
                if proc.poll() is None:
                    proc.kill()
                    proc.wait(timeout=5)
                proc.stdout.close()
                stderr.close()
            check_stop_without_eof(sys.argv[1], env)
        print("clipboard_helper_finder_mock=passed")
    finally:
        server.shutdown()
        server.server_close()


if __name__ == "__main__":
    main()
