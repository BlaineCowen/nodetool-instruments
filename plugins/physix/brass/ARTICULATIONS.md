# Physix Brass: articulation continuum

Every articulation is a point in one continuous space of playing gestures. Named
articulations are fixed points in that space, so a blend between any two of them is itself
a valid articulation, and the **Custom** articulation exposes every axis as a knob.

The vector is latched when a note starts, the way a player decides how to begin a note.
Mute, wah, dynamics, expression, pitch bend, and the CC offsets for shake, flutter, growl
and half valve act live.

Code: `src/dsp/Articulation.h` (axes, named points, mutes), `src/dsp/WebsterHornBore.h`
(per-note gestures in the physics), `src/dsp/BrassSynth.h` (legato voice handling,
keyswitches, CCs, mute filter).

## Axes

All axes act on the physical model rather than on a sample crossfade: breath-pressure
envelopes, a tongue valve in front of the lips, lip tension against a fixed bore, retargeting
the bore length, and lip/breath modulation. "Tongue and lips" below describes the two
mechanisms that make the attacks and the bends.

| Axis | Range | What it does |
| --- | --- | --- |
| Tongue | 0 .. **0.5** .. 1 | Below 0.5 there is no tongue: a breath ("h") attack, up to 2.5x slower than the Attack knob. Above 0.5 the tongue valve articulates: the breath is already on behind a closed tongue, which lets go ("d" near 0.6, a full seal from 0.75, a faster release toward "t" at 1). The same tongue stops the previous note and short notes. At 0.5 the valve is bypassed. |
| Accent | **0** .. 1 | Onset pressure overshoot: up to +80 % breath, decaying to the sustain level. |
| Sustain Lvl | 0.25 .. **1** | Level the accent decays to. Low values give fortepiano. |
| Swell | **0** .. 1 | Crescendo from soft over about 1 s. |
| Shortness | **0** .. 1 | How soon the tongue seals after the note ends: at 1 at once (the note stops in about 25 ms), toward 0 only after the breath has died away. In the staccato range the note also ends on its own after 0.05·s^-3 s (Staccato 0.12 s, Staccatissimo 0.06 s). Below about 0.3 that gate is longer than any held note. |
| Legato | **0** .. 1 | **Not continuous at 0.** At exactly 0 the instrument is polyphonic: every note gets its own voice, so chords and overlapping notes both sound. Any value above 0 makes overlapping notes a monophonic line: a note played while exactly one other is held slurs on the same bore. From there up, less and less of the note's tongue is left in the change (tongue above 0.5 only): the whole stop near 0, none at 1, where only the valve travel dips the sound (-3 dB measured). Releasing the top note slurs back to the held one. In the Brass Ensemble a slur never crosses a section split (MIDI 50 / 64). |
| Slur Glide | **0** .. 1 | Slur pitch path: from a 6 ms lip-slur jump with overshoot (min(100, 25·interval) cents decaying in 5 ms, plus a 15 cent settle over 35 ms) to a 250 ms portamento. |
| Scoop | **0** .. 1 | Starts up to 3 semitones below with slack lips, held about 50 ms while the note speaks, and tightens into the slot over 30 to 90 ms. Up to about 0.9 semitone is the lips alone on a fixed bore; a deeper scoop also starts on half-pressed valves. On clarinet and flute the bore is retuned. |
| Fall/Doit | -1 .. **0** .. 1 | Release gesture: a fall of up to an octave or a doit of up to 7 semitones, over up to 0.7 s, with the breath fading. The lips let go (or pinch) first and pull the pitch as far as the slot allows (1.4 semitones down, 2 up); beyond that the bore slides on half-pressed valves. The next note of the line cuts it off. |
| Shake | **0** .. 1 | Lip trill toward the next partial: up to 3 semitones at 6 to 9 Hz. It fades in over 150 ms, and small values act as a wide vibrato. |
| Flutter | **0** .. 1 | Flutter-tongue: the air is interrupted about 23 times a second, slightly irregular, with noise at each closure. |
| Growl | **0** .. 1 | Audio-rate (~88 Hz) roughness and noise on the breath. |
| Half Valve | **0** .. 1 | A lossy, darker bore: lower bell reflection and cutoff, more air noise, 35 cents flat and quieter. |
| Vibrato Amt | 0 .. **1** .. 2 | Multiplies the vibrato depth knob. |

The neutral point (bold) reproduces the original engine sample for sample;
`tools/brass_regress.sh` checks this against upstream `7d122b6`.

## Tongue and lips

Two mechanisms replace what used to be painted onto the breath envelope and the pitch.

**Tongue valve** (`TongueValve` in `AeroacousticExciters.h`). The air path is lungs -> tongue
-> mouth cavity -> lips. The breath envelope is now the pressure behind the tongue. Flow
through the tongue aperture is Bernoulli flow in the same units as the lip flow,
`uT = aT · sgn(pS − pM) · sqrt|pS − pM|`; the cavity is a small compliance filled by that flow
and drained by the flow the lips actually draw, `C · dpM/dt = uT − uLip`; and `pM` is what the
lips see. The cavity is solved implicitly each sample (a closed-form quadratic), so it is
stable at any sample rate. The aperture follows the tongue position `c` as
`aT = 0.2 · ((1 − c)/c)²`: `c = 0` is an infinitely wide passage (`pM = pS` exactly, the valve
is skipped, and the engine is the upstream engine), `c = 0.5` passes about what the lips do,
`c = 1` is sealed. The tongue travels at constant speed between positions.

- A tongued attack is not a faster ramp: the breath starts at its pre-pressure behind a closed
  tongue and the tongue opens. The pressure reaches the lips as a step, and they start from
  stopped air. A tongued note also starts on its own pitch (the portamento glide fades out as
  the tongue closes further).
- A note is stopped by the tongue sealing: the cavity drains through the lips and the note
  ends by itself, in about 25 ms. A re-struck note closes (4 ms), stays closed (up to 12 ms),
  and opens. If the previous note of the line is still sounding on another voice, the new
  note waits that long too, so a hard-tongued note can speak up to about 16 ms after its MIDI
  note-on.
- The release has two parts. The seal breaks at the commanded speed (table below) until the
  passage is about as wide as the lips'; then the tongue drifts clear of the air stream over
  up to 20 ms.
- The consonant noise is turbulence of the jet through the aperture (flow × jet velocity),
  band-limited to 1.5 kHz. It exists only while the tongue is part open with pressure across
  it, which is mostly that drift. Its level (`TongueValve::kTurbGain`) is a compromise and is
  not settled: see Measurements and Known limits.

Tongue axis above 0.5, with x = 2·(tongue − 0.5):

| | x -> 0 | 0.5 (Sustain 0.75) | 1 |
| --- | --- | --- | --- |
| Closure at the attack, sqrt(min(1, 2x)) | 0 (open) | 1 (sealed) | 1 |
| Breath waiting behind it, min(1, 2x) | 0 (ramps as usual) | all of it | all of it |
| Seal break time, 4 ms · 0.1^x (full travel; the drift clear is 20 ms at most) | 4 ms | 1.3 ms | 0.4 ms |
| Closed time before a re-strike, 12 ms · x | 0 | 6 ms | 12 ms |
| Upstream's timed 18 ms noise burst on brass, 1 − min(1, 2x) | as upstream | none | none |

The cavity size and the tongue speeds are fitted to recordings, in the model's normalised
units; they are not anatomical values.

Clarinet and flute: their reed and jet models don't expose a flow, so their cavity drains
through a fixed aperture, and they can't take the pressure step (the reed slams shut, the
flute lands in another register). Their tongued attack is still a breath ramp, up to 2.6x
faster for a hard tongue, with upstream's timed noise burst scaled by 2 · tongue, both as
before (a struck clarinet and flute note at Sustain measures the same as before). The valve
does their stops and re-strikes. Their slurs did change: the timed breath dip and noise burst
are gone, so a Legato clarinet slur no longer dips about 10 dB in its first 30 ms.

**Lips against a fixed bore.** `LipReedExciter::process` takes a `lipBend` ratio that detunes
only the lip resonance; the bore length and its phase compensation stay on the note. Measured
on the model (steady notes): lips 4 semitones slack pull the pitch 1.3 semitones flat on Eb4
and 1.7 on D5, darker by about 10 %; at 6 semitones the note chokes. Pinched lips pull up to
2 semitones sharp. The pull is compressive, so as the lips tighten back the last part of the
pitch arrives quickly: the note snaps into the slot. Scoops, falls and doits use this (see the
axes table). The intonation tracker is frozen while the lips are off the note.

Still on the bore (the whole instrument is retuned): the pitch wheel, shake, the slur's
overshoot, and half valve. This bore's resonances are only at multiples of the played note,
so there is no neighbouring partial for a lip trill to flip to.

**Valve travel in a slur.** For 14 ms the valves part-block the tube (up to 32 % of the wave
at mid travel). This replaces the timed breath dip a slur used to have.

## Named articulations and keyswitches

The keyswitches are MIDI 0 to 18 (C-1 to F#0, with middle C = C4). That is below every
playable note, since the ensemble's trombones go down to about MIDI 39. They select
articulation A and make no sound.

| Key | Articulation |
| --- | --- |
| C-1 (0) | Sustain |
| C#-1 (1) | Legato |
| D-1 (2) | Portamento |
| D#-1 (3) | Soft Attack |
| E-1 (4) | Detache |
| F-1 (5) | Marcato |
| F#-1 (6) | Sforzando |
| G-1 (7) | Fortepiano |
| G#-1 (8) | Swell |
| A-1 (9) | Staccato |
| A#-1 (10) | Staccatissimo |
| B-1 (11) | Scoop |
| C0 (12) | Fall |
| C#0 (13) | Doit |
| D0 (14) | Shake |
| D#0 (15) | Flutter |
| E0 (16) | Growl |
| F0 (17) | Half Valve |
| F#0 (18) | Custom |

## Morphing

- **A/B Blend:** the parameter or CC21 places the note between articulations A and B.
- **Velocity -> Blend:** from 0 to 1, this lets velocity choose the blend. For example, with A = Sustain and B = Sforzando, harder notes get more accent.
- **Last touched wins:** a keyswitch or CC overrides the matching parameter until that parameter is moved again.

## MIDI map

| Control | Function |
| --- | --- |
| CC1 / CC2 | Dynamics: breath pressure (timbre) plus loudness. CC 100 is unity, CC 20 is -19 dB and CC 0 is -24 dB. Until the first CC1/CC2 arrives the dynamics are unity, so a part with no CC1 sounds as before. |
| CC11 | Expression (gain) |
| CC21 | A/B blend |
| CC22 | Mute morph: open, straight, cup, harmon |
| CC23 | Wah: plunger or harmon-stem hand, from closed to open |
| CC24 / 25 / 26 / 27 | Flutter, Shake, Growl, Half Valve (added to the note's own value) |
| CC28 | Attack hardness: 0 softest ("da"), 64 as played, 127 hardest ("ta"). Overrides the Attack Hardness slider until the slider moves or CC121 arrives |
| CC64 | Sustain pedal (unchanged) |
| Pitch wheel | ±Pitch Bend Range semitones (default 2) |
| CC121 | Reset all controllers: dynamics, expression, blend/mute/wah/attack overrides, flutter/shake/growl/half valve and bend |

### Velocity, dynamics and attack

By default velocity does both jobs: it sets the blowing pressure (dynamics), and the articulation sets the tongue. Three controls split them, as other libraries do (SWAM and Sample Modeling: a CC sets dynamics and velocity the attack; VSL Synchron VelXF: a CC sets dynamics, velocity the attack and marcato):

- **Velocity -> Dynamics** (default 1). At 0 every note blows at a fixed mf and CC1/CC2 alone set the dynamics. Use this with a breath controller (it sends CC2) or a mod-wheel crescendo.
- **Velocity -> Attack** (default 0). At 1 velocity sets the tongue: soft "da" at velocity 0 to hard "ta" at 127, whatever the dynamics.
- **Tongue d <-> t** (parameter `attackHardness`, -1..1, default 0, also CC28). Shifts the tongue harder ("t", up to 1.0) or softer for every note. It reads "as played" at 0, "d 0.50" or "t 0.50" either side.

In the editor the three sit in the articulation strip under VELOCITY & TONGUE ("Vel -> dynamics", "Vel -> attack", "Tongue d <-> t"). The **Breath controller** button sets Vel -> dynamics to 0 in one click (lit while it is 0) and back to 1; it is the setup for a breath controller (CC2) or a CC1 crescendo. The preset menu's selection is now saved with the state, so a reopened project shows the preset it was built on.

Softer is a lighter tongue (every instrument), a "d", never a breath attack with no tongue: a tongued articulation (tongue above 0.56) moves toward 0.56, by softness s = (tongue as played - tongue asked) / 0.5. Articulations at 0.56 or below are not softened further.

"t" and "d" differ in more than the release. The "t" seals, pressure builds behind the tongue and the lips stop, so a new note starts from stopped air. A "d" only brushes the air stream: the closure is incomplete, there is no dwell and the lips keep buzzing. On the trumpet, trombone and horn (not the ensemble, the clarinet or the flute), a softened note therefore carries on on the SAME bore (`WebsterHornBore::tongueTo`) when it comes within 80 ms of the previous note's release (no key held), or while the previous note's key is still the only one held (keys overlap when playing connected on a keyboard). Not for a chord (notes within 40 ms). With:

- closure 1 - 0.45 sqrt(s), which leaves a leak through the tongue (`TongueValve::touch`, which also opens back up a tongue that was stopping the old note);
- dwell 12 ms x x0 (1 - s) x k, release 4 ms x 0.1^(x0 (1 - s)), close 4 ms x (1 + s) x k, where x0 = 2 (tongue as played - 0.5) and k scales by tube length against the trumpet's (trumpet 1, trombone 1.9, horn 2.6): a longer tube answers a touch more slowly, and at k = 1 the trombone's and horn's -0.5 dipped no deeper than their -1;
- the slur's pitch kick and settle scaled by 1 - closure^2, and the valve transit;
- jet noise through the gap scaled by (1 - s)^2: a "d" touches with a broader part of the tongue, so the air through the leak is slower and hardly hisses. At full noise the leak hissed for the whole touch, 4-14 dB above the steady tone over 3 kHz and louder than a "t"; this was the click heard on the softest attack. Now the burst on a "d" note change is at or under the steady tone (repeated G4: +3 dB, which is the 1 ms window's own ripple, against +6.5 dB for a "t");
- a repeated note keeps its pitch: no kick, no settle, no valve transit;
- the new note's human variation drawn afresh, as on any note (its vibrato waits again); on the trombone and horn the vibrato restarts from none, as their noteOn does (carried through, a trombone "d" scale read 11-22 cents either way).

With overlapping keys (each released 60 ms after the next is pressed), the scale dips: trumpet -6..-15 dB at -0.5 and -4..-8 dB at -1, trombone -5..-12 and -2..-8 dB. Before, each key was its own voice in every mode, so the old note sounded on under the new one (-1..-3 dB, no articulation). At Tongue 0 and above that is still so (polyphonic, as upstream): play connected "t" notes detached, or use Legato.

Measured with `render_brass` (Sustain, Velocity -> Dynamics 0, hall 0.3, CC1 rising 40 to 127, eighths at 100 bpm), dip under the neighbouring notes' level in a 5 ms RMS window, per note:

| Attack Hardness | +1 | 0 | -0.5 | -1 |
| --- | --- | --- | --- | --- |
| Scale C4-C6, note-off 30 ms before the next note | -12..-22 dB, 39-45 ms under -10 dB | -11..-23 dB, 27-36 ms | -7..-13 dB, 0-6 ms | -6..-10 dB, 0 ms |
| Same scale, 100 ms gaps (cold bore, no same-bore path) | -16..-22 dB | -15..-22 dB | -15..-25 dB | -7..-13 dB |
| Repeated G4 | -13..-18 dB | -12..-21 dB | -4..-7 dB | -2..-4 dB |
| Single G4 from silence: 10-90 % rise, consonant above 4 kHz | 15 ms, -6 dB | 18 ms, -9 dB | 82 ms, -16 dB | 125 ms, -24 dB |

Real players: tongued repeats -17 to -20 dB, slurs -3 dB (FINDINGS.md). Through the VST3 with CC28 and no hall, the same scale dips -49 dB (CC28 64), -9 dB (32) and -6 dB (0). Notes land within 6 cents from 90 ms on. At 100 ms gaps, -1's light stop leaves the previous note's tail under the next one, hence its shallower dip.

The intonation loop now also resumes on a slur once less than 2 cents of the measured kick and settle is left (`kSlurAdaptCents`). Before, it waited until the settle had decayed completely, about 330 ms, so quick slurred notes kept the bore's untuned estimate and sat 10-18 cents flat above G5. Trumpet, trombone and horn. A Legato two-octave scale (no vibrato, one player), worst note 150-260 ms after the change: trombone Bb2-Bb4 44 -> 9 cents, horn F3-F5 21 -> 1 cent. Clarinet, flute and ensemble slurs are unchanged.

Trombone and horn, `tongue_d_check.py` (preset settings, 30 ms gaps), median dip at Tongue +1 / 0 / -0.5 / -1: trombone -19.8 / -18.1 / -9.1 / -6.5 dB, horn (the preset's 3-player section) -17.5 / -16.6 / -10.0 / -5.6 dB. Burst over 3 kHz on the lightest "d": trombone repeats +2.3 dB, horn 0 dB (before they took the same-bore path: +16 and +10 dB). Same-bore notes in tune within 6 / 4 cents, vibrato included (the horn measured as one player).

With all three at their defaults the output is bit-identical to the build before they existed.

## Measurements

Solo trumpet, dry, rendered with `tools/render_brass.cpp`. "Before" is the build before the
tongue valve and lip gestures. The real clip is a tongued Bb scale (Eb4 to C5, about 0.15 s a
note, room sound included) that starts with a scoop and ends on a grace note slurred into a
long D5; the model plays the same phrase with the Sustain point.

Tongued onsets (median of 6):

| | Real | Before | Now |
| --- | --- | --- | --- |
| Rise from -20 dB to -3 dB of the note | 12.6 ms | 21.7 ms | 17.2 ms |
| Sound after MIDI note-on | | about 20 ms | 0.5 ms (11 ms if it first stops the previous note) |
| Level 3 ms before the onset, against the note before | -24.6 dB | -20.8 dB | -38.3 dB |
| Pitch 20 ms in | -12 cents | -19 cents | -12 cents |
| Half-level lag of h2 .. h6 behind the fundamental (ms) | 3.8 / 6.1 / 6.5 / 11.9 / 13.6 | 4.5 / 8.8 / 17.6 / 8.0 / 8.8 | 4.5 / 8.4 / 13.5 / unstable / 9.5 |
| Energy above 5 kHz in the first 12 ms | -31 dB | -22 dB | -25 dB |
| Energy between the harmonics in the first 12 ms | -14 dB | -21 dB | -18 dB |

What these say. The onset is faster than before but still slower than the real one. The gap
before a tongued note is too deep: the real note falls about 0.5 dB a millisecond and is cut
at -25 dB, the model falls about 1.2 dB a millisecond to near silence. The onset has less
noise between the harmonics than the real one and more above 5 kHz, so the noise is the wrong
colour, not only the wrong level: raising `kTurbGain` closes the first gap and widens the
second (at 8: -13 dB and -19 dB). The real clip has room sound in it, which accounts for an
unknown part of both differences. The h5 lag is not measurable now (the noise moves the
half-level point; it reads from -16 to 8 ms, negative on the three lowest notes). The model's h4 is still twice as late as
the real one.

Onset timing in a line is uneven: a note that follows a gap sounds 0.6 ms after its MIDI
note-on, a note that first has to stop the one before it sounds about 11 ms after. In the
phrase above three of the six notes are of each kind.

Repeated C5 (Sustain): at 125 ms a note the gap is -31 dB (before: -15 dB); at 85 ms a note
-33 dB (before: -13 dB). The note is within 3 dB of full level 22 to 24 ms after note-on
(before: 24 to 28 ms), so a repeated note does not speak much sooner than it did. The jet
noise comes 2 to 4 ms after note-on and the tone starts about 8 ms later, after a dip: the
"t" and the note are further apart than in a real attack.

Scoop (scoop 0.7 on the first note, Eb4): the real note starts about 200 cents flat, holds
that for 40 ms, is on pitch by 90 ms, and covers its last 110 cents in about 20 ms. Before:
150 cents flat, a straight glide of the whole instrument over 170 ms. Now: 130 to 160 cents
flat, on pitch by 125 ms, the last 60 cents in 16 ms. The named Scoop on Bb4 starts 220 cents
flat. The low register pulls less than the 2.1 semitones the axis asks for. The scoop is
longer than this one real example (a fast passage note) because the e2e check expects it to
still be 100 cents under at 60 to 110 ms; a scoop timed like the real one read -73 cents
there and failed that check. Which is right is a listening decision (`kScoopHoldSec` and
`scoopTotal_`).

Slurs, measured with the slur detector from the modelled-instruments project
(`experiments/40_real_slurs.py`) on a 17-note Legato phrase:

| | Real players | Before | Now |
| --- | --- | --- | --- |
| Legato slur, level dip | -3.2 dB | -2.9 dB | -3.2 dB |
| Legato slur, pitch move (10-90 %) | ~5 ms | 30 ms | 26 ms |

The slur's pitch move is still much slower than a real one (that detector's time resolution
is part of the 26 ms, but the semitone slur in the real clip moves in about 8 ms and the
model's takes about 12). An earlier version of this table gave 5 ms for the model; that was
another phrase and other knob settings (this one has Slide Glide at 15 ms) and was not
re-run. The real semitone slur also dips about 7 dB, the model's about 3.

The sweep (`brass_sweep.py`) and the unit test use their own, cruder dip measure (minimum of a
short RMS window), which reads the same Legato slur as -4 to -7 dB. Compare like with like.

Tongued notes held longer than about 0.25 s are ended by the breath, not the tongue (as real
players do), so a long note keeps its release tail until the next tongued note cuts it.

How the dynamic shapes stay playable:

- Sustain level, accent decay and swell put only part of their level change into breath
  pressure (level^0.2 on brass) and the rest into output gain. Near the speaking threshold (the
  note's neutral pressure, Breath Pressure × velocity × CC1, below about 0.25) none of it goes
  into pressure. On clarinet and flute all of it is gain, and an accent's overpressure is half
  gain. A pure pressure drop stalled the lips or reed, so quiet fortepiano, sforzando and swell
  notes went silent.
- A voice re-struck while it still carries a reduced level glides its gain back to 1 instead of
  stepping.
- Half Valve's bore change (bell and reflection loss) is brass only, and fades out near the
  speaking threshold; its noise, level loss and pitch drop always apply.
- Breath attacks (tongue below 0.5) are partly an output fade-in. On brass the pressure ramp is
  sqrt of the extra time; on clarinet and flute it stays at the knob, because a slow pressure
  ramp flips them into their twelfth or third mode. This side of the axis has no tongue in it
  and was not changed by the tongue valve.
- Flutter keeps the mean breath pressure, except on the clarinet, where that boost shut the reed.

Known limits:

- At low pressure (the start of a swell, low CC1) the lip model takes up to ~200 ms to speak.
- The coverage matrix (below) has 2 failures in 2592 cases: the clarinet below, and the trumpet
  G3 at velocity 0.2 / Breath Pressure 0.3 (44.1 kHz) with Swell, which stays silent in the
  0.6-1.1 s window. That trumpet corner sits right at the speaking threshold, so which
  articulation fails there changes with the human variation's random sequence (Legato failed
  after the retune, nothing with the first variation, Swell now). On the old trumpet even the
  neutral note was silent there:
  - a Legato (tongue 0.35) clarinet E4 at velocity 0.2 and full pressure settles 53 cents flat,
    a regime flip at onset;
  - a Legato trumpet G3 at velocity 0.2 and Breath Pressure 0.3, 44.1 kHz, reads 145 cents flat.
    That is a blowing pressure of 0.126 against a speaking threshold of 0.11: the note takes
    about 0.8 s to come up and is still settling in the 0.6-1.1 s window. Before the trumpet
    retune (Trumpet timbre, below) this note did not sound at all (-77 dB), so the check was
    skipped; at every pressure where the old trumpet spoke, the new one speaks faster.
- Clarinet and flute sometimes start in the wrong register. Over the clarinet D3-F6 and flute
  C4-C7 at six velocities (full Breath Pressure), notes whose fundamental sits 12 dB or more
  under a harmonic: clarinet 1/240 neutral, 2-3/240 with Legato, Soft Attack or Portamento;
  flute 13/222 neutral, 9-13/222 with those. Mostly the same notes (flute D4, F#4, G4): this
  is the upstream model, and the articulations don't make it worse. The coverage pitch check
  cannot see a clean octave or twelfth flip, which is why this was measured separately.
- The sweep prints three BAD lines:
  - `blend Soft Attack->Staccatissimo`, `rise_ms`: 12.6, 17.1, 15.7 ms over the last three
    steps, a 4 ms wobble once the attack is that fast (since the trumpet retune). It passes or
    fails with small changes to the trumpet's air, so treat it as borderline.
  - `axis tongue`, `pretongue_dB`: the level 3 ms before the MIDI note-on of a re-struck note.
    The tongue used to shorten the previous note's release ahead of time; now it stops that
    note when the new one arrives, so this number no longer moves with the axis (it wanders by
    0.8 dB and is flagged as not monotonic). The stop itself is in the onset table above.
  - `blend Sustain->Legato`, `slurdip_dB`: -2.8, -13.5, -8.4, -6.1, -5.5, -4.4, then -4.3
    flat. The first step is a real jump, probably because at blend 0 the note is
    re-struck on its own voice and any legato above 0 makes it a slur (cause not confirmed) with the tongue touching it (the Legato axis is
    not continuous at 0, below). After that the tongue's touch fades and the curve is flat
    once the blended tongue is under 0.5. `blend Marcato->Legato` has the same first-step dip
    (-19.9 dB at blend 0.1, -18.5 dB before the trumpet retune) but now passes.
- The consonant noise is not settled. At the shipped level the onset has less noise between
  the harmonics than the recording and more above 5 kHz (Measurements). The gap before a
  tongued note is deeper than a real player's.
- An onset reads sharp (20 to 120 cents) in its first 10 ms, while it is still 10 dB or more
  below the note and partly noise, before it settles 10 to 20 cents flat. The real onsets are
  flat throughout.
- At 96 kHz the onset rises about 1 ms slower than at 44.1 kHz (18.6 against 17.5 ms) and is
  on pitch at 20 ms where 44.1 kHz is 9 cents flat.
- The first time a voice plays a pitch, the intonation tracker has not learned it yet, and the
  note can sit off pitch for 30 to 40 ms. This is upstream behaviour, but it is easier to hear
  now that a note speaks within 15 ms.
- Flutter-tongue still interrupts the breath pressure directly; it does not go through the
  tongue valve.
- Blends are continuous in level and shape, but a note's onset can be sensitive: in the unit
  test's phrase, blend 0.500 vs 0.501 (Sustain -> Sforzando) changes the last note (E5,
  velocity 0.7) by about -30 dB wherever it is placed, while the other notes change by -70 dB.
  The cause was not found; it looks like onset sensitivity in the lip model.
- The Legato axis is not continuous at 0: any legato above 0 turns a re-struck note into a slur.
- Flutter reads about 25 cents flat.
- Mute models are filters on the radiated sound only. They don't change the bore impedance.

## Checks

- `tools/brass_regress.sh`: neutral articulation is bit-exact with upstream.
- `physix_brass_tests`: every articulation × mute is finite and bounded; slur dip versus tongued gap; staccato self-terminates; keyswitch selects and is silent; blend continuity; block-size invariance and repeatability with CCs and bends.
- `tools/articulation/brass_sweep.py`: 11-step sweep of each axis and 10 A/B blends, checking that each moves monotonically, has no jumps, and stays in pitch. Two known BAD lines (Known limits).
- `tools/brass_coverage.cpp` (about 35 s): 6 instruments × 18 articulations × low/mid/high note × velocity 0.2 and 1.0 × Breath Pressure 0.3 and 1.35 × 44.1 and 96 kHz. Each is finite, peaks at 1.01 or less, speaks if the neutral note speaks (within 20 dB), and holds the neutral note's pitch within 35 cents (articulations that move pitch, or are short, are exempt from the pitch check). Short articulations are compared with the neutral note's attack window (10-60 ms), the rest with its body (0.6-1.1 s). Also: Sforzando, Fortepiano, Swell and Half Valve at CC1 20 and 127 × 3 Breath Pressures still speak; a neutral note re-striking a voice still sounding Fortepiano steps no more than 1.5× a normal onset; articulations that are not staccato still sound after 3 s held, and an ensemble legato line across the section splits stays finite.
- `tools/articulation/brass_e2e.py`: drives the built VST3 through DawDreamer with keyswitches, CCs and pitch bend, renders `physix_brass_articulations_demo.wav`, and makes 11 checks.


## Trumpet timbre

The solo trumpet (Wind Instrument = Orchestral Trumpet) was retuned so its held notes match a
sampled orchestral trumpet (VSL, via Kontakt), C4-C6, soft (CC1 30) and loud (CC1 127) layers.
Upstream it made the same near-sine spectrum at every note and dynamic (harmonics 1-5:
0, -9, -13, -22, -35 dB) and got only 4.8 dB louder from velocity 0.3 to 1.0, with its breath
noise above the harmonics over 3 kHz: "airy and weak". The lips were pinned against their stops
at every velocity, so blowing harder only scaled one fixed waveform.

Changes, all gated on `params.instrument == Trumpet` (the ensemble's trumpet register and every
other instrument are bit-exact with upstream, `brass_regress.sh`):

- Lips: square-law flow area, 3x wider, drive gain 0.72 -> 0.45. The swing now grows with
  pressure instead of slamming the stops, so the tone brightens as it gets louder.
- Bell: radiation is the bell's high-pass (low band mix 0.34 -> 0.05, its own high-pass at 0.93x
  the reflection cutoff); the reflection cutoff is 0.486x upstream (1400 Hz at Bell Flare 0.65).
- Radiated-wave steepening: a pressure-dependent delay (0.6 ms - 0.4 ms x p) on the radiated
  wave, the nonlinear propagation that makes a loud trumpet blare. It fades out from G4 to F#5,
  because the delay is driven by the incoming sample, which leads the output by half a period
  near 833 Hz and would darken G5-B5 instead.
- Low register: the steepening's delay is driven by the outgoing sample at C4 and below,
  crossing over to the incoming sample by E4. Driven by the incoming sample (which leads the
  outgoing one by 0.6 ms) it worked against the wave near 833 Hz, which on G3-Bb3 hollowed
  harmonics 4-6 (h5 18-24 dB down; a real Bb3 holds h1-h8 within 4 dB). Now h5-h8 sit at
  -5 to -11 dB there. Driven by the outgoing sample everywhere it was far too bright above E4
  (harmonic error 11-12 dB). The low register was not made louder: the sampled trumpet's loud
  C4 is itself 6 dB below its G4.
- Velocity -> pressure 0.25 + 0.85 x vel (others 0.45 + 0.65 x vel); the level-shaping and
  half-valve thresholds use the trumpet's lower speaking pressure (0.11).
- Held-note breath noise halved (attack burst unchanged).

`tools/articulation/trumpet_timbre.py score` (targets in `trumpet_timbre_targets.json`, measured
numbers only), mean over C4-C6 every 2 semitones, both layers:

| | upstream | now |
|---|---|---|
| harmonic profile error (h1-h12) | 8.90 dB | 5.49 dB |
| harmonics-to-noise above 3 kHz, sim - target | -4.1 dB | +0.8 dB |
| spectral centroid, sim / target | 0.70 | 0.91 |
| loud - soft level, sim - target | -7.1 dB | -3.8 dB |

Loud level (velocity 1.0, plugin defaults) is within 1.7 dB of upstream; soft is quieter by
design. Still short of the target: loud C4-D4 lack their peak at harmonics 4-5, soft notes above
E5 are brighter than the sampled trumpet, and the dynamic range is about 4 dB narrower. Raising
Bell Flare from 0.05 to 1.0 now lowers the level 3-5 dB, because the radiation high-pass follows
it. Peaks are about twice upstream's at the same loudness (a spikier, brassier wave).

### Human variation (trumpet)

Upstream every "human" movement was a fixed sine (a 0.28 Hz drift scaled by Ensemble Spread,
so nearly none solo; a cosine air swell; a constant-rate vibrato), restarted at the same phase
on every note, so two notes at the same velocity were sample-identical. Measured on held notes
(`fluct.py`-style: pitch, level and spectral centroid on 5 ms hops, std in slow 0.2-3 Hz,
vibrato 3-8 Hz and fast 8-40 Hz bands):

| | real players / VSL | upstream trumpet | now (vibrato 0.12) |
|---|---|---|---|
| pitch, vibrato band | 1-7 c, irregular | 9.3 c, identical every note | 7.3-8.0 c, varies per note |
| level, vibrato band | 0.5-2 dB | 0.06-0.10 dB | 1.0-1.2 dB |
| level, fast | 0.4-1.0 dB | 0.03-0.09 dB | 0.44-0.48 dB (at full depth, G5 up) |
| brightness, fast | 30-55 c | 6-22 c | 24-50 c |

Now, for the solo trumpet only (`WebsterHornBore.h`, `human`):

- Three unit-variance one-pole noises (0.7 / 5 / 20 Hz) from their own xorshift generator,
  seeded in `reset()` and never per note, so renders repeat exactly but notes differ.
- Pitch: 2 c slow + 1 c mid wander, plus a per-note placement of +-3 c (outside the intonation
  tracker, so the learned table is not disturbed; mean tuning stays within 1 c).
- Air support: 5 / 6 / 7 % rms in the three bands, and the vibrato is partly breath
  (1.2 x the vibrato in semitones, as a pressure fraction); +-4 % per note. It fades in over
  0.35 s after a note from silence and is scaled out near the speaking threshold.
- Lips: 0.1 semitone mid and fast wander of the lip frequency (brightness movement).
- Control: after listening ("a high school player"), every amount was halved to a
  professional's: pitch wander 1 / 0.5 c, per-note placement +-1.5 c, air 2.5 / 3 / 3.5 %,
  per-note air +-2 %, lips 0.06 semitone, vibrato depth x 0.7-1.05 per note and rate +-4 %.
  Held-note level then moves 0.4-0.8 dB overall and 0.8-1.4 dB in 2.5-6 kHz (C4-G5), against
  0.2-0.5 and 0.5-1.7 dB on a professional's natural trumpet. The table above is the looser
  first setting.
- Register: the air and lip wobble are full from G5 up and fall to a quarter at C4 and below
  (`humRegisterDepth`). Low notes are the brassiest and their upper partials swing far more for
  the same wobble: at full depth the 2.5-6 kHz band moved 4.3 dB (std) at C4 against 1.7 dB at
  G5, which pumped audibly. Now 0.8 / 1.6 / 1.9 / 1.8 / 1.9 / 1.7 dB at G3 / C4 / E4 / G4 / C5 /
  G5, and the overall level 0.4-0.7 dB below G4 (a real natural trumpet: 0.2-0.5 dB overall,
  0.5-1.7 dB in that band).
- Vibrato per note: depth x 0.45-1.15, rate +-7 %, random phase, starting 0.2-0.5 s into the
  note; depth and rate also drift slowly.
- The Orchestral Solo Trumpet preset's vibrato is 0.08 semitone (was 0.18).

Cost: the trumpet_timbre score's noise-above-3 kHz reads 2.5 dB noisier than the target with
vibrato 0-0.06 (it read 4.5 dB too clean before), because the faster air and lip movement
spreads the upper harmonics past the scorer's windows; with the scorer's default vibrato
(0.14) it reads -4.6 dB.
