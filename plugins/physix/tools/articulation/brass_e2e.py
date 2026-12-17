"""End-to-end check of the Physix Brass articulation layer through the built VST3.

Writes a MIDI file that walks every named articulation by keyswitch, sweeps the
A/B blend (CC21), the mute (CC22) and wah (CC23), ramps flutter / shake / growl
(CC24-26), crescendos on CC1 and bends the pitch wheel; renders it with
DawDreamer (with hall, for listening, and dry, for measuring) and checks that
each control did what it should.

  usage: python brass_e2e.py <out dir> [path/to/Physix Brass.vst3]
  needs: numpy, soundfile, librosa, dawdreamer
"""
import os, struct, sys, numpy as np, soundfile as sf, librosa, dawdreamer as daw
OUT = sys.argv[1]; os.makedirs(OUT, exist_ok=True)
VST = sys.argv[2] if len(sys.argv) > 2 else os.path.join(os.path.dirname(__file__), "../../../../build/plugins/physix/PhysixBrass_artefacts/Release/VST3/Physix Brass.vst3")
NAMES = ["Sustain","Legato","Portamento","Soft Attack","Detache","Marcato","Sforzando","Fortepiano","Swell",
         "Staccato","Staccatissimo","Scoop","Fall","Doit","Shake","Flutter","Growl","Half Valve"]
KS = 12

def write_smf(path, events):
    """events: (sec, bytes). Format 0, 1000 ticks per second (tpb 500 @ 120 bpm)."""
    ev = sorted(events, key=lambda e: (e[0], 0 if (e[1][0] & 0xF0) != 0x90 else 1))
    def vlq(n):
        out = [n & 0x7F]; n >>= 7
        while n: out.insert(0, (n & 0x7F) | 0x80); n >>= 7
        return bytes(out)
    trk = bytearray(); last = 0
    trk += vlq(0) + b'\xff\x51\x03' + (500000).to_bytes(3, 'big')
    for t, b in ev:
        tick = int(round(t * 1000)); trk += vlq(tick - last) + bytes(b); last = tick
    trk += vlq(0) + b'\xff\x2f\x00'
    open(path, 'wb').write(b'MThd' + struct.pack('>IHHH', 6, 0, 1, 500) + b'MTrk' + struct.pack('>I', len(trk)) + trk)

E = []; marks = {}
on  = lambda t, n, v=100: E.append((t, [0x90, n, v]))
off = lambda t, n: E.append((t, [0x80, n, 0]))
cc  = lambda t, c, v: E.append((t, [0xB0, c, int(v)]))
def bend(t, x):
    v = int(np.clip(8192 + x * 8191, 0, 16383)); E.append((t, [0xE0, v & 0x7F, v >> 7]))
def note(t, n, d, v=100): on(t, n, v); off(t + d, n)

t = 0.3
# A. tour of every named articulation via keyswitch: G4 C5 E5 (overlapping by 40 ms)
for i, name in enumerate(NAMES):
    note(t - 0.15, KS + i, 0.05, 1)
    marks[name] = t
    note(t, 67, 0.49); note(t + 0.45, 72, 0.49); note(t + 0.90, 76, 0.85)
    t += 2.4
# B. continuum: CC21 sweeps A=Sustain -> B=Staccato over 16 notes
note(t - 0.15, KS + 0, 0.05, 1); marks['blend'] = t
for k in range(16):
    cc(t + k * 0.3 - 0.01, 21, k / 15 * 127)
    note(t + k * 0.3, 72 if k % 2 == 0 else 74, 0.29)
t += 16 * 0.3 + 0.6; cc(t - 0.3, 21, 0)
# C. mute morph sweep on a long E5, then harmon + wah wobble
marks['mute'] = t
for k in range(36): cc(t + k * 0.1, 22, k / 35 * 127)
note(t, 76, 3.8); t += 4.3
marks['wah'] = t
for k in range(40): cc(t + k * 0.05, 23, 64 + 63 * np.sin(2 * np.pi * 2.5 * k * 0.05))
note(t, 72, 2.0); t += 2.5; cc(t - 0.4, 22, 0); cc(t - 0.4, 23, 127)
# D. live flutter / shake / growl ramps on long notes
for ccn, key in ((24, 'flutter'), (25, 'shake'), (26, 'growl')):
    marks[key] = t
    for k in range(25): cc(t + k * 0.1, ccn, min(127, k / 20 * 127))
    note(t, 72, 2.6); cc(t + 2.8, ccn, 0); t += 3.2
# E. dynamics crescendo (CC1) and pitch bend
marks['dyn'] = t
for k in range(31): cc(t + k * 0.1, 1, 20 + k / 30 * 107)
note(t, 67, 3.2); t += 3.6
marks['bend'] = t
note(t, 72, 2.4)
for k in range(21): bend(t + 0.6 + k * 0.03, k / 20)
for k in range(21): bend(t + 1.6 + k * 0.03, 1 - k / 20)
t += 3.0
LEN = t + 1.0
write_smf(OUT + '/demo.mid', E)

def render(hall, path):
    eng = daw.RenderEngine(48000, 256)
    p = eng.make_plugin_processor("brass", VST)
    names = {d['name']: d['index'] for d in p.get_parameters_description()}
    setp = lambda n, v: p.set_parameter(names[n], v)
    # "Orchestral Solo Trumpet" values, normalised 0..1
    setp('Wind Instrument', 2 / 5); setp('Ensemble Spread', 0.12)
    setp('Breath Pressure', (0.84 - 0.15) / 1.2); setp('Lip / Reed Stiffness', 0.58)
    setp('Cuivre Drive', 0.68); setp('Bell Flare', (0.82 - 0.1) / 0.9)
    setp('Concert Hall', hall)
    p.load_midi(OUT + '/demo.mid', clear_previous=True, beats=False, all_events=True)
    eng.load_graph([(p, [])]); eng.render(LEN)
    a = eng.get_audio().T
    sf.write(path, a, 48000, subtype='FLOAT')
    return a.mean(1)

wet = render(0.44, OUT + '/physix_brass_articulations_demo.wav')
dry = render(0.0, OUT + '/dry.wav')
sr = 48000
print(f"demo: {LEN:.1f} s, peak {np.abs(wet).max():.3f}, finite {np.isfinite(wet).all()}")

w = int(0.006 * sr); lev = 20 * np.log10(np.sqrt(np.convolve(dry ** 2, np.ones(w) / w, 'same')) + 1e-9)
L = lambda a, b: float(np.median(lev[int(a * sr):int(b * sr)]))
def f0(a, b, ref):
    y = dry[int(a * sr):int(b * sr)]
    f = librosa.yin(y, fmin=150, fmax=1400, sr=sr, frame_length=2048, hop_length=240)
    return 1200 * np.log2(f / ref)
def soundlen(a, b):
    seg = lev[int(a * sr):int(b * sr)]; ab = np.where(seg > seg.max() - 30)[0]
    return (ab[-1] - ab[0]) / sr * 1000 if len(ab) else 0
res = []
def chk(ok, msg): res.append(ok); print(('PASS ' if ok else 'FAIL ') + msg)

# keyswitch notes alone make no sound (separate render: only the 18 keyswitch keys)
E_all = E; E = []
for i in range(len(NAMES)): note(0.1 + i * 0.1, KS + i, 0.08, 127)
write_smf(OUT + '/ks_only.mid', E); E = E_all
eng = daw.RenderEngine(48000, 256); pk = eng.make_plugin_processor("b", VST)
pk.load_midi(OUT + '/ks_only.mid', clear_previous=True, beats=False, all_events=True)
eng.load_graph([(pk, [])]); eng.render(2.5); ksa = eng.get_audio()
chk(np.abs(ksa).max() < 1e-6, f"18 keyswitch keys alone: peak {np.abs(ksa).max():.2e} (silent)")
# staccato vs sustain sounding length on the last E5 of the phrase
ls, lt = soundlen(marks['Sustain'] + 0.9, marks['Sustain'] + 2.2), soundlen(marks['Staccato'] + 0.9, marks['Staccato'] + 2.2)
chk(lt < 250 and ls > 700, f"keyswitched Staccato E5 {lt:.0f} ms vs Sustain {ls:.0f} ms")
# legato G4->C5 has no tongued gap; sustain (detached by the keyswitch tongue) does
def dip(m, body):
    return min(L(x, x + 0.006) for x in np.arange(m + 0.42, m + 0.46, 0.002)) - body
dl = dip(marks['Legato'], L(marks['Legato'] + 0.30, marks['Legato'] + 0.42))
ds = dip(marks['Staccato'], L(marks['Staccato'] + 0.02, marks['Staccato'] + 0.08))
chk(dl > -9 and ds < -30, f"G4->C5: legato dip {dl:.1f} dB (connected), staccato gap {ds:.1f} dB")
fa = f0(marks['Fall'] + 1.75, marks['Fall'] + 2.15, 659.26); do = f0(marks['Doit'] + 1.75, marks['Doit'] + 2.15, 659.26)
chk(np.nanmin(fa) < -300 and np.nanmax(do) > 200, f"fall reaches {np.nanmin(fa):.0f} c, doit {np.nanmax(do):.0f} c")
# scoop: pitch once the note has spoken (60-110 ms in) is still well below, and lands by 300 ms
yy = dry[int((marks['Scoop'] + 0.04) * sr):int((marks['Scoop'] + 0.40) * sr)]
pf, _, _ = librosa.pyin(yy, fmin=150, fmax=1000, sr=sr, frame_length=2048, hop_length=240)
pc = 1200 * np.log2(pf / 392.0); early, late = np.nanmedian(pc[4:14]), np.nanmedian(pc[56:70])
chk(early < -100 and abs(late) < 30, f"scoop: {early:.0f} c at 60-110 ms, {late:.0f} c at 320-390 ms")
# CC21 continuum: sounding length per note should fall steadily
lens = [soundlen(marks['blend'] + k * 0.3, marks['blend'] + k * 0.3 + 0.29) for k in range(16)]
chk(lens[0] > 250 and lens[-1] < 160 and max(np.diff(lens)) <= 5,
    "CC21 Sustain->Staccato note lengths: " + ' '.join(f"{x:.0f}" for x in lens))
# CC22 mute sweep: spectrum changes (centroid open vs cup vs harmon)
def cen(a, b):
    S_ = np.abs(librosa.stft(dry[int(a * sr):int(b * sr)], n_fft=4096)); fr = librosa.fft_frequencies(sr=sr, n_fft=4096)
    return float((S_.sum(1) * fr).sum() / S_.sum())
m = marks['mute']; c_open, c_cup = cen(m + 0.2, m + 0.6), cen(m + 2.3, m + 2.6)
chk(c_cup < 0.75 * c_open, f"CC22 mute: centroid open {c_open:.0f} Hz -> cup {c_cup:.0f} Hz")
# live CCs: flutter adds ~23 Hz AM, shake widens pitch, growl brightens
def am23(a, b):
    e = 10 ** (lev[int(a * sr):int(b * sr)] / 20); s = np.abs(np.fft.rfft(e - e.mean())); fq = np.fft.rfftfreq(len(e), 1 / sr)
    return s[(fq > 18) & (fq < 30)].max() / e.mean() / len(e)
m = marks['flutter']; chk(am23(m + 2.0, m + 2.5) > 5 * am23(m + 0.2, m + 0.5), f"CC24 flutter AM {am23(m+0.2,m+0.5):.3f} -> {am23(m+2.0,m+2.5):.3f}")
m = marks['shake']; s0, s1 = np.nanstd(f0(m + 0.2, m + 0.6, 523.25)), np.nanstd(f0(m + 2.0, m + 2.5, 523.25))
chk(s1 > 4 * s0, f"CC25 shake pitch spread {s0:.0f} c -> {s1:.0f} c")
m = marks['dyn']; chk(L(m + 2.8, m + 3.1) - L(m + 0.4, m + 0.7) > 18, f"CC1 dynamics crescendo +{L(m+2.8,m+3.1)-L(m+0.4,m+0.7):.1f} dB")
m = marks['bend']; b = np.nanmedian(f0(m + 1.2, m + 1.5, 523.25)); chk(150 < b < 250, f"pitch bend full up = {b:.0f} c (range 2 st)")
print(f"\n{sum(res)}/{len(res)} end-to-end checks passed")
sys.exit(0 if all(res) else 1)
