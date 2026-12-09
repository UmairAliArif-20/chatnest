#!/usr/bin/env python3
"""
ChatNest Web Client (Phase 4 Application Layer)
Connects the browser UI to the C++ OpenMP ChatNest TCP server.
Uses only Python standard library so no pip installs are required.
"""

import json
import socket
import sys
import threading
import uuid
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ENGINE_HOST = "127.0.0.1"
ENGINE_PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 9090
WEB_PORT = int(sys.argv[2]) if len(sys.argv) > 2 else 8080

# Map browser session_id -> live TCP socket to the C++ engine
sessions = {}
sessions_lock = threading.Lock()


class EngineConnection:
    def __init__(self, host, port):
        self.sock = socket.create_connection((host, port), timeout=5)
        self.file = self.sock.makefile("r", encoding="utf-8", errors="replace")
        self.lock = threading.Lock()

    def send_cmd(self, cmd):
        with self.lock:
            self.sock.sendall((cmd + "\n").encode("utf-8"))
            while True:
                line = self.file.readline()
                if not line:
                    raise ConnectionError("Disconnected from ChatNest engine")
                line = line.rstrip("\r\n")
                # Skip asynchronous push lines while waiting for direct command reply
                if line.startswith("BROADCAST ") or line.startswith("PM_RECV "):
                    continue
                return line

    def close(self):
        try:
            self.sock.sendall(b"QUIT\n")
        except OSError:
            pass
        try:
            self.sock.close()
        except OSError:
            pass


def get_session(sid):
    with sessions_lock:
        if sid not in sessions:
            sessions[sid] = EngineConnection(ENGINE_HOST, ENGINE_PORT)
        return sessions[sid]


class ChatNestHTTPHandler(BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):
        pass  # keep terminal clean

    def _send_json(self, data, status=200):
        body = json.dumps(data).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if self.path == "/" or self.path == "/index.html":
            html = (Path(__file__).parent / "index.html").read_bytes()
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(html)))
            self.end_headers()
            self.wfile.write(html)
            return
        self._send_json({"error": "Not found"}, 404)

    def do_POST(self):
        length = int(self.headers.get("Content-Length", 0))
        payload = json.loads(self.rfile.read(length).decode("utf-8") or "{}")
        sid = payload.get("sid") or str(uuid.uuid4())
        cmd = payload.get("cmd", "").strip()

        if self.path == "/api/cmd":
            try:
                conn = get_session(sid)
                reply = conn.send_cmd(cmd)
                self._send_json({"sid": sid, "reply": reply})
            except Exception as e:
                with sessions_lock:
                    old = sessions.pop(sid, None)
                    if old:
                        old.close()
                self._send_json({"sid": sid, "reply": f"ERR {e}"}, 500)
            return

        if self.path == "/api/disconnect":
            with sessions_lock:
                old = sessions.pop(sid, None)
                if old:
                    old.close()
            self._send_json({"sid": sid, "reply": "OK Disconnected"})
            return

        self._send_json({"error": "Unknown endpoint"}, 404)


if __name__ == "__main__":
    server = ThreadingHTTPServer(("127.0.0.1", WEB_PORT), ChatNestHTTPHandler)
    print(f"[ChatNest Web UI] Running at http://127.0.0.1:{WEB_PORT} -> C++ Engine {ENGINE_HOST}:{ENGINE_PORT}")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\nShutting down ChatNest Web UI...")
