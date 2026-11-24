import http.server
import json
import subprocess
import sys
import threading
import time


def event(kind, **values):
    payload = json.dumps({"type": kind, **values}, ensure_ascii=False).encode()
    return b"event: " + kind.encode() + b"\r\ndata: " + payload + b"\r\n\r\n"


class Fixture(http.server.BaseHTTPRequestHandler):
    def log_message(self, _format, *_args):
        pass

    def do_POST(self):
        self.server.calls.append(self.path)
        length = int(self.headers.get("Content-Length", "0"))
        payload = json.loads(self.rfile.read(length))
        assert self.headers["Authorization"] == "Bearer fixture-only-token"
        assert payload == {
            "stream": True,
            "store": False,
            "model": "test-model",
            "input": "Synthetic prompt ∆",
            "max_output_tokens": 2048,
        }
        if self.path == "/denied":
            self.send_response(401)
            self.end_headers()
            self.wfile.write(b"untrusted body")
            return
        if self.path == "/redirect":
            self.send_response(302)
            self.send_header("Location", "/never")
            self.end_headers()
            return
        self.send_response(200)
        content_type = "application/json" if self.path == "/incorrect-media" else "text/event-stream; charset=utf-8"
        self.send_header("Content-Type", content_type)
        self.end_headers()
        if self.path == "/cancel":
            self.wfile.write(event("response.output_text.delta", delta="first"))
            self.wfile.flush()
            time.sleep(0.7)
            try:
                self.wfile.write(event("response.output_text.delta", delta="late"))
            except (BrokenPipeError, ConnectionResetError):
                pass
            return
        stream = event("response.output_text.delta", delta="draft ∆")
        if self.path != "/incomplete":
            stream += event("response.completed", response={"status": "completed"})
        for offset in range(0, len(stream), 7):
            self.wfile.write(stream[offset:offset + 7])
            self.wfile.flush()
            time.sleep(0.002)


class Server(http.server.ThreadingHTTPServer):
    daemon_threads = True

    def handle_error(self, request, client_address):
        self.failed = True


def main(binary):
    try:
        server = Server(("127.0.0.1", 0), Fixture)
    except PermissionError:
        print("Loopback sockets are unavailable")
        return 77
    with server:
        server.calls = []
        server.failed = False
        worker = threading.Thread(target=server.serve_forever, daemon=True)
        worker.start()
        try:
            status = subprocess.run([binary, f"http://127.0.0.1:{server.server_port}"],
                                    timeout=10, check=False).returncode
        finally:
            server.shutdown()
            worker.join()
        if status != 0:
            return status
        expected = ["/stream", "/cancel", "/denied", "/redirect", "/incomplete", "/incorrect-media"]
        if server.failed or server.calls != expected:
            print("Unexpected provider fixture activity", file=sys.stderr)
            return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1]))
