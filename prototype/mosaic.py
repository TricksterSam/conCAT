"""Offline prototype of concatenative "novel replacement".

usage: python mosaic.py CORPUS_DIR INPUT.wav OUTPUT.wav [--tone N] [--loudness N]
       [--brightness N] [--attack N] [--smoothness N] [--variety N] [--freshness N]

Analysis is mono, 48 kHz. Corpus grains are 2048 samples with hop 512 (4x
overlap). A unit is only re-picked on an input onset or when continuing the
current source run matches poorly; otherwise playback continues to the next
consecutive grain of the same file, which avoids the fixed-rate "chopped" feel.
"""
import argparse
import pathlib

import librosa
import numpy as np
import soundfile as sf

SR = 48000
N = 2048
HOP = N // 4
ATTACK = 960  # 20 ms
EXTS = {".wav", ".flac", ".aiff", ".aif", ".ogg", ".mp3"}
WIN = np.hanning(N + 1)[:-1].astype(np.float32)


def load_mono(path):
    y, _ = librosa.load(path, sr=SR, mono=True)
    return y.astype(np.float32)


def grain_features(g):
    """Feature vector for one grain: timbre(13) | loudness(1) | brightness(3) | attack(2)."""
    spec = np.abs(np.fft.rfft(g * WIN)) + 1e-9
    mel = librosa.feature.melspectrogram(S=spec[:, None] ** 2, sr=SR, n_mels=40)
    mfcc = librosa.feature.mfcc(S=librosa.power_to_db(mel), n_mfcc=13)[:, 0]
    freqs = np.fft.rfftfreq(N, 1 / SR)
    centroid = (freqs * spec).sum() / spec.sum()
    flat = np.exp(np.log(spec).mean()) / spec.mean()
    zcr = np.mean(np.abs(np.diff(np.signbit(g).astype(np.int8))))
    rms = 20 * np.log10(np.sqrt(np.mean(g ** 2)) + 1e-6)
    head = g[:ATTACK]
    tail_rms = np.sqrt(np.mean(g[ATTACK:] ** 2)) + 1e-6
    sharp = np.sqrt(np.mean(head ** 2)) / tail_rms
    peak_pos = np.argmax(np.abs(g)) / N
    return np.concatenate([mfcc, [rms], [np.log(centroid), flat, zcr], [np.log(sharp + 1e-3), peak_pos]])


GROUPS = {"timbre": slice(0, 13), "loud": slice(13, 14), "bright": slice(14, 17), "attack": slice(17, 19)}


def analyze(y, onset_aligned_starts=None):
    starts = np.arange(0, max(len(y) - N, 1), HOP)
    feats = np.array([grain_features(y[s:s + N]) for s in starts if s + N <= len(y)])
    return starts[: len(feats)], feats


class Corpus:
    def __init__(self, directory):
        self.audio, self.file_of, self.start_of, feats, self.onset = [], [], [], [], []
        files = sorted(p for p in pathlib.Path(directory).rglob("*") if p.suffix.lower() in EXTS)
        for fi, p in enumerate(files):
            y = load_mono(p)
            if len(y) < N:
                continue
            starts, f = analyze(y)
            onsets = librosa.onset.onset_detect(y=y, sr=SR, hop_length=HOP, units="samples", backtrack=True)
            on = np.zeros(len(starts), bool)
            for o in onsets:
                j = np.searchsorted(starts, o)
                # Onset grain starts at the refined onset sample, with the attack inside it.
                if j < len(starts):
                    on[j] = True
                    starts[j] = min(o, len(y) - N)
            self.audio.append(y)
            self.file_of += [len(self.audio) - 1] * len(starts)
            self.start_of += list(starts)
            feats.append(f)
            self.onset += list(on)
        self.feats = np.concatenate(feats)
        self.file_of = np.array(self.file_of)
        self.start_of = np.array(self.start_of)
        self.onset = np.array(self.onset)
        self.mean, self.std = self.feats.mean(0), self.feats.std(0) + 1e-6
        self.z = (self.feats - self.mean) / self.std
        # next[i] = index of the consecutive grain in the same file, or -1
        self.next = np.full(len(self.z), -1)
        for i in range(len(self.z) - 1):
            if self.file_of[i] == self.file_of[i + 1] and not self.onset[i + 1]:
                self.next[i] = i + 1

    def grain(self, i):
        y, s = self.audio[self.file_of[i]], self.start_of[i]
        return y[s:s + N]


def cost(corpus, zq, w, idx=None):
    z = corpus.z if idx is None else corpus.z[idx]
    return (((z - zq) * w) ** 2).sum(-1)


def mosaic(corpus, x, weights, continuity=0.5, repeat_penalty=1.0, k=3, seed=0):
    rng = np.random.default_rng(seed)
    w = np.ones(corpus.z.shape[1], np.float32)
    for name, sl in GROUPS.items():
        w[sl] = weights[name]
    starts, qf = analyze(x)
    zq = (qf - corpus.mean) / corpus.std

    # Fast onset flags from the input at hop resolution.
    env = librosa.onset.onset_strength(y=x, sr=SR, hop_length=HOP, n_fft=N)
    onset_frames = set(librosa.onset.onset_detect(onset_envelope=env, sr=SR, hop_length=HOP, backtrack=False))

    out = np.zeros(len(x) + 2 * N, np.float32)
    norm = np.zeros_like(out)
    cur, recent = -1, []
    for f, s in enumerate(starts):
        is_onset = f in onset_frames
        pool = None
        if is_onset:
            pool = np.flatnonzero(corpus.onset)
            if len(pool) == 0:
                pool = None
        best_cost = None
        nxt = corpus.next[cur] if cur >= 0 else -1
        if not is_onset and nxt >= 0:
            c_next = cost(corpus, zq[f], w, np.array([nxt]))[0]
            c = cost(corpus, zq[f], w)
            best_cost = c.min()
            if c_next <= best_cost * (1 + continuity) + 1.0 * continuity:
                cur = int(nxt)
                recent = (recent + [cur])[-16:]
                _place(out, norm, corpus, cur, s, x, is_onset, False)
                continue
        c = cost(corpus, zq[f], w) if pool is None else None
        if pool is not None:
            cp = cost(corpus, zq[f], w, pool)
            cand, cc = pool, cp
        else:
            cand, cc = np.arange(len(c)), c
        cc = cc + repeat_penalty * np.isin(cand, recent)
        top = np.argsort(cc)[:k]
        cur = int(cand[rng.choice(top)] if k > 1 else cand[top[0]])
        recent = (recent + [cur])[-16:]
        _place(out, norm, corpus, cur, s, x, is_onset, True)
    norm[norm < 1e-3] = 1.0
    return (out / norm)[: len(x)]


def _place(out, norm, corpus, i, s, x, is_onset, hard_start):
    g = corpus.grain(i).copy()
    want = np.sqrt(np.mean(x[s:s + N] ** 2)) + 1e-9
    have = np.sqrt(np.mean(g ** 2)) + 1e-9
    g *= min(want / have, 8.0)  # follow input loudness
    win = WIN.copy()
    if is_onset and hard_start:
        win[: N // 2] = 1.0  # unsmeared attack
        win[:48] = np.linspace(0, 1, 48)  # 1 ms fade-in
    out[s:s + N] += g * win
    norm[s:s + N] += WIN  # normalize by the Hann sum so overlap stays unity


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("corpus")
    ap.add_argument("input")
    ap.add_argument("output")
    # Same controls, ranges and defaults as core/include/replacer/MatchParams.hpp
    ap.add_argument("--tone", type=float, default=1.0, help="0-3: match timbre (spectral shape)")
    ap.add_argument("--loudness", type=float, default=1.0, help="0-3: match level")
    ap.add_argument("--brightness", type=float, default=1.0, help="0-3: match high-frequency content/noisiness")
    ap.add_argument("--attack", type=float, default=1.0, help="0-3: match start-of-sound sharpness")
    ap.add_argument("--smoothness", type=float, default=0.5, help="0-2: higher keeps the same source longer")
    ap.add_argument("--variety", type=float, default=0.3, help="0-1: higher picks among more close matches")
    ap.add_argument("--freshness", type=float, default=1.0, help="0-3: higher avoids recently used sounds")
    a = ap.parse_args()
    wt = {"timbre": a.tone, "loud": a.loudness, "bright": a.brightness, "attack": a.attack}
    corpus = Corpus(a.corpus)
    print(f"{len(corpus.z)} grains, {corpus.onset.sum()} onset grains")
    k = 1 + int(a.variety * 7 + 0.5)
    y = mosaic(corpus, load_mono(a.input), wt, continuity=a.smoothness, repeat_penalty=a.freshness, k=k)
    y /= max(np.abs(y).max(), 1e-6) / 0.9
    sf.write(a.output, y, SR, subtype="PCM_24")


if __name__ == "__main__":
    main()
