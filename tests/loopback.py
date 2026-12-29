"""Two local responders. CONNECT terminates here and never forwards traffic."""

import collections
import http.server
import os
import pathlib
import ssl
import subprocess
import sys
import tempfile
import threading
import urllib.parse


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *_):
        pass

    def send(self, code, body=b"", **headers):
        self.send_response(code)
        for key, value in headers.items():
            self.send_header(key.replace("_", "-"), value)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Connection", "close")
        self.end_headers()
        if self.command == "GET":
            self.wfile.write(body)
        self.close_connection = True

    def do_CONNECT(self):
        if self.server.origin or self.path != self.server.authority:
            return self.send(403)
        self.server.calls.append(("CONNECT", self.path))
        self.send_response_only(200, "Connection Established")
        self.end_headers()
        self.wfile.flush()
        with self.server.tls.wrap_socket(self.connection, server_side=True) as secure:
            self.connection = secure
            self.rfile = secure.makefile("rb")
            self.wfile = secure.makefile("wb")
            self.handle_one_request()
            self.wfile.flush()
        self.close_connection = True

    def do_HEAD(self):
        path = urllib.parse.urlsplit(self.path).path
        self.server.calls.append((self.command, path))
        if self.headers.get("Authorization") or self.headers.get("Cookie") or self.headers.get("Referer"):
            return self.send(400)
        if path in ("/entered", "/closed"):
            event = self.server.entered if path == "/entered" else self.server.closed
            return self.send(200 if event.wait(4) else 500, path[1:].encode())
        if path == "/peer":
            return self.send(200, b"peer")
        if path == "/wait" or path == "/timeout":
            if path == "/wait":
                self.server.entered.set()
            self.connection.settimeout(4)
            try:
                disconnected = not self.connection.recv(1)
            except ConnectionResetError:
                disconnected = True
            except TimeoutError:
                disconnected = False
            if disconnected:
                closed = self.server.closed if path == "/wait" else self.server.timeout_closed
                closed.set()
            self.close_connection = True
            return
        if path == "/fallback" and self.command == "HEAD":
            return self.send(405)
        if path == "/busy":
            return self.send(429, Retry_After="120")
        if path == "/auth":
            return self.send(407, Proxy_Authenticate='Basic realm="fixture"')
        if path == "/redirect":
            return self.send(302, Location="/never-follow")
        if path == "/ip":
            return self.send(200, b'{"ip":"192.0.2.1"}')
        if path == "/large":
            return self.send(200, b"x" * 256)
        self.send(200, b"ok")

    do_GET = do_HEAD


def check(exe, cert, tls, manual, excluded):
    with http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler) as origin, \
            http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler) as proxy:
        origin.origin, proxy.origin = True, False
        servers = [origin, proxy]
        threads = []
        authority = f"127.0.0.1:{origin.server_port}"
        entered, closed, timeout_closed = threading.Event(), threading.Event(), threading.Event()
        for server in servers:
            server.tls = tls
            server.authority = authority
            server.calls = []
            server.entered, server.closed = entered, closed
            server.timeout_closed = timeout_closed
            thread = threading.Thread(target=server.serve_forever, args=(0.02,), daemon=True)
            thread.start()
            threads.append(thread)
        try:
            environment = {k: v for k, v in os.environ.items()
                           if k.lower() not in ("http_proxy", "https_proxy", "all_proxy", "no_proxy")}
            if excluded:
                environment["NO_PROXY"] = "127.0.0.1"
            command = [exe, "manual" if manual else "worker", str(origin.server_port),
                       str(proxy.server_port), cert, "excluded" if excluded else "control"]
            process = subprocess.run(command, env=environment, timeout=18, check=False)
            print("origin", origin.calls, "fixture", proxy.calls, flush=True)
            process.check_returncode()
            if not excluded and not timeout_closed.wait(2):
                raise RuntimeError("The timed-out connection remained open")
            expected_origin = [("HEAD", "/ok")] if excluded else [
                ("GET", "/entered"), ("GET", "/closed"), ("GET", "/peer")]
            expected_proxy = [] if excluded else [
                ("HEAD", "/ok"), ("HEAD", "/fallback"), ("GET", "/fallback"),
                ("HEAD", "/redirect"), ("HEAD", "/auth"), ("HEAD", "/busy"),
                ("GET", "/large"), ("HEAD", "/timeout"), ("GET", "/ip"),
                ("CONNECT", authority), ("HEAD", "/tls"), ("HEAD", "/wait")]
            for server, expected in zip(servers, [expected_origin, expected_proxy]):
                if collections.Counter(server.calls) != collections.Counter(expected):
                    raise RuntimeError(f"Unexpected recipients or retries: {server.calls}, expected {expected}")
        finally:
            for server in servers:
                server.shutdown()
            for thread in threads:
                thread.join(timeout=3)


def main():
    exe, openssl = map(pathlib.Path, sys.argv[1:3])
    with tempfile.TemporaryDirectory(prefix="proxyq-tls-", dir=pathlib.Path.cwd()) as temp:
        cert, key = pathlib.Path(temp) / "local.pem", pathlib.Path(temp) / "key.pem"
        config = pathlib.Path(temp) / "local.cnf"
        config.write_text("[req]\ndistinguished_name = dn\n[dn]\n", encoding="ascii")
        subprocess.run([openssl, "req", "-config", config, "-x509", "-newkey", "rsa:2048",
                        "-nodes", "-days", "1", "-subj", "/CN=localhost",
                        "-addext", "subjectAltName=IP:127.0.0.1,DNS:localhost",
                        "-addext", "basicConstraints=critical,CA:TRUE", "-keyout", key, "-out", cert],
                       check=True, timeout=10)
        tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        tls.load_cert_chain(cert, key)
        for manual in (False, True):
            for excluded in (False, True):
                check(exe.resolve(), cert, tls, manual, excluded)


if __name__ == "__main__":
    main()
