"""Checks the light "d" tongue (Tongue d <-> t / CC28 below 0) on the solo trumpet, trombone or horn.

Renders a tongued two-octave C major scale (eighths at 100 bpm, note-off 30 ms before the
next note, CC1 crescendo 40 -> 127, Velocity -> Dynamics 0) and ten repeated G4s with
render_brass at Tongue +1, 0, -0.5 and -1, then checks:

  - dips: the median dip under the neighbouring notes gets shallower from +1 to -1, and the
    lightest "d" stays a dip (-4 .. -12 dB), not a stop and not nothing;
  - click: the burst above 3 kHz at a "d" note change stays near the steady tone (a hissing
    leak once made the softest attack click louder than a "t");
  - pitch: scale notes on the same-bore "d" path sit within 10 cents from 150 ms on, vibrato
    included. The horn is measured as one player: its preset is a detuned section, which one
    pitch cannot describe (its plain tongued scale already reads 24 cents that way).

  usage: python tongue_d_check.py <render_brass binary> <out dir> [trumpet|trombone|horn]
  needs: numpy, soundfile, scipy
"""
import os, subprocess, sys
import numpy as np, soundfile as sf
from scipy.signal import butter, sosfilt

RB, OUT = sys.argv[1], sys.argv[2]
INST = sys.argv[3] if len(sys.argv) > 3 else "trumpet"
os.makedirs(OUT, exist_ok=True)
# Each instrument's preset (BrassSynth.h kBrassPresets) and a two-octave major scale in its range.
PRESETS = {
    "trumpet":  ("instrument 2", "breathPressure 0.84", "lipTension 0.58", "flareBright 0.82", "ensembleSpread 0.12",
                 "attackSec 0.042", "releaseSec 0.16", "vibratoDepth 0.08", "slideGlideSec 0.015", "cuivreDrive 0.68"),
    "trombone": ("instrument 3", "breathPressure 0.80", "lipTension 0.46", "flareBright 0.66", "ensembleSpread 0.20",
                 "attackSec 0.068", "releaseSec 0.24", "vibratoDepth 0.15", "slideGlideSec 0.125", "cuivreDrive 0.62"),
    "horn":     ("instrument 1", "breathPressure 0.74", "lipTension 0.44", "flareBright 0.52", "ensembleSpread 0.78",
                 "attackSec 0.110", "releaseSec 0.32", "vibratoDepth 0.14", "slideGlideSec 0.030", "cuivreDrive 0.46"),
}
SCALES = {
    "trumpet":  [60, 62, 64, 65, 67, 69, 71, 72, 74, 76, 77, 79, 81, 83, 84],   # C4-C6
    "trombone": [46, 48, 50, 51, 53, 55, 57, 58, 60, 62, 63, 65, 67, 69, 70],   # Bb2-Bb4
    "horn":     [53, 55, 57, 58, 60, 62, 64, 65, 67, 69, 70, 72, 74, 76, 77],   # F3-F5
}
HEAD = "sr 48000\n" + "".join(f"param {p}\n" for p in PRESETS[INST]) + "param roomMix 0.3\nparam artA 0\nparam artB 0\nparam velToDynamics 0\n"
SCALE = SCALES[INST]
ONS = [0.1 + 0.3 * i for i in range(15)]


def script(path, hard, notes, extra=""):
    lines = [HEAD + extra + f"param attackHardness {hard}", f"len {0.3 * len(notes) + 1.0:.2f}"]
    for i, n in enumerate(notes):
        t = ONS[i]
        lines += [f"on {t:.2f} {n} .8", f"off {t + (1.4 if i == len(notes) - 1 else 0.27):.2f} {n}"]
        lines.append(f"cc {max(0.0, t - 0.05):.2f} 1 {int(40 + 87 * i / max(1, len(notes) - 1))}")
    open(path, "w").write("\n".join(lines) + "\n")


def render(name, hard, notes, extra=""):
    txt, wav = f"{OUT}/{name}.txt", f"{OUT}/{name}.wav"
    script(txt, hard, notes, extra)
    subprocess.run([RB, txt, wav], check=True, stdout=subprocess.DEVNULL)
    x, sr = sf.read(wav)
    return (x.mean(1) if x.ndim > 1 else x), sr


def env_db(x, sr, win):
    w, hop = int(win * sr), int(0.001 * sr)
    return 20 * np.log10(np.array([np.sqrt((x[i:i + w] ** 2).mean()) + 1e-12 for i in range(0, len(x) - w, hop)]))


def dips(x, sr, n):
    db = env_db(x, sr, 0.005); t = np.arange(len(db)) * 0.001; out = []
    for k in range(1, n):
        o = ONS[k]
        a = np.median(db[(t > o - 0.15) & (t < o - 0.08)]); b = np.median(db[(t > o + 0.12) & (t < o + 0.2)])
        m = (t > o - 0.08) & (t < o + 0.12)
        out.append((db[m] - (a + (b - a) * (t[m] - (o - 0.115)) / 0.275)).min())
    return np.array(out)


def bursts(x, sr, n):
    hp = sosfilt(butter(4, 3000, btype="high", fs=sr, output="sos"), x)
    e = env_db(hp, sr, 0.001); out = []
    for k in range(1, n):
        o = ONS[k]; st = np.median(e[int((o + 0.12) * 1000):int((o + 0.2) * 1000)])
        seg = 10 ** (e[int((o - 0.02) * 1000):int((o + 0.04) * 1000)] / 10)   # the change itself, not the last note's end
        out.append(10 * np.log10(np.convolve(seg, np.ones(3) / 3, "valid").max()) - st)
    return np.array(out)


def cents(x, sr):
    out = []
    for k, m in enumerate(SCALE):
        ref = 440 * 2 ** ((m - 69) / 12); seg = x[int((ONS[k] + 0.15) * sr):int((ONS[k] + 0.26) * sr)]
        X = np.abs(np.fft.rfft(seg * np.hanning(len(seg)), 1 << 18)); fr = np.fft.rfftfreq(1 << 18, 1 / sr)
        w = (fr > ref * 0.9) & (fr < ref * 1.1)
        out.append(1200 * np.log2(fr[w][np.argmax(X[w])] / ref))
    return np.array(out)


ok = True
def check(cond, msg):
    global ok
    print(("PASS " if cond else "FAIL ") + msg); ok &= bool(cond)

med = {}
for h in [1, 0, -0.5, -1]:
    xs, sr = render(f"scale_{h}", h, SCALE)
    med[h] = np.median(dips(xs, sr, 15))
    print(f"tongue {h:+.1f}: scale dip median {med[h]:6.1f} dB")
    if h == -1:
        xr, sr = render("repeats_-1", h, [SCALE[4]] * 10)
        b = np.median(bursts(xr, sr, 10)); bs = np.median(bursts(xs, sr, 15))
        xt, sr = render("tune_-1", h, SCALE, "param ensembleSpread 0.12\n" if INST == "horn" else "")
        c = cents(xt, sr)
check(med[1] <= med[0] + 1.0 and med[0] < med[-0.5] < med[-1], "dips get shallower from t to d: " + ", ".join(f"{k:+}: {v:.1f}" for k, v in med.items()))
check(-12.0 <= med[-1] <= -4.0, f"lightest d is a dip, not a stop: median {med[-1]:.1f} dB (want -12 .. -4)")
check(b <= 4.0 and bs <= 2.0, f"no click on the lightest d: burst over 3 kHz repeats {b:+.1f}, scale {bs:+.1f} dB over steady (want <= +4 / +2)")
check(np.abs(c).max() <= 10.0, f"same-bore notes in tune from 150 ms: worst {np.abs(c).max():.0f} cents")
print(f"tongue d check ({INST}): " + ("ALL PASSED" if ok else "FAILED"))
sys.exit(0 if ok else 1)
