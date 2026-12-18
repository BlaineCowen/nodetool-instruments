"""Continuum check for Physix Brass articulations.

Sweeps every articulation axis (via the Custom point) and several A->B blends in
11 steps on a dry solo-trumpet phrase, rendered headless with tools/render_brass,
and reports whether each axis's metric moves monotonically, without jumps, and
with the pitch staying locked.

  usage: python brass_sweep.py <render_brass binary> <work dir> [-v]
  needs: numpy, soundfile, librosa
"""
import os, subprocess, sys, numpy as np, soundfile as sf, librosa
from concurrent.futures import ThreadPoolExecutor
VERBOSE='-v' in sys.argv
R=sys.argv[1]; S=sys.argv[2]; os.makedirs(S+'/art', exist_ok=True)
HEAD = """len 3.2
param instrument 2
param breathPressure 0.84
param lipTension 0.58
param flareBright 0.82
param ensembleSpread 0.0
param attackSec 0.042
param releaseSec 0.16
param vibratoRate 5.6
param vibratoDepth 0.18
param slideGlideSec 0.015
param cuivreDrive 0.68
param roomMix 0.0
"""

head=HEAD
# held G4 -> overlapping C5 (slur point), released, then a second C5 later (tongue point)
PH="on 0.10 67 0.8\non 0.70 72 0.8\noff 0.75 67\noff 1.30 72\non 1.36 72 0.8\noff 2.0 72\n"
def render(tag, extra):
    p=f"{S}/art/sw_{tag}.txt"; open(p,'w').write(head+extra+PH)
    subprocess.run([R,p,p[:-4]+'.wav'],check=True)
    x,sr=sf.read(p[:-4]+'.wav'); return x.mean(1),sr
def metrics(x,sr):
    w=int(0.003*sr); lev=20*np.log10(np.sqrt(np.convolve(x**2,np.ones(w)/w,'same'))+1e-9)
    t=lambda a: int(a*sr)
    f0=librosa.yin(x,fmin=150,fmax=1400,sr=sr,frame_length=2048,hop_length=240); ft=np.arange(len(f0))*240/sr
    c=lambda a,b,ref: 1200*np.log2(f0[(ft>=a)&(ft<b)]/ref)
    lin=10**(lev[t(.1):t(.5)]/20); top=np.percentile(lin,98)
    above=np.where(lev[t(1.36):t(3.2)]>lev[t(1.36):t(2.0)].max()-30)[0]
    seg=x[t(0.35):t(0.65)]; env=np.abs(librosa.stft(seg,n_fft=4096)); fr=librosa.fft_frequencies(sr=sr,n_fft=4096)
    # 23 Hz flutter depth: AM spectrum of the 3 ms envelope
    e=10**(lev[t(.3):t(.65)]/20); am=np.abs(np.fft.rfft(e-e.mean())); af=np.fft.rfftfreq(len(e),1/sr)
    return dict(
      rise_ms=(np.argmax(lin>=.9*top)-np.argmax(lin>=.3*top))/sr*1000,   # 30-90%: the tongue's noise burst sits below 30%
      accent_dB=lev[t(.1):t(.35)].max()-np.median(lev[t(.5):t(.68)]),
      early_dB=np.median(lev[t(.12):t(.2)])-np.median(lev[t(.55):t(.68)]),
      slurdip_dB=lev[t(.69):t(.76)].min()-np.median(lev[t(.6):t(.68)]),
      pretongue_dB=lev[t(1.357)]-np.median(lev[t(1.15):t(1.25)]),
      len_ms=(above[-1]-above[0])/sr*1000 if len(above) else 0,
      start_c=np.median(c(.11,.16,392.0)),
      body_c=np.median(c(.45,.65,392.0)), body_sd=np.std(c(.45,.65,392.0)),
      slur_ms=(lambda cc: (np.argmax(cc>-90)*240/sr*1000) if (cc>-90).any() else np.nan)(c(.70,.9,523.25)),
      tail_c=(lambda cc: cc[np.argmax(np.abs(np.nan_to_num(cc)))] if len(cc) else 0.0)(np.where(lev[t(2.0):t(3.1)][::240][:len(c(2.0,3.1,523.25))]>lev[t(1.4):t(2.0)].max()-25, c(2.0,3.1,523.25)[:len(lev[t(2.0):t(3.1)][::240])], np.nan)),
      centroid=(env.sum(1)*fr).sum()/env.sum(),
      am23=am[(af>18)&(af<30)].max()/max(1e-9,e.mean())/len(e),
      level=np.median(lev[t(.45):t(.65)]), finite=float(np.isfinite(x).all()), peak=np.abs(x).max())
AX={'tongue':(0,1,['rise_ms','pretongue_dB']),'accent':(0,1,['accent_dB']),'sustain':(.25,1,['accent_dB']),
    'swell':(0,1,['early_dB']),'length':(0,1,['len_ms']),'legato':(0,1,['slurdip_dB']),'glide':(0,1,['slur_ms']),
    'scoop':(0,1,['start_c']),'bend':(-1,1,['tail_c']),'shake':(0,1,['body_sd']),'flutter':(0,1,['am23']),
    'growl':(0,1,['centroid']),'halfValve':(0,1,['body_c','level']),'vibrato':(0,2,['body_sd'])}
PITCH_AXES={'scoop','bend','shake','halfValve','vibrato','glide','legato','length'}  # no pitch-lock check (pitch is the point, or the window is silent)
def job(args):
    ax,v,base=args
    x,sr=render(f"{ax}_{v:.2f}", f"param artA 18\nparam artB 18\n{base}param art_{ax} {v}\n"); return metrics(x,sr)
# Known, deliberate step: legato 0 is polyphonic (new voice per note), any legato > 0 slurs
# on one bore. The first step of the legato axis (and of blends into Legato) is exempt.
BOUNDARY_FIRST_STEP={'axis legato','blend Sustain->Legato','blend Marcato->Legato'}
MAX_STEP_RATIO=8.0
# A step this small is never a jump, however small the median step is (an axis with a dead zone,
# like tongue below 0.5 for pretongue_dB, has a near-zero median).
MIN_JUMP={'pretongue_dB':2.0,'slurdip_dB':2.0,'accent_dB':2.0,'early_dB':2.0}
def check(name, vals, keys, pitchcheck=True):
    ok=True; msgs=[]
    for k in keys:
        a=np.array([m[k] for m in vals]); d=np.diff(a)
        dm=d[1:] if name in BOUNDARY_FIRST_STEP else d   # direction and size exclude the boundary step
        sgn=np.sign(np.nansum(dm)); bad=(np.sign(d)==-sgn)&(np.abs(d)>0.15*np.nanmax(np.abs(dm)))
        jump=np.nanmax(np.abs(d))/max(1e-9,np.nanmedian(np.abs(d[np.abs(d)>0])) if (np.abs(d)>0).any() else 1)
        dd=np.abs(d[1:]) if name in BOUNDARY_FIRST_STEP else np.abs(d)
        nz=dd[dd>1e-9]
        jump=(nz.max()/np.median(nz)) if nz.size else 1.0
        small=nz.size and nz.max()<MIN_JUMP.get(k,0.0)
        if name in BOUNDARY_FIRST_STEP: bad[0]=False
        msgs.append(f"{k}: {a[0]:.3g}->{a[-1]:.3g}" + (" NONMONO@"+str(list(np.where(bad)[0])) if bad.any() else "") + (f" maxstep/median={jump:.1f}") + (f" (max step {nz.max():.2g} < {MIN_JUMP[k]}, not a jump)" if small and jump>MAX_STEP_RATIO else "") + (" JUMP" if jump>MAX_STEP_RATIO and not small else ""))
        ok&=not bad.any() and (jump<=MAX_STEP_RATIO or small)
    fin=all(m['finite']==1 and m['peak']<1.0 for m in vals)
    lock=[m['body_c'] for m in vals]
    if pitchcheck and max(abs(c) for c in lock)>40: msgs.append(f"PITCH OFF {min(lock):.0f}..{max(lock):.0f}c"); ok=False
    if not fin: msgs.append("NONFINITE/CLIP"); ok=False
    print(f"{'OK ' if ok else 'BAD'} {name:26s} "+' | '.join(msgs))
    if not ok or VERBOSE:
        for k in keys: print("      ", k, ' '.join(f"{m[k]:.3g}" for m in vals))
with ThreadPoolExecutor(8) as ex:
    for ax,(lo,hi,keys) in AX.items():
        base = "param art_accent 0.6\n" if ax=='sustain' else ("param art_legato 1\n" if ax=='glide' else "")
        vals=list(ex.map(job,[(ax,v,base) for v in np.linspace(lo,hi,11)]))
        check('axis '+ax, vals, keys, ax not in PITCH_AXES)
    names=["Sustain","Legato","Portamento","Soft Attack","Detache","Marcato","Sforzando","Fortepiano","Swell","Staccato","Staccatissimo","Scoop","Fall","Doit","Shake","Flutter","Growl","Half Valve"]
    pairs=[(0,9,['len_ms']),(1,9,['len_ms']),(6,7,['accent_dB']),(12,13,['tail_c']),(14,15,['am23']),(3,10,['rise_ms']),(8,6,['accent_dB']),(17,16,['body_c']),(0,1,['slurdip_dB']),(5,1,['slurdip_dB'])]
    def pjob(a):
        A,B,v=a; x,sr=render(f"p{A}_{B}_{v:.2f}",f"param artA {A}\nparam artB {B}\nparam artBlend {v}\n"); return metrics(x,sr)
    for A,B,keys in pairs:
        vals=list(ex.map(pjob,[(A,B,v) for v in np.linspace(0,1,11)]))
        check(f"blend {names[A]}->{names[B]}", vals, keys, False)
