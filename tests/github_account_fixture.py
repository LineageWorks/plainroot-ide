import http.server
import subprocess
import sys
import threading


class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *_args):
        pass

    def do_GET(self):
        self.server.calls.append(self.path)
        if self.headers.get("Authorization") != "Bearer github-fixture-key":
            self.send_error(400)
            return
        if self.path == "/denied":
            self.send_error(401)
            return
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.end_headers()
        self.wfile.write(b'{"login":"synthetic-hub-user","id":1}')


try:
    server = http.server.HTTPServer(("127.0.0.1", 0), Handler)
except PermissionError:
    print("Loopback sockets are unavailable")
    raise SystemExit(77)
with server:
    server.calls = []
    worker = threading.Thread(target=server.serve_forever, daemon=True)
    worker.start()
    try:
        result = subprocess.run([sys.argv[1], f"http://127.0.0.1:{server.server_port}"],
                                timeout=10, check=False)
    finally:
        server.shutdown()
        worker.join()
    raise SystemExit(0 if result.returncode == 0 and server.calls == ["/user", "/denied"] else 1)
