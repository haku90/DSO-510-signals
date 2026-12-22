"""Frequency sweep of tools/studio.py against a simulated scope with an RC filter on its input."""
import math
import os
import random
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import dsoproto  # noqa: E402
import studio  # noqa: E402


class FakeScope:
    """Answers GEN / SCOPE / FRAMES / STOP; frames show the generator sine through a filter, 8-bit, noisy, clipped."""

    def __init__(self, gain):
        self.gain, self.f, self.amp, self.t, self.v, self.rng = gain, 1000, 2.0, 12, 6, random.Random(1)
        self.commands = []

    def command(self, data, timeout=0):
        self.commands.append(data.split(b"\n")[0])
        w = data.split()
        if w[0] == b"GEN":
            self.f, self.amp = int(w[3]), int(w[4]) / 10
        elif w[0] == b"SCOPE":
            self.t, self.v = int(w[1]), int(w[2])
        return True, "OK", None

    def frame(self, after_s=0, want=None, timeout=0):
        tdiv = studio.TDIV_NS[self.t] * 1e-9
        rate = int(min(48e6, 30 / tdiv))
        vdiv = studio.VDIV_MV[self.v] / 1000
        a = self.amp / 2 * self.gain(self.f)
        ph = self.rng.random() * 6.28
        codes = bytes(max(0, min(255, round(128 + a * math.sin(2 * math.pi * self.f * i / rate + ph) / (vdiv / 25) + self.rng.gauss(0, 0.7))))
                      for i in range(1200))
        m = dsoproto.Meta(rate, studio.VDIV_MV[self.v], 0, 0, 128, 0)
        return dsoproto.Frame(m, codes)


def rc_lowpass(fc):
    return lambda f: 1 / math.sqrt(1 + (f / fc) ** 2)


class TestSweep(unittest.TestCase):
    def run_sweep(self, gain, f1=20, f2=50000, n=40, amp_dv=20):
        sc, sw = FakeScope(gain), studio.Sweep()
        sw.start(sc, f1, f2, n, amp_dv, 0)
        sw_thread_wait(sw)
        st = sw.snapshot()
        self.assertIsNone(st["error"])
        return st["points"], sc

    def test_lowpass_corner(self):
        pts, sc = self.run_sweep(rc_lowpass(1000))
        for p in pts:                                   # every point within 0.5 dB, down to -34 dB
            want = 20 * math.log10(rc_lowpass(1000)(p["f"]))
            self.assertLess(abs(p["db"] - want), 0.5, p)
            self.assertFalse(p["clipped"])
        self.assertIn(b"STOP", sc.commands[-1])

    def test_ranging_follows_the_level(self):
        pts, sc = self.run_sweep(lambda f: 2.5 if f < 1000 else 0.05)    # gain above 1 would clip, then a deep dip
        for p in pts:
            self.assertLess(abs(p["db"] - 20 * math.log10(2.5 if p["f"] < 1000 else 0.05)), 0.6, p)

    def test_fit(self):
        rate, f = 100000, 1234
        s = [100 + 37 * math.sin(2 * math.pi * f * i / rate + 1) for i in range(3000)]
        self.assertAlmostEqual(studio.fit_sine(s, rate, f), 37, places=3)

    def test_timebase(self):
        for f in (1, 7, 100, 999, 50000):
            t = studio.pick_tdiv(f)
            self.assertGreaterEqual(40 * studio.TDIV_NS[t] * 1e-9, min(8 / f, 40 * studio.TDIV_NS[-1] * 1e-9))


def sw_thread_wait(sw):
    import time
    for _ in range(600):
        if not sw.snapshot()["running"]:
            return
        time.sleep(0.05)


if __name__ == "__main__":
    unittest.main()
