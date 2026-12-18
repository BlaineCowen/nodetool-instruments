#!/usr/bin/env python3
"""Score the Physix trumpet's held-note timbre against measured target spectra.

Targets: per-note harmonic profiles measured from a sampled orchestral trumpet (VSL via
Kontakt, held 3 s notes C4..C6, CC1 30 = soft layer, CC1 127 = loud layer). Only the
measured numbers are stored (trumpet_timbre_targets.json); the audio is not part of this repo.

  # once, from a folder of sus_0NN_ccCCC.wav captures:
  trumpet_timbre.py extract <dir>
  # score the current engine (builds tools/render_brass.cpp):
  trumpet_timbre.py score [--notes 60,64,...] [--keep DIR] [-v]

Per note and layer it reports:
  harm   mean |dB error| of harmonics 1..12 (each relative to the strongest harmonic,
         floored at -50 dB so inaudible partials do not dominate)
  hnr3k  harmonic-to-noise ratio above 3 kHz (positive = harmonics above the noise)
  cent   spectral centroid in multiples of f0
  lvl    loud-minus-soft level difference (dB), compared with the target's
"""
import json, os, subprocess, sys, tempfile
import numpy as np, soundfile as sf

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
TARGETS = os.path.join(HERE, "trumpet_timbre_targets.json")
NH = 12
FLOOR = -50.0
LAYERS = {"soft": (30, 0.30), "loud": (127, 1.00)}   # name: (target CC1, Physix velocity)


def measure(x, sr, note, t0=1.0, t1=2.5):
    if x.ndim > 1:
        x = x.mean(1)
    seg = x[int(t0 * sr):int(t1 * sr)]
    rms = 20 * np.log10(np.sqrt(np.mean(seg ** 2)) + 1e-12)
    S = np.abs(np.fft.rfft(seg * np.hanning(len(seg))))
    f = np.fft.rfftfreq(len(seg), 1 / sr)
    f0n = 440 * 2 ** ((note - 69) / 12)
    band = (f > f0n * 0.94) & (f < f0n * 1.06)
    f0 = float(f[band][np.argmax(S[band])])
    P = S ** 2
    harm = np.zeros_like(P, bool)
    hs = []
    for k in range(1, 60):
        fk = k * f0
        if fk > 10000:
            break
        # wide enough for vibrato (0.14 semitone moves harmonic k by ~0.8% of k*f0)
        m = np.abs(f - fk) < max(8.0, 0.04 * f0, 0.012 * fk)
        harm |= m
        hs.append(P[m].sum())
    lim = f < 10000
    hi = lim & (f > 3000)
    hs = 10 * np.log10(np.array(hs) + 1e-20)
    hs = hs - hs.max()
    h = np.full(NH, FLOOR)
    h[:min(NH, len(hs))] = np.maximum(hs[:NH], FLOOR)
    return dict(rms=float(rms), f0=f0, h=h.tolist(),
                hnr3k=float(10 * np.log10(P[harm & hi].sum() / (P[~harm & hi].sum() + 1e-20))),
                cent=float((f[lim] * P[lim]).sum() / P[lim].sum() / f0))


def extract(d):
    out = {}
    for name, (cc, _) in LAYERS.items():
        for n in range(60, 85):
            p = os.path.join(d, f"sus_{n:03d}_cc{cc:03d}.wav")
            if os.path.exists(p):
                x, sr = sf.read(p)
                out.setdefault(name, {})[str(n)] = measure(x, sr, n)
    json.dump(out, open(TARGETS, "w"), indent=1)
    print("wrote", TARGETS, {k: len(v) for k, v in out.items()})


def build_renderer(tmp):
    exe = os.path.join(tmp, "render_brass")
    subprocess.run(["clang++", "-std=c++20", "-O2", "-o", exe,
                    os.path.join(TOOLS, "render_brass.cpp")], check=True)
    return exe


def render(exe, tmp, note, vel, extra):
    s = os.path.join(tmp, f"s_{note}_{vel}.txt")
    w = os.path.join(tmp, f"trumpet_{note}_{vel}.wav")
    with open(s, "w") as fh:
        fh.write("sr 48000\nlen 3.0\nparam instrument 2\nparam ensembleSpread 0\nparam roomMix 0\n")
        for k, v in extra:
            fh.write(f"param {k} {v}\n")
        fh.write(f"on 0.1 {note} {vel}\noff 2.8 {note}\n")
    subprocess.run([exe, s, w], check=True, capture_output=True)
    x, sr = sf.read(w)
    return x, sr


def score(argv):
    notes = list(range(60, 85, 2))
    keep = None
    verbose = "-v" in argv
    extra = []
    i = 0
    while i < len(argv):
        if argv[i] == "--notes":
            notes = [int(v) for v in argv[i + 1].split(",")]; i += 1
        elif argv[i] == "--keep":
            keep = argv[i + 1]; os.makedirs(keep, exist_ok=True); i += 1
        elif argv[i] == "--param":
            k, v = argv[i + 1].split("="); extra.append((k, v)); i += 1
        i += 1
    tgt = json.load(open(TARGETS))
    tmp = keep or tempfile.mkdtemp()
    exe = build_renderer(tmp)
    tot = {"harm": [], "hnr": [], "cent": [], "lvl": []}
    print(f"{'note':>4} {'layer':5} {'harm':>5} {'hnr3k sim/tgt':>14} {'cent sim/tgt':>13}  h1..h8 sim | tgt")
    for n in notes:
        lv = {}
        for name, (_, vel) in LAYERS.items():
            t = tgt[name][str(n)]
            x, sr = render(exe, tmp, n, vel, extra)
            m = measure(x, sr, n)
            lv[name] = (m["rms"], t["rms"])
            if abs(1200 * np.log2(m["f0"] / t["f0"])) > 50:
                print(f"{n:4d} {name:5} PITCH {m['f0']:.1f} vs {t['f0']:.1f}")
            e = float(np.mean(np.abs(np.array(m["h"]) - np.array(t["h"]))))
            tot["harm"].append(e)
            tot["hnr"].append(m["hnr3k"] - t["hnr3k"])
            tot["cent"].append(m["cent"] / t["cent"])
            print(f"{n:4d} {name:5} {e:5.1f} {m['hnr3k']:6.1f}/{t['hnr3k']:6.1f} {m['cent']:5.2f}/{t['cent']:5.2f}  "
                  + " ".join(f"{v:4.0f}" for v in m["h"][:8]) + " | "
                  + " ".join(f"{v:4.0f}" for v in t["h"][:8]))
        sim_d = lv["loud"][0] - lv["soft"][0]
        tgt_d = lv["loud"][1] - lv["soft"][1]
        tot["lvl"].append(sim_d - tgt_d)
        if verbose:
            print(f"     loud-soft level sim {sim_d:5.1f} dB  tgt {tgt_d:5.1f} dB")
    print(f"\nSUMMARY harm_err={np.mean(tot['harm']):.2f} dB  "
          f"hnr3k_err={np.mean(tot['hnr']):+.1f} dB (mean sim-tgt)  "
          f"centroid_ratio={np.exp(np.mean(np.log(tot['cent']))):.2f}  "
          f"loud-soft_err={np.mean(tot['lvl']):+.1f} dB")


if __name__ == "__main__":
    if len(sys.argv) > 2 and sys.argv[1] == "extract":
        extract(sys.argv[2])
    elif len(sys.argv) > 1 and sys.argv[1] == "score":
        score(sys.argv[2:])
    else:
        print(__doc__)
