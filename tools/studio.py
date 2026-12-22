#!/usr/bin/env python3
"""DSO-510 Signal Studio: control the scope's generator from a browser on this computer.

    python3 tools/studio.py            then open http://127.0.0.1:8510
    python3 tools/studio.py --port /dev/cu.usbmodem0000000000012

Pick a signal and its settings, set the plain generator, or send a waveform of your own (preset, formula,
drawing or CSV). Needs pyserial. The page is served on this computer only (127.0.0.1).
Close tools/scope_live.py first: one program at a time can use the scope's serial port.
"""
import argparse
import json
import math
import os
import struct
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import dsoproto  # noqa: E402

CATALOG = json.load(open(os.path.join(HERE, "signals.json")))
BLOCK_LEN = CATALOG["block_len"]
WAVE_MAX = 7920                          # SIG_N_MAX in fw/core/signals.h
FS_MV = 3100                             # DAC code 4095
GEN_WAVES = ["Sine", "Square", "Triangle", "Sawtooth", "DC", "Half-wave", "Full-wave", "Exp rise", "Exp fall"]


# ---------- the signal block (fw/core/signals.c sig_pack / sig_unpack) ----------
def pack_sig(c):
    o = bytearray(BLOCK_LEN)
    o[0:4] = b"SIG2"
    o[4:10] = bytes([1 if c["on"] else 0, c["sig"], c["opt"], c["line"], c["level_dv"], c["fault"]])
    o[10:26] = c["text"].encode("ascii", "replace")[:16].ljust(16, b" ")
    o[26:35] = c["call"].upper().encode("ascii", "replace")[:9].ljust(9, b" ")
    struct.pack_into("<ii", o, 35, c["lat_e4"], c["lon_e4"])
    o[43:46] = (c["rf_code"] & 0xFFFFFF).to_bytes(3, "little")
    struct.pack_into("<H", o, 46, c["ir_code"] & 0xFFFF)
    struct.pack_into("<H", o, BLOCK_LEN - 2, dsoproto.crc16(bytes(o[:BLOCK_LEN - 2])))
    return bytes(o)


def unpack_sig(b):
    if len(b) < BLOCK_LEN or b[:4] != b"SIG2" or struct.unpack_from("<H", b, BLOCK_LEN - 2)[0] != dsoproto.crc16(b[:BLOCK_LEN - 2]):
        return None
    lat, lon = struct.unpack_from("<ii", b, 35)
    return {"on": b[4], "sig": b[5], "opt": b[6], "line": b[7], "level_dv": b[8], "fault": b[9],
            "text": b[10:26].decode("ascii", "replace"), "call": b[26:35].decode("ascii", "replace"),
            "lat_e4": lat, "lon_e4": lon, "rf_code": int.from_bytes(b[43:46], "little"),
            "ir_code": struct.unpack_from("<H", b, 46)[0]}


def unpack_state(raw):
    g = raw[BLOCK_LEN:]
    return {"sig": unpack_sig(raw[:BLOCK_LEN]),
            "gen": {"on": g[0], "wave": g[1], "duty": g[3], "amp_dv": g[4], "offset_dv": g[5], "dc_dv": g[6],
                    "freq_hz": struct.unpack_from("<I", g, 7)[0]},
            "custom_loaded": bool(g[11])}


def sig_cmd(c):
    return b"SIG\n" + pack_sig(c)


def gen_cmd(g):
    return b"GEN %d %d %d %d %d %d %d\n" % (1 if g["on"] else 0, g["wave"], g["freq_hz"], g["amp_dv"],
                                           g["offset_dv"], g["duty"], g["dc_dv"])


def wave_cmd(codes, rate):
    if not 2 <= len(codes) <= WAVE_MAX:
        raise ValueError("%d samples: 2..%d allowed" % (len(codes), WAVE_MAX))
    if not 1 <= rate <= 1_000_000:
        raise ValueError("rate %d S/s: 1..1000000 allowed" % rate)
    data = struct.pack("<%dH" % len(codes), *[min(4095, max(0, int(round(v)))) for v in codes])
    return b"WAVE %d %d\n" % (len(codes), rate) + data + struct.pack("<H", dsoproto.crc16(data))


# ---------- serial link ----------
class Link:
    """Sends one command at a time and waits for its OK / ERR."""

    def __init__(self, port=None):
        self.port_name = port
        self.ser = None
        self.dec = dsoproto.Decoder()
        self.info = {}
        self.lock = threading.Lock()

    def _open(self):
        if self.ser:
            return
        import serial
        from serial.tools import list_ports
        name = self.port_name
        if not name:
            for p in list_ports.comports():
                if p.vid == 0x2E3C and p.pid == 0x5720:
                    name = p.device
        if not name:
            raise IOError("scope not found: is it on, connected, and running the custom firmware?")
        self.ser = serial.Serial(name, 115200, timeout=0.05, write_timeout=5)
        self.dec = dsoproto.Decoder()
        self.ser.reset_input_buffer()

    def _close(self):
        try:
            if self.ser:
                self.ser.close()
        finally:
            self.ser = None

    def frame(self, after_s=0.15, want=None, timeout=4.0):
        """The first FRAME that starts after_s from now and whose meta passes want(meta). Frames must be on."""
        with self.lock:
            try:
                self._open()
                t0, end = time.monotonic(), time.monotonic() + timeout
                while time.monotonic() < end:
                    for pk in self.dec.feed(self.ser.read(16384)):
                        if isinstance(pk, dsoproto.Frame) and time.monotonic() - t0 >= after_s and (want is None or want(pk.meta)):
                            return pk
                return None
            except (IOError, OSError):
                self._close()
                return None

    def command(self, data, timeout=6.0):
        """Returns (ok, text, state_packet_or_None)."""
        with self.lock:
            try:
                self._open()
                self.ser.write(data)
                state, end = None, time.monotonic() + timeout
                while time.monotonic() < end:
                    for pk in self.dec.feed(self.ser.read(4096)):
                        if isinstance(pk, dsoproto.Info):
                            self.info = pk.fields
                        elif isinstance(pk, dsoproto.State):
                            state = pk.raw
                        elif isinstance(pk, dsoproto.Ok):
                            return True, pk.text, state
                        elif isinstance(pk, dsoproto.Err):
                            return False, pk.text, state
                self._close()
                return False, "no answer from the scope", None
            except (IOError, OSError) as e:
                self._close()
                return False, str(e), None


# ---------- filter response (frequency sweep) ----------
TDIV_NS = CATALOG["tdiv_ns"]
VDIV_MV = CATALOG["vdiv_mv"]


def fit_sine(samples, rate, f):
    """Least-squares fit of c + a cos + b sin at frequency f: returns the amplitude (half of peak-to-peak), in codes."""
    w = 2 * math.pi * f / rate
    s = [[0.0] * 3 for _ in range(3)]
    r = [0.0] * 3
    for i, y in enumerate(samples):
        v = (1.0, math.cos(w * i), math.sin(w * i))
        for p in range(3):
            r[p] += v[p] * y
            for q in range(3):
                s[p][q] += v[p] * v[q]
    for c in range(3):                                   # Gauss-Jordan, 3 x 3
        k = max(range(c, 3), key=lambda m: abs(s[m][c]))
        s[c], s[k], r[c], r[k] = s[k], s[c], r[k], r[c]
        if abs(s[c][c]) < 1e-12:
            return 0.0
        for m in range(3):
            if m != c:
                t = s[m][c] / s[c][c]
                s[m] = [a - t * b for a, b in zip(s[m], s[c])]
                r[m] -= t * r[c]
    return math.hypot(r[1] / s[1][1], r[2] / s[2][2])


def pick_tdiv(f):
    """Fastest timebase whose record (4 screens, 40 divisions) holds at least 8 periods of f."""
    for i, ns in enumerate(TDIV_NS):
        if 40 * ns * 1e-9 >= 8 / f:
            return i
    return len(TDIV_NS) - 1


def measure_point(link, f, amp_dv, dc, vdiv_start, log=None):
    """Generator sine at f, scope ranged until the trace fits: returns (vpp_volts, vdiv_index, clipped)."""
    ok, text, _ = link.command(b"GEN 1 0 %d %d 15 50 15\n" % (f, amp_dv))
    if not ok:
        raise IOError("GEN: " + text)
    t, v = pick_tdiv(f), vdiv_start
    for _ in range(6):
        ok, text, _ = link.command(b"SCOPE %d %d %d\n" % (t, v, dc))
        if not ok:
            raise IOError("SCOPE: " + text)
        fr = link.frame(want=lambda m: m.vdiv_mv == VDIV_MV[v])
        if fr is None:
            raise IOError("no frame from the scope at %d Hz" % f)
        codes = fr.samples
        clipped = min(codes) <= 2 or max(codes) >= 253
        a = fit_sine(codes, fr.meta.rate_hz, f)
        vpp = 2 * a * fr.meta.uv_per_code() / 1e6
        div_pp = 2 * a / 25.0                                     # 25 codes per division
        if log is not None:
            log.append((f, v, round(div_pp, 2), clipped))
        if clipped and v < len(VDIV_MV) - 1:
            v += 1
        elif div_pp < 2.5 and v > 0 and not clipped:
            want = vpp / 6.0 * 1000                                # about 6 divisions
            nv = max([i for i, mv in enumerate(VDIV_MV) if mv <= max(want, VDIV_MV[0])] or [0])
            if nv >= v:
                return vpp, v, clipped
            v = nv
        else:
            return vpp, v, clipped
    return vpp, v, clipped


class Sweep:
    """One sweep at a time, in a thread; the page polls its progress."""

    def __init__(self):
        self.lock = threading.Lock()
        self.state = {"running": False, "points": [], "error": None}

    def start(self, link, f1, f2, n, amp_dv, dc):
        with self.lock:
            if self.state["running"]:
                return False
            self.state = {"running": True, "points": [], "error": None, "total": n, "amp_vpp": amp_dv / 10}
        threading.Thread(target=self._run, args=(link, f1, f2, n, amp_dv, dc), daemon=True).start()
        return True

    def _run(self, link, f1, f2, n, amp_dv, dc):
        try:
            ok, text, _ = link.command(b"FRAMES\n")
            if not ok:
                raise IOError("FRAMES: " + text)
            v = max(i for i, mv in enumerate(VDIV_MV) if mv * 8 <= amp_dv * 100 * 1.6 or i == 0)
            freqs = sorted(set(max(1, min(50000, round(f1 * (f2 / f1) ** (k / max(1, n - 1))))) for k in range(n)))
            for f in freqs:
                with self.lock:
                    if not self.state["running"]:
                        break
                vpp, v, clipped = measure_point(link, f, amp_dv, dc, v)
                with self.lock:
                    self.state["points"].append({"f": f, "vpp": vpp, "clipped": clipped,
                                                 "db": 20 * math.log10(max(vpp, 1e-6) / (amp_dv / 10))})
        except (IOError, OSError) as e:
            with self.lock:
                self.state["error"] = str(e)
        finally:
            link.command(b"STOP\n", timeout=2)
            with self.lock:
                self.state["running"] = False

    def stop(self):
        with self.lock:
            self.state["running"] = False

    def snapshot(self):
        with self.lock:
            return json.loads(json.dumps(self.state))


# ---------- web server ----------
def make_handler(link, sweep=None):
    sweep = sweep or Sweep()
    page = open(os.path.join(HERE, "studio.html"), "rb").read()

    class H(BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def _json(self, obj, code=200):
            b = json.dumps(obj).encode()
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(b)))
            self.end_headers()
            self.wfile.write(b)

        def do_GET(self):
            if self.path == "/":
                self.send_response(200)
                self.send_header("Content-Type", "text/html; charset=utf-8")
                self.send_header("Content-Length", str(len(page)))
                self.end_headers()
                self.wfile.write(page)
            elif self.path == "/api/catalog":
                self._json(dict(CATALOG, gen_waves=GEN_WAVES, wave_max=WAVE_MAX, fs_mv=FS_MV))
            elif self.path == "/api/sweep":
                self._json(sweep.snapshot())
            elif self.path == "/api/state":
                ok, text, raw = link.command(b"STATE?\n", timeout=2)
                self._json({"ok": ok and raw is not None, "error": None if ok else text, "info": link.info,
                            "state": unpack_state(raw) if raw else None})
            else:
                self._json({"error": "not found"}, 404)

        def do_POST(self):
            if self.headers.get("Origin", "http://127.0.0.1").split("//")[-1].split(":")[0] not in ("127.0.0.1", "localhost"):
                return self._json({"error": "forbidden"}, 403)      # only this page may drive the scope
            try:
                body = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))) or b"{}")
                if self.path == "/api/sig":
                    data = sig_cmd(body)
                elif self.path == "/api/gen":
                    data = gen_cmd(body)
                elif self.path == "/api/wave":
                    data = wave_cmd(body["codes"], int(body["rate"]))
                elif self.path == "/api/sweep":
                    if body.get("stop"):
                        sweep.stop()
                        return self._json({"ok": True})
                    f1, f2, n = float(body["f1"]), float(body["f2"]), int(body["points"])
                    if not (1 <= f1 < f2 <= 50000 and 3 <= n <= 200):
                        raise ValueError("1 Hz <= start < stop <= 50 kHz, 3..200 points")
                    started = sweep.start(link, f1, f2, n, int(body.get("amp_dv", 20)), 1 if body.get("dc") else 0)
                    return self._json({"ok": started, "error": None if started else "a sweep is already running"})
                else:
                    return self._json({"error": "not found"}, 404)
            except (KeyError, ValueError, TypeError) as e:
                return self._json({"ok": False, "error": str(e)}, 400)
            ok, text, _ = link.command(data)
            self._json({"ok": ok, "error": None if ok else text})

    return H


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--port", help="serial port (default: find the scope by USB ID)")
    ap.add_argument("--http", type=int, default=8510, help="web page port (default 8510)")
    a = ap.parse_args()
    srv = ThreadingHTTPServer(("127.0.0.1", a.http), make_handler(Link(a.port)))
    print("DSO-510 Signal Studio: http://127.0.0.1:%d  (Ctrl-C to stop)" % a.http)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
