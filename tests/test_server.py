#!/usr/bin/env python3
"""Servidor local de pruebas para el motor de descargas DCM 1DM+.

Sirve HTTP y HTTPS en puertos efimeros y expone /stats y /reset para que los
tests C++ comprueben rangos, redirecciones, chunked, TLS y limite de velocidad.
"""
import argparse
import json
import os
import signal
import ssl
import sys
import threading
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

PATTERN = bytes(((i * 31 + 7) & 255) for i in range(256))

STATS_LOCK = threading.Lock()
STATS = {"total": 0, "range": 0, "paths": {}}


def reset_stats():
    with STATS_LOCK:
        STATS["total"] = 0
        STATS["range"] = 0
        STATS["paths"] = {}


def record_request(method, path, range_header):
    with STATS_LOCK:
        STATS["total"] += 1
        if range_header:
            STATS["range"] += 1
        entry = STATS["paths"].setdefault(
            path, {"requests": 0, "ranges": 0, "methods": {}, "range_headers": []}
        )
        entry["requests"] += 1
        entry["methods"][method] = entry["methods"].get(method, 0) + 1
        if range_header:
            entry["ranges"] += 1
            if len(entry["range_headers"]) < 200:
                entry["range_headers"].append(range_header)


def content_slice(start, end):
    if end < start:
        return b""
    length = end - start + 1
    reps = length // 256 + 2
    buf = PATTERN * reps
    off = start % 256
    return buf[off : off + length]


def parse_range(header, total):
    """Devuelve (start, end) o None; lanza ValueError si es insatisfacible."""
    if not header:
        return None
    header = header.strip()
    if not header.lower().startswith("bytes="):
        return None
    spec = header[6:].split(",")[0].strip()
    if "-" not in spec:
        return None
    a, b = spec.split("-", 1)
    a = a.strip()
    b = b.strip()
    if a == "":
        # sufijo: bytes=-N
        if b == "":
            return None
        n = int(b)
        if n <= 0:
            raise ValueError
        start = max(0, total - n)
        end = total - 1
    else:
        start = int(a)
        if b == "":
            end = total - 1
        else:
            end = min(int(b), total - 1)
    if start < 0 or start >= total or end < start:
        raise ValueError
    return start, end


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "DCMTestServer/1.0"

    def log_message(self, fmt, *args):
        pass

    def scheme(self):
        return "https" if isinstance(self.connection, ssl.SSLSocket) else "http"

    def send_simple(self, status, body=b"", headers=None):
        self.send_response(status)
        self.send_header("Content-Type", "text/plain; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        if headers:
            for k, v in headers.items():
                self.send_header(k, v)
        self.end_headers()
        if self.command != "HEAD" and body:
            self.wfile.write(body)
        self.close_connection = True

    def do_HEAD(self):
        self.handle_request()

    def do_GET(self):
        self.handle_request()

    def handle_request(self):
        parsed = urllib.parse.urlsplit(self.path)
        path = parsed.path
        query = urllib.parse.parse_qs(parsed.query)
        range_hdr = self.headers.get("Range")

        if path == "/stats":
            with STATS_LOCK:
                body = json.dumps(STATS).encode()
            self.send_simple(200, body, {"Content-Type": "application/json"})
            return
        if path == "/reset":
            reset_stats()
            self.send_simple(200, b"ok")
            return

        record_request(self.command, path, range_hdr)

        def qint(name, default):
            try:
                return int(query.get(name, [str(default)])[0])
            except ValueError:
                return default

        if path.startswith("/file/") or path.startswith("/norange/"):
            allow_range = path.startswith("/file/")
            name = os.path.basename(path)
            size = max(0, qint("size", 100000))
            self.serve_content(name, size, allow_range)
            return
        if path.startswith("/chunked/"):
            name = os.path.basename(path)
            size = max(0, qint("size", 70000))
            self.serve_chunked(name, size)
            return
        if path == "/slow":
            name = query.get("name", ["slow.bin"])[0]
            size = max(1, qint("size", 262144))
            rate = max(1, qint("rate", 65536))
            self.serve_slow(name, size, rate)
            return
        if path == "/redirect":
            size = max(0, qint("size", 50000))
            name = query.get("name", ["redir.bin"])[0]
            host = self.headers.get("Host") or "%s:%d" % self.server.server_address[:2]
            loc = "%s://%s/file/%s?size=%d" % (self.scheme(), host, name, size)
            self.send_simple(302, b"", {"Location": loc})
            return
        if path == "/html":
            self.serve_html()
            return
        if path.startswith("/disposition/"):
            name = os.path.basename(path)
            body = b"contenido disposition\n"
            self.send_simple(
                200,
                body,
                {"Content-Disposition": 'attachment; filename="%s"' % name},
            )
            return
        if path == "/status404":
            self.send_simple(404, b"not found")
            return
        if path == "/status500":
            self.send_simple(500, b"server error")
            return
        self.send_simple(404, b"not found")

    def serve_content(self, name, size, allow_range):
        etag = '"dcm-%d"' % size
        rng = None
        if allow_range and self.headers.get("Range"):
            try:
                rng = parse_range(self.headers.get("Range"), size)
            except (ValueError, TypeError):
                self.send_simple(
                    416,
                    b"",
                    {"Content-Range": "bytes */%d" % size, "ETag": etag},
                )
                return
        if rng is not None:
            start, end = rng
            body = content_slice(start, end)
            self.send_response(206)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Accept-Ranges", "bytes")
            self.send_header("ETag", etag)
            self.send_header("Content-Range", "bytes %d-%d/%d" % (start, end, size))
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            if self.command != "HEAD":
                try:
                    self.wfile.write(body)
                except (BrokenPipeError, ConnectionResetError):
                    pass
            self.close_connection = True
            return
        body = content_slice(0, size - 1)
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        if allow_range:
            self.send_header("Accept-Ranges", "bytes")
        self.send_header("ETag", etag)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if self.command != "HEAD":
            try:
                self.wfile.write(body)
            except (BrokenPipeError, ConnectionResetError):
                pass
        self.close_connection = True

    def serve_chunked(self, name, size):
        data = content_slice(0, size - 1)
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Transfer-Encoding", "chunked")
        self.end_headers()
        if self.command == "HEAD":
            self.close_connection = True
            return
        try:
            step = 8192
            for off in range(0, len(data), step):
                chunk = data[off : off + step]
                self.wfile.write(b"%x\r\n" % len(chunk))
                self.wfile.write(chunk)
                self.wfile.write(b"\r\n")
            self.wfile.write(b"0\r\n\r\n")
        except (BrokenPipeError, ConnectionResetError):
            pass
        self.close_connection = True

    def serve_slow(self, name, size, rate):
        etag = '"dcm-%d"' % size
        rng = None
        if self.headers.get("Range"):
            try:
                rng = parse_range(self.headers.get("Range"), size)
            except (ValueError, TypeError):
                self.send_simple(
                    416,
                    b"",
                    {"Content-Range": "bytes */%d" % size, "ETag": etag},
                )
                return
        if rng is not None:
            start, end = rng
            self.send_response(206)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Accept-Ranges", "bytes")
            self.send_header("ETag", etag)
            self.send_header("Content-Range", "bytes %d-%d/%d" % (start, end, size))
            self.send_header("Content-Length", str(end - start + 1))
            self.end_headers()
        else:
            start, end = 0, size - 1
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Accept-Ranges", "bytes")
            self.send_header("ETag", etag)
            self.send_header("Content-Length", str(size))
            self.end_headers()
        if self.command == "HEAD":
            self.close_connection = True
            return
        total = end - start + 1
        t0 = time.monotonic()
        sent = 0
        step = 4096
        try:
            while sent < total:
                n = min(step, total - sent)
                self.wfile.write(content_slice(start + sent, start + sent + n - 1))
                self.wfile.flush()
                sent += n
                target = t0 + sent / float(rate)
                delay = target - time.monotonic()
                if delay > 0:
                    time.sleep(min(delay, 0.25))
        except (BrokenPipeError, ConnectionResetError):
            pass
        self.close_connection = True

    def serve_html(self):
        host = self.headers.get("Host") or "%s:%d" % self.server.server_address[:2]
        body = (
            "<!doctype html><html><head>"
            "<title>DCM &amp; Test Page</title>"
            "</head><body>"
            "<h1>Enlaces de prueba</h1>"
            '<a href="/file/uno.bin">Uno</a>'
            '<a href="rel/dos.zip">Dos relativo</a>'
            '<a href="/file/uno.bin">Duplicado</a>'
            '<a href="javascript:void(0)">No js</a>'
            '<a href="mailto:test@example.com">No mail</a>'
            '<a href="#top">Ancla</a>'
            '<img src="/img/pic.jpg" alt="Foto de prueba">'
            '<video src="/vid/clip.mp4"></video>'
            "<p>URL suelta: %s/ext/archivo.txt dentro del texto</p>"
            "</body></html>" % ("http://" + host)
        ).encode("utf-8")
        self.send_simple(200, body, {"Content-Type": "text/html; charset=utf-8"})


def serve(server):
    try:
        server.serve_forever(poll_interval=0.2)
    except Exception:
        pass


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--http-port", type=int, default=0)
    ap.add_argument("--https-port", type=int, default=0)
    ap.add_argument("--cert", default="")
    ap.add_argument("--key", default="")
    args = ap.parse_args()

    http_srv = ThreadingHTTPServer(("127.0.0.1", args.http_port), Handler)
    http_srv.daemon_threads = True
    https_srv = None
    threads = [threading.Thread(target=serve, args=(http_srv,), daemon=True)]
    threads[0].start()
    print("HTTP_PORT=%d" % http_srv.server_address[1], flush=True)

    if args.cert and args.key:
        https_srv = ThreadingHTTPServer(("127.0.0.1", args.https_port), Handler)
        https_srv.daemon_threads = True
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(certfile=args.cert, keyfile=args.key)
        https_srv.socket = ctx.wrap_socket(https_srv.socket, server_side=True)
        t2 = threading.Thread(target=serve, args=(https_srv,), daemon=True)
        t2.start()
        threads.append(t2)
        print("HTTPS_PORT=%d" % https_srv.server_address[1], flush=True)

    stop = threading.Event()

    def on_signal(signum, frame):
        stop.set()

    signal.signal(signal.SIGTERM, on_signal)
    signal.signal(signal.SIGINT, on_signal)
    while not stop.is_set():
        stop.wait(0.5)
    http_srv.shutdown()
    if https_srv is not None:
        https_srv.shutdown()


if __name__ == "__main__":
    main()
