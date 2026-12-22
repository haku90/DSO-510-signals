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


# ---------- web server ----------
def make_handler(link):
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
