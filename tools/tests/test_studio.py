"""tools/studio.py against the scope's real command code (fw/app/stream.c), built for the PC by `make -C tests`."""
import os
import subprocess
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import dsoproto  # noqa: E402
import studio  # noqa: E402

HOST = os.path.join(HERE, "..", "..", "tests", "build", "stream_host")
VEC = os.path.join(HERE, "..", "..", "tests", "vectors")


def run(data):
    p = subprocess.run([HOST], input=data, capture_output=True, timeout=20)
    return dsoproto.Decoder().feed(p.stdout), p.stderr.decode()


def cfg(**kw):
    c = {"on": 1, "sig": 10, "opt": 2, "line": 0, "level_dv": 25, "fault": 2, "text": "Hello studio",
         "call": "SP5ABC-9", "lat_e4": -123456, "lon_e4": 1799999, "rf_code": 0xABCDEF, "ir_code": 0x1234}
    c.update(kw)
    return c


@unittest.skipUnless(os.path.exists(HOST), "run make -C tests first")
class TestAgainstFirmware(unittest.TestCase):
    def test_block_matches_the_firmware(self):
        with open(os.path.join(VEC, "sigblock.bin"), "rb") as f:
            self.assertEqual(studio.pack_sig(cfg()), f.read())
        self.assertEqual(studio.unpack_sig(studio.pack_sig(cfg()))["call"], "SP5ABC-9 ")

    def test_sig(self):
        pk, log = run(studio.sig_cmd(cfg()))
        self.assertIsInstance(pk[-1], dsoproto.Ok)
        self.assertIn("sig_set on=1 sig=10 opt=2 line=0 level=25 fault=2 f0=[Hello studio    ] f1=[SP5ABC-9 ]", log)
        self.assertIn("lat=-123456 lon=1799999 rf=ABCDEF ir=1234", log)
        bad = bytearray(studio.sig_cmd(cfg()))
        bad[20] ^= 1
        pk, log = run(bytes(bad))
        self.assertIsInstance(pk[-1], dsoproto.Err)

    def test_wave(self):
        codes = [(i * 37) % 4096 for i in range(7920)]
        pk, log = run(studio.wave_cmd(codes, 250000))
        self.assertIsInstance(pk[-1], dsoproto.Ok)
        h = 0
        for v in codes:
            h = (h * 31 + v) & 0xFFFFFFFF
        self.assertIn("wave_end ok=1 n=7920 rate=250000 first=0 last=%d hash=%d" % (codes[-1], h), log)
        bad = bytearray(studio.wave_cmd(codes, 250000))
        bad[100] ^= 1                                               # one bit flipped on the way
        pk, log = run(bytes(bad))
        self.assertIsInstance(pk[-1], dsoproto.Err)
        self.assertIn("wave_end ok=0", log)

    def test_cut_off_upload_times_out(self):
        pk, log = run(studio.wave_cmd([1000] * 100, 1000)[:120])
        self.assertIn("timeout", [p.text for p in pk if isinstance(p, dsoproto.Err)])
        self.assertIn("wave_end ok=0", log)

    def test_gen_and_state(self):
        g = {"on": 1, "wave": 2, "freq_hz": 500, "amp_dv": 20, "offset_dv": 15, "duty": 50, "dc_dv": 7}
        pk, log = run(studio.gen_cmd(g) + b"STATE?\n" + studio.gen_cmd(dict(g, wave=9)))
        self.assertIn("gen_set 1 2 500 20 15 50 7", log)
        st = [p for p in pk if isinstance(p, dsoproto.State)]
        self.assertEqual(len(st), 1)
        s = studio.unpack_state(st[0].raw)
        self.assertEqual(s["sig"]["call"], "N0CALL-7 ")
        self.assertEqual(s["gen"]["duty"], 50)
        self.assertIsInstance(pk[-1], dsoproto.Err)                 # wave 9 does not exist

    def test_limits(self):
        with self.assertRaises(ValueError):
            studio.wave_cmd([0] * 7921, 1000)
        with self.assertRaises(ValueError):
            studio.wave_cmd([0] * 10, 2_000_000)

    def test_catalog(self):
        names = [s["name"] for s in studio.CATALOG["signals"]]
        self.assertEqual(names[10:], ["APRS", "RF remote", "GPS NMEA", "CTCSS", "Custom"])
        self.assertEqual(len(studio.CATALOG["signals"][13]["opts"]), 50)


if __name__ == "__main__":
    unittest.main()
