"""Runs the phone app against the real firmware logic, without the board.
    make && python tools/simulate.py      then open http://localhost:8080
Sensor input: http://localhost:8080/sim?line=G%20-0.7%200.7%200   (see sim.cpp)
"""
import subprocess, sys, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlparse
sys.path.insert(0, str(Path(__file__).parent))
from build_web import page

sim = subprocess.Popen([Path(__file__).parent.parent / "build/sim"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, encoding="utf-8")
lock, last = threading.Lock(), time.time()
def ask(line):
    sim.stdin.write(line.replace("\n", " ") + "\n"); sim.stdin.flush()
    return sim.stdout.readline().strip()
def catch_up():
    global last
    now = time.time(); ms = int((now - last) * 1000); last = now
    if ms > 0: ask(f"T {ms}")

class H(BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def send(self, code, body, kind="application/json"):
        body = body.encode(); self.send_response(code)
        self.send_header("Content-Type", kind); self.send_header("Content-Length", str(len(body))); self.end_headers()
        self.wfile.write(body)
    def handle_api(self, method, body=""):
        u = urlparse(self.path)
        if u.path == "/": return self.send(200, page(), "text/html; charset=utf-8")
        if u.path == "/api/wifi": return self.send(200, '{"ssid":"","ip":""}')
        if u.path == "/api/update": return self.send(200, '{"version":"simulator","latest":"","state":"idle","progress":0,"error":""}')
        with lock:
            catch_up()
            if u.path == "/sim": return self.send(200, ask(parse_qs(u.query)["line"][0]))
            code, _, out = ask(f"{method} {u.path} {body}").partition(" ")
        self.send(int(code), out)
    def do_GET(self): self.handle_api("GET")
    def do_POST(self):
        self.handle_api("POST", self.rfile.read(int(self.headers.get("Content-Length", 0))).decode())
ThreadingHTTPServer(("127.0.0.1", 8080), H).serve_forever()
