"""Generates a synthetic corpus and input, then runs the prototype end to end."""
import pathlib
import subprocess
import sys
import tempfile

import numpy as np
import soundfile as sf

SR = 48000
rng = np.random.default_rng(1)
t = np.arange(SR) / SR


def burst(f, decay):
    return np.sin(2 * np.pi * f * t) * np.exp(-t * decay)


with tempfile.TemporaryDirectory() as d:
    d = pathlib.Path(d)
    (d / "corpus/sub").mkdir(parents=True)
    sf.write(d / "corpus/low.wav", burst(110, 4) * 0.8, SR)
    sf.write(d / "corpus/sub/high.wav", burst(2500, 8) * 0.8, SR)
    sf.write(d / "corpus/sub/noise.wav", rng.normal(0, 0.2, SR * 2) * np.exp(-np.arange(SR * 2) / SR * 3), SR)
    x = np.concatenate([burst(300, 6), burst(900, 10), burst(200, 3)]) * 0.7
    sf.write(d / "in.wav", x, SR)
    out = d / "out.wav"
    here = pathlib.Path(__file__).parent
    subprocess.run([sys.executable, here / "mosaic.py", d / "corpus", d / "in.wav", out], check=True)
    y, sr = sf.read(out)
    assert sr == SR and len(y) == len(x), (len(y), len(x))
    assert np.isfinite(y).all() and np.abs(y).max() > 0.1
    print("prototype smoke test passed")
