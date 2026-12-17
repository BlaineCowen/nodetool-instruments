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
envelopes, tongue gaps, retargeting the bore length, and lip/breath modulation.

| Axis | Range | What it does |
| --- | --- | --- |
| Tongue | 0 .. **0.5** .. 1 | Attack consonant. Below 0.5 is a breath ("h") attack, up to 2.5x slower. Above 0.5 is a harder "t", up to 2.6x faster, with a stronger burst. It also stops the previous note: the air dips up to -20 dB for 18 ms, and short notes release in about 10 ms. |
| Accent | **0** .. 1 | Onset pressure overshoot: up to +80 % breath, decaying to the sustain level. |
| Sustain Lvl | 0.25 .. **1** | Level the accent decays to. Low values give fortepiano. |
| Swell | **0** .. 1 | Crescendo from soft over about 1 s. |
| Shortness | **0** .. 1 | The note ends on its own after 0.05·s^-1.5 s (Detache 0.48 s, Staccato 0.10 s, Staccatissimo 0.06 s) and is tongue-stopped. |
| Legato | **0** .. 1 | Above 0, a note played while exactly one other is held slurs on the same bore instead of starting a voice. The air dip goes from the tongue's dip at low legato to the lip slur's at 1 (-3 dB measured). Releasing the top note slurs back to the held one. At 0 the instrument stays polyphonic, so chords work. |
| Slur Glide | **0** .. 1 | Slur pitch path: from a 6 ms lip-slur jump with overshoot (min(100, 25·interval) cents decaying in 5 ms, plus a 15 cent settle over 35 ms) to a 250 ms portamento. |
| Scoop | **0** .. 1 | Starts up to 5 semitones below, held through the attack, and lips up over 80 to 250 ms. |
| Fall/Doit | -1 .. **0** .. 1 | Release gesture: a fall of up to an octave or a doit of up to 7 semitones, over up to 0.7 s, with the breath fading. The next note of the line cuts it off. |
| Shake | **0** .. 1 | Lip trill toward the next partial: up to 3 semitones at 6 to 9 Hz. It fades in over 150 ms, and small values act as a wide vibrato. |
| Flutter | **0** .. 1 | Flutter-tongue: the air is interrupted about 23 times a second, slightly irregular, with noise at each closure. |
| Growl | **0** .. 1 | Audio-rate (~88 Hz) roughness and noise on the breath. |
| Half Valve | **0** .. 1 | A lossy, darker bore: lower bell reflection and cutoff, more air noise, 35 cents flat and quieter. |
| Vibrato Amt | 0 .. **1** .. 2 | Multiplies the vibrato depth knob. |

The neutral point (bold) reproduces the original engine sample for sample;
`tools/brass_regress.sh` checks this against upstream `7d122b6`.

## Named articulations and keyswitches

The keyswitches start at C0 (MIDI 12). They select articulation A, and they make no sound.

| Key | Articulation | Key | Articulation |
| --- | --- | --- | --- |
| C0 | Sustain | G#0 | Swell |
| C#0 | Legato | A0 | Staccato |
| D0 | Portamento | A#0 | Staccatissimo |
| D#0 | Soft Attack | B0 | Scoop |
| E0 | Detache | C1 | Fall |
| F0 | Marcato | C#1 | Doit |
| F#0 | Sforzando | D1 | Shake |
| G0 | Fortepiano | D#1 | Flutter |
| | | E1 | Growl |
| | | F1 | Half Valve |
| | | F#1 | Custom |

## Morphing

- **A/B Blend:** the parameter or CC21 places the note between articulations A and B.
- **Velocity -> Blend:** from 0 to 1, this lets velocity choose the blend. For example, with A = Sustain and B = Sforzando, harder notes get more accent.
- **Last touched wins:** a keyswitch or CC overrides the matching parameter until that parameter is moved again.

## MIDI map

| Control | Function |
| --- | --- |
| CC1 / CC2 | Dynamics: breath pressure (timbre) plus loudness. CC 100 is unity, CC 20 is -19 dB and CC 0 is -24 dB. |
| CC11 | Expression (gain) |
| CC21 | A/B blend |
| CC22 | Mute morph: open, straight, cup, harmon |
| CC23 | Wah: plunger or harmon-stem hand, from closed to open |
| CC24 / 25 / 26 / 27 | Flutter, Shake, Growl, Half Valve (added to the note's own value) |
| CC64 | Sustain pedal (unchanged) |
| Pitch wheel | ±Pitch Bend Range semitones (default 2) |

## Measurements

Solo trumpet, dry, with `tools/articulation/*.py` and the slur detector from the
modelled-instruments project (experiment 40):

| | Physix | Real players |
| --- | --- | --- |
| Legato slur, level dip | -3.1 dB | -3.2 dB |
| Legato slur, pitch move (10-90 %) | 5 ms | ~5 ms |
| Legato slur, unstable pitch | 32 ms | 44 ms |
| Tongued (Sustain, detached), level 3 ms before the next onset | -18.9 dB | -17.6 dB |

Known limits:

- At low pressure (the start of a swell, low CC1) the lip model takes up to ~200 ms to speak.
- Flutter reads about 25 cents flat.
- Mute models are filters on the radiated sound only. They don't change the bore impedance.

## Checks

- `tools/brass_regress.sh`: neutral articulation is bit-exact with upstream.
- `physix_brass_tests`: every articulation × mute is finite and bounded; slur dip versus tongued gap; staccato self-terminates; keyswitch selects and is silent; blend continuity; block-size invariance and repeatability with CCs and bends.
- `tools/articulation/brass_sweep.py`: 11-step sweep of each axis and 8 A/B blends, checking that each moves monotonically, has no jumps, and stays in pitch.
- `tools/articulation/brass_e2e.py`: drives the built VST3 through DawDreamer with keyswitches, CCs and pitch bend, renders `physix_brass_articulations_demo.wav`, and makes 11 checks.
