#pragma once

#include "AeroacousticExciters.h"
#include "../../../src/dsp/DspSafety.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace physix_brass
{

// Per-player orchestral micro-variations (detune, breath onset stagger, asynchronous vibrato,
// slow human embouchure drift, and stereo stage placement).
struct BrassPlayerProfile
{
    double   detuneCents    = 0.0;   // Static micro-tuning (-6 .. +6 cents)
    double   vibRateScale   = 1.0;   // Independent vibrato rate multiplier
    double   vibStartPhase  = 0.0;   // Asynchronous vibrato starting phase
    double   attackDelaySec = 0.0;   // Subtle human breath onset stagger (0 .. 30 ms)
    double   driftRateHz    = 0.28;  // Slow organic air-support & pitch drift
    double   pan            = 0.5;   // Stereo stage seating [0=Left .. 1=Right]
    uint32_t rngSeed        = 13579u;
};

// ============================================================================
// Variable-Bore Acoustic Waveguide (Webster's Horn Equation):
//  - 4th-order Lagrange fractional delay main bore (smooth pitch glides & trombone slide!)
//  - 4-section Kelly-Lochbaum conical/flared horn bell (area expansion S0 < S1 < S2 < S3 < S4)
//  - Complementary Bell Radiation Crossover:
//      * Low frequencies reflect back into the bore to sustain standing waves
//      * High frequencies radiate out of the bell into the concert hall!
//  - Pitch-accurate bore-length compensation for Brass (full harmonic series),
//    Clarinet (cylindrical odd-harmonic half-period bore), and Flute (open-open bore).
// ============================================================================
class WebsterHornBore
{
public:
    static constexpr int kBellSections = 4;

    // Tongue motion (fitted to tongued onsets and note ends on recordings, ARTICULATIONS.md)
    static constexpr double kTongueCloseSec    = 0.004;   // closing on the air stream
    static constexpr double kTongueDwellSec    = 0.012;   // closed time before re-striking a sounding note (x tongue)
    static constexpr double kTongueOpenSlowSec = 0.004;   // release of the softest "da"
    static constexpr double kTongueOpenFastSec = 0.0004;  // release of the hardest "ta": the seal breaks
    static constexpr double kTongueLiftSec     = 0.006;   // taking a resting tongue away (slur)
    static constexpr double kSlurAdaptCents    = 2.0;     // slur pitch motion left when the intonation loop resumes
    static constexpr double kDTouchOpen        = 0.45;    // how far the lightest "d" leaves the tongue open
    static constexpr double kValveTransitSec   = 0.014;   // valve travel in a slur
    static constexpr double kValveTransitLoss  = 0.32;    // part of the wave blocked at mid travel
    static constexpr double kWoodwindDrain     = 0.19;    // cavity drain aperture for reed / jet (about the lips')

    // Lip gestures: lip detune in semitones, and how far the pitch follows on a fixed bore
    static constexpr double kScoopHoldSec     = 0.05;  // bottom of the scoop, held while the note speaks
    static constexpr double kScoopSemis       = 3.0;   // scoop 1.0 starts this far under the note
    static constexpr double kScoopLipSemis    = 2.5;   // lip detune that pulls the pitch kScoopLipReach
    static constexpr double kScoopLipReach    = 0.9;   // what slack lips alone pull on a fixed bore
    static constexpr double kScoopValveUp     = 0.6;   // the valves are up this far through the scoop
    static constexpr double kScoopLipsStart   = 0.4;   // the lips start tightening here
    static constexpr double kScoopAirDrop     = 0.1;   // less breath behind slack lips
    static constexpr double kFallLipSemis     = 4.0;   // lips slackened in a fall
    static constexpr double kFallLipReach     = 1.4;   // pitch the slack lips pull, semitones
    static constexpr double kDoitLipSemis     = 3.0;   // lips pinched in a doit
    static constexpr double kDoitLipReach     = 2.0;   // pitch the pinched lips pull, semitones
    static constexpr double kGestureLipLead   = 0.3;   // the lips move in the first part of a fall / doit
    static constexpr double kGestureHalfValve = 0.4;   // half-pressed valves while the bore slides

    void prepare(double sampleRate)
    {
        fs_ = std::max(8000.0, sampleRate);
        attackBurstDecay_ = physix_rt::expDecayPole(0.018, fs_);
        vibEnvAlpha_      = physix_rt::expSmoothAlpha(0.32, fs_);
        humFadeAlpha_ = physix_rt::expSmoothAlpha(0.35, fs_);
        for (size_t i = 0; i < kHumBands; ++i)
        {
            humAlpha_[i] = 1.0 - std::exp(-kTwoPi * kHumHz[i] / fs_);
            // unit-variance output for uniform white in [-1,1] at any sample rate
            humNorm_[i]  = std::sqrt(3.0 * (2.0 - humAlpha_[i]) / humAlpha_[i]);
        }
        boreDcPole_       = physix_rt::dcPoleFromCutoff(6.11, fs_);
        outDcPole_        = physix_rt::dcPoleFromCutoff(26.8, fs_);
        noiseLpAlpha_     = 1.0 - std::exp(-kTwoPi * std::min(1898.0, 0.43 * fs_) / fs_);
        energyPole_       = physix_rt::expDecayPole(0.00297, fs_);
        reedAlpha_        = 1.0 - std::exp(-kTwoPi * std::min(3400.0, 0.40 * fs_) / fs_);
        reedPole_         = 1.0 - reedAlpha_;
        cachedAttSec_     = -1.0;
        cachedRelSec_     = -1.0;
        cachedGlideSec_   = -1.0;
        cachedItF0_       = -1.0;
        cachedBellFc_     = -1.0;
        cachedWarmFc_     = -1.0;
        cachedPhaseF0_    = -1.0;
        cachedPhasePole_  = -1.0;
        cachedReedPhaseF0_ = -1.0;
        followAlpha_      = physix_rt::expSmoothAlpha(0.025, fs_);
        swellPole_        = physix_rt::expDecayPole(0.9, fs_);
        kickPole_         = physix_rt::expDecayPole(0.005, fs_);
        settlePole_       = physix_rt::expDecayPole(0.035, fs_);
        cachedSlurGlideSec_ = -1.0;
        const int maxDelay = static_cast<int>(fs_ / 28.0) + 128;
        boreFwd_.prepare(maxDelay);
        boreRev_.prepare(maxDelay);
        radDelay_.prepare(static_cast<int>(0.0013 * fs_) + 8);
        cachedRadFc_ = -1.0;
        tongue_.prepare(fs_);
        lip_.prepare(fs_);
        reed_.prepare(fs_);
        jet_.prepare(fs_);
        reset();
    }

    void reset()
    {
        boreFwd_.reset();
        boreRev_.reset();
        radDelay_.reset();
        radDel_ = 0.0006 * fs_;
        radLp_  = 0.0;
        tongue_.reset();
        lip_.reset();
        reed_.reset();
        jet_.reset();

        klFwd_.fill(0.0);
        klRev_.fill(0.0);

        bellLp_      = 0.0;
        bellRadLp_   = 0.0;
        boreDcX_     = 0.0;
        boreDcY_     = 0.0;
        outDcX_      = 0.0;
        outDcY_      = 0.0;
        warmLp_      = 0.0;
        noiseLp_     = 0.0;
        breathEnv_   = 0.0;
        attackBurst_ = 0.0;
        vibPhase_    = 0.0;
        driftPhase_  = 0.0;
        vibEnv_      = 0.0;
        onsetWait_   = 0;
        energy_      = 0.0;
        lastBoreP_   = 0.0;
        lastLipDisp_ = 0.0;
        intonation_  = 1.0;
        itBp1_       = 0.0;
        itBp2_       = 0.0;
        itPrev_      = 0.0;
        itSinceCross_ = -1.0;
        itLastFrac_  = 0.0;
        learnedIntonation_.fill(1.0);
        rng_         = profile_.rngSeed | 1u;
        seedHumanise();
        humPitch_.fill(0.0); humAir_.fill(0.0); humLip_.fill(0.0);
        humanised_ = false; tongueTimeScale_ = 1.0; humVibDepth_ = 1.0; humVibRate_ = 1.0; humVibWait_ = 0; humNoteCents_ = 0.0; humNoteCentsCur_ = 0.0; humFade_ = 1.0; humNoteAir_ = 0.0; humNoteAirCur_ = 0.0;
        resetArticulationState();
        art_ = kNeutralArt;
    }

    void setPlayerProfile(const BrassPlayerProfile& profile) noexcept
    {
        profile_ = profile;
        rng_     = profile.rngSeed | 1u;
        seedHumanise();
    }

    // lineSounding: the previous note of the line is still sounding on another bore (the
    // same player's mouth), so a tongued attack first has to stop it.
    void noteOn(int midiNote, double velocity01, double startF0, const BrassParams& params,
                const ArtVector& art = kNeutralArt, bool lineSounding = false)
    {
        const bool sounding = energy_ >= 1.0e-6;
        latchArticulation(art);
        if (sounding && !shapedEnv_ && levelGain_ != 1.0)
            shapedEnv_ = true;   // glide the previous note's level gain back to 1 (no step)
        // Breath attacks (tongue below 0.5) have no tongue: the air itself ramps up, slower than
        // the Attack knob. Part of that extra time is an output fade-in, because a pressure ramp
        // alone that slow flips the clarinet and flute into their twelfth / third mode.
        fading_   = attackMul_ > 1.0 && !sounding;
        fadeGain_ = fading_ ? 0.0 : 1.0;
        if (fading_)
            fadeAlpha_ = physix_rt::expSmoothAlpha(0.8 * params.attackSec * std::max(1.0, attackMul_), fs_);
        noteClock_      = 0;
        gestureSamples_ = 0;
        transitLeft_    = 0;
        slurGlideActive_ = false;
        kickCents_ = settleCents_ = 0.0;
        shakePhase_ = flutterPhase_ = growlPhase_ = 0.0;
        const double scoop = std::clamp(art[kArtScoop], 0.0, 1.0);
        scoopAmt_   = scoop;
        scoopTotal_ = std::max<int64_t>(1, static_cast<int64_t>((0.03 + 0.06 * scoop) * fs_));
        // Hold the bottom of the scoop while the note speaks, so the bend is heard. A tongued
        // note speaks in about 45 ms with slack lips; a breath attack takes about twice its ramp.
        const double breathHold = std::max(kScoopHoldSec, 2.2 * params.attackSec * std::max(1.0, attackMul_));
        scoopHold_  = static_cast<int64_t>((breathHold + (kScoopHoldSec - breathHold) * tongueDepth_) * fs_);

        const double spread = std::clamp(params.ensembleSpread, 0.0, 1.0);
        onsetWait_ = static_cast<int>(profile_.attackDelaySec * spread * fs_);

        // Tongued attack (tongue above 0.5): the air is already on behind the tongue.
        // From silence the tongue starts sealed and lets go; on a bore that is still sounding
        // it closes first, so the old note stops by itself, and then lets go.
        const bool woodwind = params.instrument == WindInstrument::Clarinet || params.instrument == WindInstrument::Flute;
        stopSlowSec_ = 8.0 * std::max(0.025, params.releaseSec);
        if (tongueDepth_ > 0.0)
        {
            const int closed = static_cast<int>(kTongueDwellSec * tongueExcess_ * fs_);
            if (sounding)
                tongue_.strike(tongueDepth_, kTongueCloseSec, tongueOpenSec_, closed);
            else
                tongue_.seal(tongueDepth_, tongueOpenSec_,
                             lineSounding ? closed + static_cast<int>(kTongueCloseSec * tongueDepth_ * fs_) : 0);
            // The reed and jet models can't take that pressure step (the reed slams shut, the
            // flute lands in another register): their breath still ramps, faster for a hard tongue.
            prePending_ = !woodwind;
        }
        else
        {
            // No tongue in this attack: one left on the teeth by the last note comes away no
            // faster than the breath attack, so the air it held back does not arrive as a "t".
            if (sounding) tongue_.open(std::max(kTongueLiftSec, 2.0 * params.attackSec * std::max(1.0, attackMul_)));
            else          tongue_.reset();
            prePending_ = false;
        }

        midiNote_   = midiNote;
        velocity_   = std::clamp(velocity01, 0.08, 1.0);
        targetF0_   = 440.0 * std::pow(2.0, (static_cast<double>(midiNote) - 69.0) / 12.0);
        if (startF0 > 25.0 && params.slideGlideSec > 0.002)
            currentF0_ = startF0;
        else
            currentF0_ = targetF0_;
        // A tongued note starts on its own pitch: the valves are down before the tongue lets
        // go, so the glide from the previous note fades out as the tongue closes further.
        if (tongueDepth_ > 0.0)
            currentF0_ = targetF0_ * std::pow(currentF0_ / targetF0_, 1.0 - tongueDepth_ * tongueDepth_);

        // Intonation loop: start from what this voice learned for the note last time.
        intonation_     = learnedIntonation_[static_cast<size_t>(std::clamp(midiNote, 0, 127))];
        itBp1_ = itBp2_ = 0.0;
        itPrev_         = 0.0;
        itSinceCross_   = -1.0;

        noteHeld_    = true;
        vibEnv_      = 0.0;
        vibPhase_    = profile_.vibStartPhase;
        driftPhase_  = profile_.vibStartPhase * 0.67;
        humanised_ = params.instrument == WindInstrument::Trumpet;
        tongueTimeScale_ = tongueTimeScaleFor(params.instrument);
        if (humanised_)
        {
            // This note's vibrato: later, shallower or deeper, a little faster or slower, any phase.
            humVibDepth_  = 0.7 + 0.35 * humUniform();
            humVibRate_   = 1.0 + 0.04 * (2.0 * humUniform() - 1.0);
            humVibWait_   = static_cast<int>((0.2 + 0.3 * humUniform()) * fs_);
            vibPhase_     = kTwoPi * humUniform();
            humNoteCents_ = 1.5 * (2.0 * humUniform() - 1.0);   // where this note is placed
            if (!sounding) humFade_ = 0.0;   // a note from silence speaks on steady air
            humNoteAir_ = 0.02 * (2.0 * humUniform() - 1.0);   // and no two notes get quite the same breath
        }
        // Upstream's timed 18 ms chiff. On brass the tongue jet takes over above 0.5; the reed and
        // jet models get no pressure step from the tongue, so they keep it.
        attackBurst_ = woodwind ? 2.0 * std::clamp(art[kArtTongue], 0.0, 1.0) : burstLevel_;

        // Reset exciter transients cleanly if voice was quiet
        if (energy_ < 1.0e-6)
        {
            lip_.reset();
            reed_.reset();
            jet_.reset();
            klFwd_.fill(0.0);
            klRev_.fill(0.0);
            bellLp_    = 0.0;
            boreDcX_   = 0.0;
            boreDcY_   = 0.0;
        }
    }

    void noteOff() noexcept
    {
        if (noteHeld_ && gestureSamples_ == 0)
            beginRelease();
    }

    // Slur onto a new note on the SAME bore: no new voice, breath carries through.
    // Legato sets how much of the note's tongue is left in the change (all of it .. none, a
    // lip slur); glide sets the pitch path (6 ms jump with a measured
    // overshoot .. smeared 250 ms portamento).
    void slurTo(int midiNote, double velocity01, const ArtVector& art)
    {
        latchArticulation(art);
        fading_ = false; fadeGain_ = 1.0;
        const double l = std::clamp(art[kArtLegato], 0.0, 1.0);
        const double g = std::clamp(art[kArtGlide], 0.0, 1.0);
        retarget(midiNote, velocity01, g, 1.0);

        // Legato tonguing: what is left of the tongue (a "da") touches the air stream on the
        // change. At full legato, or with a neutral tongue, it stays away.
        const double touch = (1.0 - l) * tongueDepth_;
        if (touch > 0.0)
            tongue_.strike(touch, kTongueCloseSec, tongueOpenSec_, static_cast<int>(kTongueDwellSec * tongueExcess_ * (1.0 - l) * fs_));
        else
            tongue_.open(kTongueLiftSec);
        prePending_ = false;
        startValveTransit();
        noteHeld_       = true;
        noteClock_      = 0;
        gestureSamples_ = 0;
        scoopAmt_       = 0.0;
    }

    // A light tongued note ("d", softness 0..1) straight after the previous note, on the SAME bore:
    // the tongue only partly closes and the lips keep buzzing, so the dip between the notes is a
    // few dB, not a stop. The breath picks up from where the release left it.
    // lineTongue: the articulation's own tongue, before it was softened.
    void tongueTo(int midiNote, double velocity01, const ArtVector& art, double softness, double lineTongue)
    {
        latchArticulation(art);
        fading_ = false; fadeGain_ = 1.0;
        const double s  = std::clamp(softness, 0.0, 1.0);
        const double cD = 1.0 - kDTouchOpen * std::sqrt(s);   // closure: 1 seals .. 0.55 leaves a leak
        const bool newPitch = midiNote != midiNote_;
        // A repeated note has no pitch change and no valve travel.
        retarget(midiNote, velocity01, 0.0, newPitch ? 1.0 - cD * cD : 0.0);
        // Fitted from the articulation's own tongue (x0) toward the lightest: dwell 12 -> 0 ms,
        // release 0.4 -> 4 ms, closing 4 -> 8 ms.
        const double x0 = std::clamp(2.0 * (lineTongue - 0.5), 0.0, 1.0);
        // A longer tube answers a touch more slowly, so its touch lasts longer (fitted on the trumpet).
        const double dwellSec = kTongueDwellSec * x0 * (1.0 - s) * tongueTimeScale_;
        const double openSec  = kTongueOpenSlowSec * std::pow(0.1, x0 * (1.0 - s));
        tongue_.touch(cD, kTongueCloseSec * (1.0 + s) * tongueTimeScale_, openSec, static_cast<int>(dwellSec * fs_), (1.0 - s) * (1.0 - s));
        prePending_ = false;
        if (newPitch)
            startValveTransit();
        // A new note's human variation, as in noteOn: its vibrato waits again (the current one
        // fades out rather than jumping), and its placement and breath are drawn afresh.
        if (humanised_)
        {
            humVibDepth_  = 0.7 + 0.35 * humUniform();
            humVibRate_   = 1.0 + 0.04 * (2.0 * humUniform() - 1.0);
            humVibWait_   = static_cast<int>((0.2 + 0.3 * humUniform()) * fs_);
            humNoteCents_ = 1.5 * (2.0 * humUniform() - 1.0);
            humNoteAir_   = 0.02 * (2.0 * humUniform() - 1.0);
        }
        else
        {
            // As noteOn does for these instruments: the new note's vibrato starts again from none
            // (carried through, it read 11-22 cents either way on a trombone "d" scale).
            vibEnv_   = 0.0;
            vibPhase_ = profile_.vibStartPhase;   // at no depth, so no step
        }
        noteHeld_       = true;
        noteClock_      = 0;
        gestureSamples_ = 0;
        scoopAmt_       = 0.0;
    }

private:
    // How much longer a light "d" touch takes than on the trumpet: the sound in a longer tube
    // takes longer to answer it.
    static double tongueTimeScaleFor(WindInstrument i) noexcept
    {
        // Tube length against the trumpet's 1.4 m: tenor trombone 2.7 m, F horn 3.7 m. Checked with
        // tongue_d_check.py: Tongue -0.5 / -1 then dip about as on the trumpet (-9..-12 / -6..-8 dB).
        if (i == WindInstrument::Trombone)   return 1.9;
        if (i == WindInstrument::FrenchHorn) return 2.6;
        return 1.0;
    }

    // The pitch side of a note change on a sounding bore: target, intonation, the measured kick
    // and settle (scaled by kickScale), and the glide.
    void retarget(int midiNote, double velocity01, double g, double kickScale) noexcept
    {
        const double prevF0 = targetF0_;
        midiNote_ = midiNote;
        velocity_ = std::clamp(velocity01, 0.08, 1.0);
        targetF0_ = 440.0 * std::pow(2.0, (static_cast<double>(midiNote) - 69.0) / 12.0);
        intonation_   = learnedIntonation_[static_cast<size_t>(std::clamp(midiNote, 0, 127))];
        itBp1_ = itBp2_ = 0.0;
        itPrev_       = 0.0;
        itSinceCross_ = -1.0;
        learnFreeze_  = static_cast<int>(0.06 * fs_);

        const double interval = 12.0 * std::log2(targetF0_ / std::max(1.0, prevF0));
        const double dir      = interval >= 0.0 ? 1.0 : -1.0;
        kickCents_   = dir * std::min(100.0, 25.0 * std::abs(interval)) * (1.0 - g) * kickScale;
        settleCents_ = dir * 15.0 * (1.0 - g) * kickScale;

        const double glideSec = 0.006 * std::pow(0.25 / 0.006, g);
        if (std::abs(glideSec - cachedSlurGlideSec_) > 1.0e-9)
        {
            cachedSlurGlideSec_ = glideSec;
            slurGlideAlpha_     = physix_rt::expSmoothAlpha(glideSec, fs_);
        }
        slurGlideActive_ = true;
    }

    // The valves travel: for a moment the tube is part blocked.
    void startValveTransit() noexcept
    {
        transitTotal_ = std::max(1, static_cast<int>(kValveTransitSec * fs_));
        transitLeft_  = transitTotal_;
        transitLoss_  = kValveTransitLoss;
    }

public:

    // A new tongued note stops this (releasing) note: the tongue cuts the air.
    void tongueStop(double amount) noexcept
    {
        if (!noteHeld_)
            stopWithTongue(std::min(1.0, 2.0 * amount));
    }

    bool isGesturing() const noexcept { return gestureSamples_ > 0; }

    // The next note of the line interrupts a fall/doit still in progress.
    void cutGesture() noexcept
    {
        if (gestureSamples_ > 0)
        {
            gestureSamples_ = 0;
            noteHeld_       = false;
            stopWithTongue(1.0);
        }
    }

    double step(const BrassParams& params, const LiveControls& live = LiveControls{}) noexcept
    {
        const double spread = std::clamp(params.ensembleSpread, 0.0, 1.0);
        ++noteClock_;

        // Staggered orchestral breath onset
        if (onsetWait_ > 0)
        {
            --onsetWait_;
            if (energy_ < 1.0e-10)
                return 0.0;
        }

        // Self-terminating (staccato) notes: the gate closes on its own.
        if (noteHeld_ && gateSamples_ > 0 && gestureSamples_ == 0 && noteClock_ >= gateSamples_)
            beginRelease();

        // Release gesture (fall / doit): the note keeps blowing while it bends away.
        double gestureU = 0.0;
        if (gestureSamples_ > 0)
        {
            gestureU = 1.0 - static_cast<double>(gestureSamples_) / static_cast<double>(gestureTotal_);
            gestureULast_ = gestureU;
            if (--gestureSamples_ == 0)
                endNote();
        }

        // 1. Breath pressure envelope (expressive brass/woodwind attack & release; cached exp)
        const bool active      = noteHeld_ && (onsetWait_ == 0);
        double targetEnv = active ? 1.0 : 0.0;
        if (active)
        {
            if (prePending_)
            {
                // The breath was on before the tongue let go.
                breathEnv_  = std::max(breathEnv_, tonguePre_);
                prePending_ = false;
            }
            if (shapedEnv_)
            {
                // Dynamic shape (accent, sustain level, swell). Below full level only part of the
                // drop goes into breath pressure (level^0.2) so the lips keep speaking; the rest
                // is output gain. A plain pressure drop stalled quiet fp / sfz / swell notes.
                double level = susLevel_ + accentState_;
                accentState_ = physix_rt::flushDenormal(accentState_ * accentPole_);
                if (swellState_ > 0.0)
                {
                    level *= 1.0 - swellState_;
                    swellState_ = physix_rt::flushDenormal(swellState_ * swellPole_);
                }
                double gainTarget = 1.0;
                if (level < 1.0)
                {
                    // Near the speaking threshold (quiet breath x soft velocity) none of the drop
                    // may go into pressure, or the note stops sounding.
                    const double basePressure = std::clamp(params.breathPressure, 0.10, 1.40) * velPressure(params) * live.dynamics;
                    // Clarinet and flute speak slowly near threshold, and a lower pressure before
                    // they speak keeps them silent: their level shape is output gain only.
                    const bool woodwind = params.instrument == WindInstrument::Clarinet || params.instrument == WindInstrument::Flute;
                    const double expo = woodwind ? 0.0 : 0.2 * std::clamp((basePressure - speakPressure(params)) / 0.6, 0.0, 1.0);
                    targetEnv  = expo > 0.0 ? std::pow(std::max(level, 1.0e-4), expo) : 1.0;
                    gainTarget = level / targetEnv;
                }
                else if (params.instrument == WindInstrument::Clarinet || params.instrument == WindInstrument::Flute)
                {
                    // An accent's overpressure shuts the clarinet reed / overblows the flute jet.
                    targetEnv  = std::sqrt(level);
                    gainTarget = level / targetEnv;
                }
                else
                {
                    targetEnv = level;
                }
                levelGain_ += followAlpha_ * (gainTarget - levelGain_);
            }
            if (gestureTotal_ > 0 && gestureSamples_ > 0)
                targetEnv *= 1.0 - gestureU * gestureU;
        }
        double envAlpha = 0.0;
        if (targetEnv > breathEnv_)
        {
            const bool woodwind = params.instrument == WindInstrument::Clarinet || params.instrument == WindInstrument::Flute;
            // Brass: a breath attack ramps slower (the tongued side is the valve's job).
            // Reed and jet: a hard tongue is mostly a faster ramp, as they can't take the step.
            const double pressureAttMul = woodwind ? std::min(1.0, attackMul_) : std::sqrt(std::max(1.0, attackMul_));
            const double attSec = std::max(0.008, params.attackSec * pressureAttMul * (0.85 + 0.30 * spread));
            if (std::abs(attSec - cachedAttSec_) > 1.0e-6)
            {
                cachedAttSec_ = attSec;
                attackAlpha_  = physix_rt::expSmoothAlpha(attSec, fs_);
            }
            envAlpha = attackAlpha_;
        }
        else if (active && shapedEnv_)
        {
            envAlpha = followAlpha_;
        }
        else
        {
            const double relSec = std::max(0.025, params.releaseSec);
            if (std::abs(relSec - cachedRelSec_) > 1.0e-6)
            {
                cachedRelSec_ = relSec;
                releaseAlpha_ = physix_rt::expSmoothAlpha(relSec, fs_);
            }
            envAlpha = releaseAlpha_;
        }
        breathEnv_ = physix_rt::flushDenormal(breathEnv_ + envAlpha * (targetEnv - breathEnv_));

        // Short tonguing / chiff attack burst (~18 ms, precomputed decay)
        attackBurst_ = physix_rt::flushDenormal(attackBurst_ * attackBurstDecay_);

        // 2. Smooth trombone slide / portamento glide in log-frequency space
        if (slurGlideActive_)
        {
            currentF0_ += slurGlideAlpha_ * (targetF0_ - currentF0_);
            if (std::abs(currentF0_ - targetF0_) < 1.0e-4 * targetF0_)
                slurGlideActive_ = false;
        }
        else if (params.slideGlideSec > 0.001)
        {
            const double gSec = std::max(0.002, params.slideGlideSec);
            if (std::abs(gSec - cachedGlideSec_) > 1.0e-6)
            {
                cachedGlideSec_ = gSec;
                glideAlpha_     = physix_rt::expSmoothAlpha(gSec, fs_);
            }
            currentF0_ += glideAlpha_ * (targetF0_ - currentF0_);
        }
        else
        {
            currentF0_ = targetF0_;
        }

        // 3. Asynchronous player vibrato & slow human intonation/air drift
        const bool human = params.instrument == WindInstrument::Trumpet;
        double humCents = 0.0, humAir = 0.0, humVibMul = 1.0, humRateMul = 1.0;
        if (human)
        {
            for (size_t i = 0; i < kHumBands; ++i)
            {
                humPitch_[i] += humAlpha_[i] * (humWhite() - humPitch_[i]);
                humAir_[i]   += humAlpha_[i] * (humWhite() - humAir_[i]);
                humLip_[i]   += humAlpha_[i] * (humWhite() - humLip_[i]);
            }
            // A professional's control (halved from a looser first setting, which read as a student).
            static constexpr double pc[3] = { 1.0, 0.5, 0.0 };
            static constexpr double ac[3] = { 0.025, 0.03, 0.035 };
            for (size_t i = 0; i < kHumBands; ++i)
            {
                humCents += pc[i] * humNorm_[i] * humPitch_[i];
                humAir   += ac[i] * humNorm_[i] * humAir_[i];
            }
            humNoteCentsCur_ += humAlpha_[1] * (humNoteCents_ - humNoteCentsCur_);
            humCents  += humNoteCentsCur_;
            humVibMul  = humVibDepth_ * (1.0 + 0.15 * humNorm_[0] * humAir_[0]);
            humRateMul = humVibRate_ * (1.0 + 0.03 * humNorm_[0] * humPitch_[0]);
            if (humVibWait_ > 0) --humVibWait_;
        }
        const double vibTarget = (noteHeld_ && (!human || humVibWait_ == 0)) ? 1.0 : 0.0;
        vibEnv_ = physix_rt::flushDenormal(vibEnv_ + vibEnvAlpha_ * (vibTarget - vibEnv_));
        vibPhase_   += kTwoPi * (params.vibratoRate * profile_.vibRateScale * humRateMul) / fs_;
        if (vibPhase_ > kTwoPi) vibPhase_ -= kTwoPi;
        driftPhase_ += kTwoPi * profile_.driftRateHz / fs_;
        if (driftPhase_ > kTwoPi) driftPhase_ -= kTwoPi;

        const double slowDriftCents = std::sin(driftPhase_) * 2.4 * spread;
        const double totalCents     = profile_.detuneCents * spread + slowDriftCents;
        const double vibDepth       = params.vibratoDepth * art_[kArtVibrato] * humVibMul;
        const double vibSemi        = (vibDepth > 1.0e-6 && vibEnv_ > 1.0e-6)
                                          ? (std::sin(vibPhase_) * vibDepth * vibEnv_)
                                          : 0.0;

        // Resolve effective instrument profile (BrassEnsemble auto-voicing by register)
        WindInstrument effInst = params.instrument;
        if (effInst == WindInstrument::BrassEnsemble)
        {
            if (midiNote_ < 50)      effInst = WindInstrument::Trombone;
            else if (midiNote_ < 64) effInst = WindInstrument::FrenchHorn;
            else                     effInst = WindInstrument::Trumpet;
        }

        const bool lipped = effInst != WindInstrument::Clarinet && effInst != WindInstrument::Flute;

        // Articulation pitch gestures. extraSemi re-tunes the whole instrument (valves, slide,
        // pitch wheel). lipSemi detunes the lips alone against the bore: the pitch is pulled only
        // part of the way, the tone darkens, and it locks back into the slot when the lips
        // arrive. The clarinet and flute have no lips, so their gestures stay on the bore.
        double extraSemi   = 0.0;
        double lipSemi     = 0.0;
        double pressureMul = 1.0;
        double noiseMul    = 1.0;
        bool   pitchMoving = false;
        double gestureHv   = 0.0;
        if (scoopAmt_ != 0.0)
        {
            // Slack lips under the note, held while it speaks, then tightened until the pitch
            // snaps into the slot. Lips alone pull about kScoopLipReach semitones; a deeper scoop
            // also starts on half-pressed valves, which come up before the lips arrive.
            const double u     = std::clamp(static_cast<double>(noteClock_ - scoopHold_) / static_cast<double>(scoopTotal_), 0.0, 1.0);
            const double depth = kScoopSemis * scoopAmt_;
            if (lipped)
            {
                const double ul    = std::max(0.0, (u - kScoopLipsStart) / (1.0 - kScoopLipsStart));
                const double lips  = std::min(1.0, depth / kScoopLipReach) * (1.0 - ul * ul);
                const double valve = std::max(0.0, depth - kScoopLipReach) * std::max(0.0, 1.0 - u / kScoopValveUp);
                lipSemi     -= kScoopLipSemis * lips;
                extraSemi   -= valve;
                gestureHv    = kGestureHalfValve * std::min(1.0, valve);
                pressureMul *= 1.0 - kScoopAirDrop * lips;   // less air behind slack lips
                noiseMul    *= 1.0 + 0.8 * lips;
            }
            else
            {
                extraSemi -= depth * (1.0 - u) * (1.0 - u);
            }
            if (u >= 1.0)
            {
                scoopAmt_    = 0.0;
                learnFreeze_ = std::max(learnFreeze_, static_cast<int>(0.06 * fs_));
            }
            pitchMoving = true;
        }
        valvePass_ = 1.0;
        if (transitLeft_ > 0)
        {
            // Valves (or fingers) in mid travel part-block the tube: less of the wave gets through.
            const double sn = std::sin(kPi * static_cast<double>(transitLeft_) / static_cast<double>(transitTotal_));
            valvePass_ = 1.0 - transitLoss_ * sn * sn;
            --transitLeft_;
        }
        if (kickCents_ != 0.0 || settleCents_ != 0.0)
        {
            extraSemi += 0.01 * (kickCents_ + settleCents_);
            kickCents_   = std::abs(kickCents_)   < 1.0e-3 ? 0.0 : kickCents_ * kickPole_;
            settleCents_ = std::abs(settleCents_) < 1.0e-3 ? 0.0 : settleCents_ * settlePole_;
            // The intonation loop may correct again once the slur has nearly settled: the settle
            // decays for about 10 time constants, longer than a quick note, which then kept the
            // bore's untuned estimate for the whole note (10-18 cents flat above G5).
            if ((params.instrument != WindInstrument::Trumpet && params.instrument != WindInstrument::Trombone
                 && params.instrument != WindInstrument::FrenchHorn)
                || std::abs(kickCents_ + settleCents_) > kSlurAdaptCents)
                pitchMoving = true;
        }
        if (gestureTotal_ > 0 && (gestureSamples_ > 0 || !noteHeld_))
        {
            // Fall / doit: the lips let go (or pinch) first and pull the pitch as far as the slot
            // allows; anything beyond that is the bore sliding on half-pressed valves behind them.
            const double u    = noteHeld_ ? gestureU : gestureULast_;
            const bool   fall = gestureBend_ < 0.0;
            const double span = fall ? 12.0 * (-gestureBend_) : 7.0 * gestureBend_;   // semitones
            const double dir  = fall ? -1.0 : 1.0;
            const double path = std::pow(u, fall ? 1.8 : 1.5);
            if (lipped)
            {
                const double reach = fall ? kFallLipReach : kDoitLipReach;      // what the lips alone can pull
                const double lead  = std::min(1.0, u / kGestureLipLead);
                const double ease  = lead * lead * (3.0 - 2.0 * lead);
                lipSemi   += dir * (fall ? kFallLipSemis : kDoitLipSemis) * std::min(1.0, span / reach) * ease;
                const double boreSpan = std::max(0.0, span - reach);
                extraSemi += dir * boreSpan * path;
                gestureHv  = boreSpan > 0.0 ? kGestureHalfValve * std::min(1.0, boreSpan / 3.0) * ease : 0.0;
            }
            else
            {
                extraSemi += dir * span * path;
            }
            noiseMul  *= 1.0 + 1.5 * u;
            pitchMoving = true;
        }
        const double shakeIn = std::min(1.0, static_cast<double>(noteClock_) / (0.15 * fs_));
        const double shake = std::clamp(art_[kArtShake] * shakeIn * shakeIn * (3.0 - 2.0 * shakeIn) + live.shake, 0.0, 1.0);
        if (shake > 1.0e-6)
        {
            shakePhase_ += kTwoPi * (6.0 + 3.0 * shake) / fs_;
            if (shakePhase_ > kTwoPi) shakePhase_ -= kTwoPi;
            const double k = 1.0 + 7.0 * shake;
            extraSemi += 3.0 * shake * (0.5 + 0.5 * std::tanh(k * std::sin(shakePhase_)) / std::tanh(k));
            pitchMoving = true;
        }
        const double flutter = std::clamp(art_[kArtFlutter] + live.flutter, 0.0, 1.0);
        if (flutter > 1.0e-6)
        {
            // Rolled tongue interrupts the air ~23 times a second, slightly irregular.
            flutterPhase_ += kTwoPi * 23.0 * (1.0 + 0.12 * std::sin(driftPhase_ * 3.1)) / fs_;
            if (flutterPhase_ > kTwoPi) flutterPhase_ -= kTwoPi;
            const double closure = 0.5 + 0.5 * std::tanh(3.0 * std::sin(flutterPhase_));
            // Mean pressure is restored, except on the clarinet: its reed beats shut above
            // ~1.3 x threshold, so the boost there silenced loud flutter notes.
            const double norm = params.instrument == WindInstrument::Clarinet ? 1.0 : 1.0 - 0.425 * flutter;
            pressureMul *= (1.0 - 0.85 * flutter * closure) / norm;
            noiseMul    *= 1.0 + 2.5 * flutter * closure;
        }
        const double growl = std::clamp(art_[kArtGrowl] + live.growl, 0.0, 1.0);
        if (growl > 1.0e-6)
        {
            // Singing/growling into the horn: audio-rate roughness on the breath.
            growlPhase_ += kTwoPi * (88.0 + 9.0 * std::sin(driftPhase_ * 2.3)) / fs_;
            if (growlPhase_ > kTwoPi) growlPhase_ -= kTwoPi;
            pressureMul *= 1.0 + growl * (0.32 * std::sin(growlPhase_) + 0.25 * noiseLp_);
            noiseMul    *= 1.0 + 1.8 * growl;
        }
        halfValve_ = std::clamp(art_[kArtHalfValve] + live.halfValve, 0.0, 1.0);
        hvBore_    = 0.0;
        if (halfValve_ > 1.0e-6 || gestureHv > 0.0)
        {
            // The bore part (bell and reflection loss) raises the speaking threshold, so it fades
            // out for notes near threshold; noise, level and pitch stay.
            const double neutralP = std::clamp(params.breathPressure, 0.10, 1.40) * velPressure(params) * live.dynamics;
            hvBore_ = std::max(halfValve_, gestureHv) * std::clamp((neutralP - speakPressure(params)) / 0.6, 0.0, 1.0);
            extraSemi -= 0.35 * halfValve_;
            noiseMul  *= 1.0 + 3.0 * halfValve_;
        }
        if (live.bendSemis != 0.0)
            extraSemi += live.bendSemis;

        double semis = vibSemi + totalCents * 0.01;
        if (human) semis += 0.01 * humCents;
        if (extraSemi != 0.0)
            semis += extraSemi;
        const double f0 = std::clamp(currentF0_ * std::exp2(semis * (1.0 / 12.0)),
                                     30.0, 3200.0);

        // Fast PRNG for organic breath turbulence (SR-invariant LP)
        rng_ = rng_ * 1664525u + 1013904223u;
        const double white = (static_cast<double>(rng_ & 0xFFFFu) / 32768.0) - 1.0;
        noiseLp_ = physix_rt::flushDenormal(noiseLp_ + noiseLpAlpha_ * (white - noiseLp_));
        // The trumpet's held-note breath noise is half the other horns' (measured above 3 kHz
        // against a sampled trumpet); the attack's burst is unchanged.
        const double steadyNoise = params.instrument == WindInstrument::Trumpet ? 0.225 : 0.45;
        double breathNoise = noiseLp_ * (steadyNoise + 1.35 * attackBurst_);
        if (noiseMul != 1.0)
            breathNoise *= noiseMul;

        // Subtle air-support swell
        const double airMod = 1.0 + 0.045 * std::cos(driftPhase_ * 1.15);
        double pMouth = std::clamp(params.breathPressure, 0.10, 1.40)
                      * velPressure(params) * breathEnv_ * airMod;
        if (pressureMul != 1.0 || live.dynamics != 1.0)
            pMouth *= pressureMul * live.dynamics;
        if (human)
        {
            // Air support wavers, and the vibrato is partly breath. Near the speaking threshold
            // the dips are taken out, so quiet notes do not stall.
            const double margin = std::clamp((pMouth - speakPressure(params)) / 0.3, 0.0, 1.0);
            const double vibAir = 1.2 * vibSemi;   // fraction of pressure per semitone of vibrato
            humFade_ += humFadeAlpha_ * (1.0 - humFade_);
            humNoteAirCur_ += humAlpha_[1] * (humNoteAir_ - humNoteAirCur_);
            // Low notes are the brassiest: their upper partials swing far more for the same
            // wobble in pressure, so the air steadies toward the low register (full from G5 up;
            // measured 2.5-6 kHz level wobble 4.3 dB at C4 against 1.7 dB at G5 at full depth).
            const double airDepth = humRegisterDepth();
            pMouth *= 1.0 + margin * (humNoteAirCur_ + humFade_ * airDepth * std::clamp(humAir + vibAir, -0.3, 0.3));
        }
        pMouth = std::min(pMouth, 2.0);   // accents can't overblow (neutral path peaks ~1.6)

        // Tongue valve and mouth cavity: what reaches the exciter is the cavity pressure, filled
        // through the tongue aperture and drained by the lips. Bypassed while the tongue is away.
        if (tongue_.isEngaged())
        {
            // The reed and jet models don't expose their flow: their cavity drains through a
            // fixed aperture of about the same size.
            const double flowOut = lipped ? lip_.getLastFlow()
                                          : kWoodwindDrain * std::sqrt(std::max(0.0, tongue_.getCavityPressure()));
            pMouth = tongue_.process(pMouth, flowOut, white, onsetWait_ > 0);
        }
        if (human)
        {
            static constexpr double lc[3] = { 0.0, 0.06, 0.06 };
            const double lipDepth = humRegisterDepth();   // the lips steady toward the low register too
            for (size_t i = 0; i < kHumBands; ++i) lipSemi += lipDepth * lc[i] * humNorm_[i] * humLip_[i];
        }
        lipBend_ = lipSemi != 0.0 ? std::exp2(lipSemi * (1.0 / 12.0)) : 1.0;

        double bellRadiated = 0.0;
        const double f0Bore = f0 * intonation_;

        if (effInst == WindInstrument::Clarinet)
        {
            bellRadiated = stepClarinet(pMouth, f0Bore, params, breathNoise);
        }
        else if (effInst == WindInstrument::Flute)
        {
            bellRadiated = stepFlute(pMouth, f0Bore, params, breathNoise);
        }
        else
        {
            bellRadiated = stepBrass(effInst, pMouth, f0Bore, params, breathNoise);
        }
        if (halfValve_ > 1.0e-6)
            bellRadiated *= 1.0 - 0.45 * halfValve_;
        if (shapedEnv_)
            bellRadiated *= levelGain_;
        if (fading_)
        {
            fadeGain_ += fadeAlpha_ * (1.0 - fadeGain_);
            bellRadiated *= fadeGain_;
            if (fadeGain_ > 0.9999) { fading_ = false; fadeGain_ = 1.0; }
        }

        // Don't let pitch gestures retune the bore or poison the per-note table.
        if (learnFreeze_ > 0) --learnFreeze_;
        trackIntonation(bellRadiated, f0, !pitchMoving && shake <= 1.0e-6, learnFreeze_ == 0 && !pitchMoving);

        // Final output DC blocker & energy meter (SR-invariant)
        const double outHp = physix_rt::flushDenormal(bellRadiated - outDcX_ + outDcPole_ * outDcY_);
        outDcX_ = bellRadiated;
        outDcY_ = outHp;

        energy_ = physix_rt::flushDenormal(energyPole_ * energy_ + (1.0 - energyPole_) * (outHp * outHp));
        return outHp;
    }

    double getEnergy() const noexcept          { return energy_; }
    bool   isHeld() const noexcept             { return noteHeld_; }
    double getBreathEnv() const noexcept       { return breathEnv_; }
    double getPan() const noexcept             { return profile_.pan; }
    double getCurrentF0() const noexcept       { return currentF0_; }
    double getLastBorePressure() const noexcept{ return lastBoreP_; }
    double getLastLipDisp() const noexcept     { return lastLipDisp_; }

private:
    // The analytic lip/reed phase compensation is only approximate, so the
    // oscillation can settle up to ~100 cents off the target (worst in the low
    // register). Like a player adjusting the embouchure, this loop measures the
    // real period with a fundamental band-pass + zero crossings and slowly
    // corrects the bore length. The result is remembered per MIDI note.
    void trackIntonation(double x, double f0Target, bool adapt, bool learn) noexcept
    {
        // TPT state-variable band-pass centred on the target fundamental (cached tan)
        if (std::abs(f0Target - cachedItF0_) > 1.0e-3)
        {
            cachedItF0_ = f0Target;
            cachedItG_  = std::tan(kPi * std::min(f0Target, 0.45 * fs_) / fs_);
            constexpr double k = 1.0 / 1.4;
            cachedItA1_ = 1.0 / (1.0 + cachedItG_ * (cachedItG_ + k));
        }
        const double v1 = cachedItA1_ * (itBp1_ + cachedItG_ * (x - itBp2_));
        const double v2 = itBp2_ + cachedItG_ * v1;
        itBp1_ = physix_rt::flushDenormal(2.0 * v1 - itBp1_);
        itBp2_ = physix_rt::flushDenormal(2.0 * v2 - itBp2_);
        const double y = v1;

        if (itSinceCross_ >= 0.0) itSinceCross_ += 1.0;
        if (itPrev_ < 0.0 && y >= 0.0 && energy_ > 1.0e-9)
        {
            const double frac = itPrev_ / (itPrev_ - y);       // fractional crossing position
            if (itSinceCross_ > 0.0)
            {
                const double period   = itSinceCross_ - 1.0 + frac + (1.0 - itLastFrac_);
                const double expected = fs_ / f0Target;
                const double ratio    = expected / std::max(1.0, period); // measured f / target f
                if (adapt && ratio > 0.84 && ratio < 1.19)
                {
                    intonation_ *= std::pow(ratio, -0.35);
                    intonation_  = std::clamp(intonation_, 0.86, 1.08);
                    if (noteHeld_ && learn) learnedIntonation_[static_cast<size_t>(std::clamp(midiNote_, 0, 127))] = intonation_;
                }
            }
            itSinceCross_ = 0.0;
            itLastFrac_   = frac;
        }
        itPrev_ = y;
    }

    void resetArticulationState() noexcept
    {
        noteClock_ = 0; gateSamples_ = 0;
        gestureSamples_ = 0; gestureTotal_ = 0; gestureBend_ = 0.0;
        prePending_ = false; tonguePre_ = 0.0; tongueDepth_ = 0.0; tongueOpenSec_ = kTongueLiftSec; noteStop_ = 0.0; stopSlowSec_ = 1.0;
        accentState_ = 0.0; susLevel_ = 1.0; swellState_ = 0.0;
        attackMul_ = 1.0; burstLevel_ = 1.0; tongueExcess_ = 0.0; shapedEnv_ = false; levelGain_ = 1.0; fading_ = false; fadeGain_ = 1.0;
        scoopAmt_ = 0.0; lipBend_ = 1.0; transitLeft_ = 0; transitTotal_ = 1; transitLoss_ = 0.0; valvePass_ = 1.0; kickCents_ = 0.0; settleCents_ = 0.0;
        slurGlideActive_ = false;
        shakePhase_ = flutterPhase_ = growlPhase_ = 0.0;
        halfValve_ = 0.0; hvBore_ = 0.0; learnFreeze_ = 0; gestureULast_ = 0.0; scoopTotal_ = 1; scoopHold_ = 0;
    }

    // Turn an articulation vector into this note's envelope and gesture state.
    // Every mapping is exact at the neutral point (factors of 1.0, offsets of 0).
    void latchArticulation(const ArtVector& art) noexcept
    {
        art_ = art;
        const double tongue = std::clamp(art[kArtTongue], 0.0, 1.0);
        tongueExcess_ = std::max(0.0, (tongue - 0.5) * 2.0);
        // Below 0.5 there is no tongue: a breath attack, up to 2.5x slower than the Attack knob,
        // with less chiff. Above 0.5 the tongue valve articulates: how far it closes, how fast
        // it lets go and how much air is waiting behind it all grow with the axis, and all are
        // zero at 0.5, where the valve is bypassed.
        attackMul_     = std::exp2((0.5 - tongue) * 2.6);   // 0.38x .. 2.5x the attack knob
        burstLevel_    = tongue < 0.5 ? 2.0 * tongue : 1.0 - std::min(1.0, 2.0 * tongueExcess_);
        tongueDepth_   = std::sqrt(std::min(1.0, 2.0 * tongueExcess_));
        tonguePre_     = std::min(1.0, 2.0 * tongueExcess_);
        tongueOpenSec_ = kTongueOpenSlowSec * std::pow(kTongueOpenFastSec / kTongueOpenSlowSec, tongueExcess_);
        const double accent  = std::clamp(art[kArtAccent], 0.0, 1.0);
        const double sustain = std::clamp(art[kArtSustain], 0.05, 1.0);
        susLevel_    = sustain;
        accentState_ = (1.0 + 0.8 * accent) - sustain;     // decays to the sustain level
        if (accentState_ != 0.0)
            accentPole_ = physix_rt::expDecayPole(0.10 + 0.25 * sustain, fs_);
        swellState_  = 0.6 * std::clamp(art[kArtSwell], 0.0, 1.0);
        shapedEnv_   = accentState_ != 0.0 || sustain != 1.0 || swellState_ > 0.0;
        const double len = std::clamp(art[kArtLength], 0.0, 1.0);
        // Self-terminating length 0.05 s * len^-3: staccato zone only (0.75 -> 0.12 s,
        // 0.95 -> 0.06 s); below ~0.3 the gate is longer than any held note.
        gateSamples_ = len > 0.05 ? static_cast<int64_t>(std::min(600.0, 0.05 * std::pow(len, -3.0)) * fs_) : 0;
        gestureTotal_ = 0;
        gestureULast_ = 0.0;
        gestureBend_  = std::clamp(art[kArtBend], -1.0, 1.0);
    }

    void beginRelease() noexcept
    {
        const double heldSec   = static_cast<double>(noteClock_) / fs_;
        // A tongued note is stopped by the tongue, abruptly; only notes held past
        // ~250 ms keep a breath tail (measured on real players, FINDINGS.md).
        const double shortHeld = std::clamp(1.0 - (heldSec - 0.25) / 0.5, 0.0, 1.0);
        noteStop_ = std::clamp(art_[kArtLength] + std::min(1.0, 1.6 * tongueExcess_) * shortHeld, 0.0, 1.0);
        if (std::abs(gestureBend_) > 1.0e-6)
        {
            gestureTotal_   = std::max<int64_t>(1, static_cast<int64_t>(std::abs(gestureBend_) * 0.7 * fs_));
            gestureSamples_ = gestureTotal_;
            shapedEnv_      = true;
        }
        else
        {
            endNote();
        }
    }

    // The note ends: the breath lets go, and a short or shortened note is stopped by the tongue.
    void endNote() noexcept
    {
        noteHeld_ = false;
        stopWithTongue(noteStop_);
    }

    // The tongue returns to the teeth and seals. How soon: at 1 it cuts the note at once; toward
    // 0 it only arrives once the breath has died away anyway (8 release times), so the tail is
    // the breath's; at exactly 0 it stays away.
    void stopWithTongue(double amount) noexcept
    {
        if (amount > 0.0)
            tongue_.stop(stopSlowSec_ * std::pow(kTongueCloseSec / stopSlowSec_, std::min(1.0, amount)));
    }

    // Instrument-specific geometric & acoustic parameters for Webster's Horn Equation
    struct HornGeometry
    {
        double zBore;
        double lipQ;
        double lipWidth;
        double bellCutoffHz;
        double warmCutoffHz;
        double flareFactor; // Area expansion ratio per KL section
        double reflGain;
        // Trumpet timbre (fitted to a sampled orchestral trumpet, C4..C6, soft and loud;
        // tools/articulation/trumpet_timbre.py). The defaults keep the other horns as they were.
        double lipGain        = 0.72;  // lip drive per unit of pressure across the lips
        bool   squareAperture = false; // flow area ~ opening^2 instead of ~ opening
        double radHpMix       = 0.78;  // radiated: bell high-pass ...
        double radLpMix       = 0.34;  // ... plus the low band that also reflects
        double radFcRatio     = 0.0;   // >0: own radiation high-pass at this x the reflection cutoff
        double radSteepMs     = 0.0;   // >0: nonlinear steepening of the radiated wave (ms per unit p)
    };

    static HornGeometry geometryForBrass(WindInstrument inst, double flareBright, bool soloTrumpet = false) noexcept
    {
        const double fb = std::clamp(flareBright, 0.05, 1.0);
        if (soloTrumpet)
        {
            // Lips that leave their stops: wider lips and a square-law opening on a gentler drive
            // keep the swing growing with pressure, so the tone brightens as it gets louder.
            // Radiation is the bell's high-pass (not the internal wave), the reflection cutoff is
            // lower (a longer effective horn for the upper partials) and the radiated wave steepens
            // with pressure, the nonlinear propagation that makes a loud trumpet blare.
            HornGeometry g { 0.82, 5.2, 0.74 * 3.0, 0.486 * (1320.0 + 2400.0 * fb), 3600.0 + 4400.0 * fb, 1.56, 0.935 };
            g.lipGain        = 0.45;
            g.squareAperture = true;
            g.radLpMix       = 0.05;
            g.radFcRatio     = 0.93;
            g.radSteepMs     = 0.4;
            return g;
        }
        switch (inst)
        {
            case WindInstrument::FrenchHorn:
                return { 0.88, 4.8, 0.72, 780.0 + 1400.0 * fb, 2300.0 + 2700.0 * fb, 1.42, 0.942 };
            case WindInstrument::Trumpet:
                return { 0.82, 5.2, 0.74, 1320.0 + 2400.0 * fb, 3600.0 + 4400.0 * fb, 1.56, 0.935 };
            case WindInstrument::Trombone:
                return { 0.94, 4.9, 0.74, 900.0 + 1750.0 * fb, 2600.0 + 3400.0 * fb, 1.48, 0.944 };
            default:
                return { 0.86, 5.0, 0.73, 1020.0 + 1900.0 * fb, 2800.0 + 3600.0 * fb, 1.48, 0.940 };
        }
    }

    double getBellAlphaCached(double bellFc) noexcept
    {
        if (std::abs(bellFc - cachedBellFc_) > 1.0e-3)
        {
            cachedBellFc_    = bellFc;
            cachedBellAlpha_ = 1.0 - std::exp(-kTwoPi * bellFc / fs_);
        }
        return cachedBellAlpha_;
    }

    // Velocity -> blowing pressure. The trumpet's lips (square-law opening) speak from about
    // 0.11, so its map starts lower and spans a wider range: soft is darker and quieter.
    double velPressure(const BrassParams& p) const noexcept
    {
        return p.instrument == WindInstrument::Trumpet ? 0.25 + 0.85 * velocity_
                                                       : 0.45 + 0.65 * velocity_;
    }
    // Pressure near which notes stop speaking (level shaping keeps clear of it).
    static double speakPressure(const BrassParams& p) noexcept
    {
        return p.instrument == WindInstrument::Trumpet ? 0.11 : 0.25;
    }

    double getRadAlphaCached(double radFc) noexcept
    {
        if (std::abs(radFc - cachedRadFc_) > 1.0e-3)
        {
            cachedRadFc_    = radFc;
            cachedRadAlpha_ = 1.0 - std::exp(-kTwoPi * radFc / fs_);
        }
        return cachedRadAlpha_;
    }

    double getWarmAlphaCached(double warmFc) noexcept
    {
        if (std::abs(warmFc - cachedWarmFc_) > 1.0e-3)
        {
            cachedWarmFc_    = warmFc;
            cachedWarmAlpha_ = 1.0 - std::exp(-kTwoPi * warmFc / fs_);
        }
        return cachedWarmAlpha_;
    }

    double getBellPhaseDelayCached(double f0, double bellPole) noexcept
    {
        if (std::abs(f0 - cachedPhaseF0_) > 1.0e-3 || std::abs(bellPole - cachedPhasePole_) > 1.0e-6)
        {
            cachedPhaseF0_   = f0;
            cachedPhasePole_ = bellPole;
            const double w0  = kTwoPi * f0 / fs_;
            cachedBellPhaseDelay_ = -std::atan2(-bellPole * std::sin(w0),
                                                1.0 - bellPole * std::cos(w0)) / std::max(1.0e-6, w0);
        }
        return cachedBellPhaseDelay_;
    }

    double getReedPhaseDelayCached(double f0) noexcept
    {
        if (std::abs(f0 - cachedReedPhaseF0_) > 1.0e-3)
        {
            cachedReedPhaseF0_ = f0;
            const double w0    = kTwoPi * f0 / fs_;
            cachedReedPhaseDelay_ = -std::atan2(-reedPole_ * std::sin(w0),
                                                1.0 - reedPole_ * std::cos(w0)) / std::max(1.0e-6, w0);
        }
        return cachedReedPhaseDelay_;
    }

    // ========================================================================
    // BRASS STEP: Lip-Reed + Cuivré Steepening + Fractional Bore +
    //             4-Section Kelly-Lochbaum Flared Bell + Complementary LP/HP Bell Split
    // ========================================================================
    double stepBrass(WindInstrument inst,
                     double pMouth,
                     double f0,
                     const BrassParams& params,
                     double breathNoise) noexcept
    {
        const auto geom = geometryForBrass(inst, params.flareBright, params.instrument == WindInstrument::Trumpet);

        // Bell reflection low-pass cutoff (cached exp & phase delay)
        // Half valve: a partly closed valve is a lossy, darker bore.
        const double hvBell   = hvBore_ > 1.0e-6 ? 1.0 - 0.45 * hvBore_ : 1.0;
        const double bellFc    = std::clamp(geom.bellCutoffHz * hvBell, 280.0, 0.38 * fs_);
        const double bellAlpha = getBellAlphaCached(bellFc);
        const double bellPole  = 1.0 - bellAlpha;

        const double bellPhaseDelay = getBellPhaseDelayCached(f0, bellPole);

        // Exact phase lead of the 2nd-order outward-striking lip reed at f0:
        const double lipCompSmp = lip_.computePhaseCompensationSamples(f0, params.lipTension, geom.lipQ);

        // Total round-trip waveguide samples = boreFwd + boreRev + 2*kBellSections (KL flare)
        //                                    + cuivreDelay + bellLP - lipLead
        const double klRoundTrip  = static_cast<double>(2 * kBellSections - 1);
        const double cuivreDelay  = lip_.getBaseCuivreDelaySamples();
        const double targetPeriod = fs_ / f0;
        const double mainRoundTrip = std::max(6.0, targetPeriod - klRoundTrip - cuivreDelay - bellPhaseDelay + 0.92 * lipCompSmp);
        const double halfDelay     = std::max(3.0, 0.5 * mainRoundTrip);

        // 1. Read returning pressure wave p^- from the flared horn bore
        const double pMinus = boreRev_.read(halfDelay);

        // 2. Step physical Lip-Reed Oscillator + exact Bernoulli flow
        const double pPlusRaw = lip_.process(pMouth, pMinus, f0, params.lipTension,
                                             geom.lipQ, geom.zBore, geom.lipWidth, breathNoise, lipBend_,
                                             geom.lipGain, geom.squareAperture);

        // 3. Nonlinear brassy wave steepening (Cuivré) at loud blowing pressures
        const double pPlus = lip_.applyCuivreSteepening(pPlusRaw, pMouth, params.flareBright, params.cuivreDrive);

        // 4. Push forward pressure wave into the main fractional slide/valve bore
        boreFwd_.push(pPlus);
        double pIntoBell = boreFwd_.read(halfDelay);
        if (valvePass_ != 1.0)
            pIntoBell *= valvePass_;

        // 5. Multi-section Kelly-Lochbaum Flared Horn Bell (Webster's Horn Equation):
        //    Each section expands cross-sectional area by flareFactor -> r_k = (S_k - S_{k+1}) / (S_k + S_{k+1})
        //    We use gentle physical reflection coefficients scaled for smooth acoustic flare without harsh ripples.
        const double rFlare = (1.0 - geom.flareFactor) / (1.0 + geom.flareFactor) * 0.22;

        std::array<double, kBellSections> nextFwd{};
        std::array<double, kBellSections> nextRev{};

        double leftWave = pIntoBell;
        for (int k = 0; k < kBellSections; ++k)
        {
            const double rightIn = (k + 1 < kBellSections) ? klRev_[static_cast<size_t>(k + 1)] : 0.0;
            if (k + 1 < kBellSections)
            {
                // Kelly-Lochbaum pressure scattering junction:
                // p+_{k+1} = (1 + r_k) * p+_k - r_k * p-_{k+1}
                // p-_k     = r_k * p+_k + (1 - r_k) * p-_{k+1}
                const double pFwdIn = klFwd_[static_cast<size_t>(k)];
                nextFwd[static_cast<size_t>(k)] = leftWave;
                const double scatteredFwd = (1.0 + rFlare) * pFwdIn - rFlare * rightIn;
                const double scatteredRev = rFlare * pFwdIn + (1.0 - rFlare) * rightIn;
                leftWave = scatteredFwd;
                nextRev[static_cast<size_t>(k)] = scatteredRev;
            }
            else
            {
                nextFwd[static_cast<size_t>(k)] = leftWave;
            }
        }

        // 6. Bell Exit: Complementary Low-Pass Reflection / High-Pass Radiation Split!
        const double pAtBell = klFwd_[kBellSections - 1];
        bellLp_ = physix_rt::flushDenormal(bellLp_ + bellAlpha * (pAtBell - bellLp_));

        // High frequencies radiate out of the bell (p_rad = pAtBell - bellLp_ + small low-end warmth)
        const double bellHighPass = pAtBell - bellLp_;

        // Low frequencies reflect back into the bore (SR-invariant ~6 Hz DC blocker)
        double reflGain = noteHeld_ ? geom.reflGain : (geom.reflGain * 0.88);
        if (hvBore_ > 1.0e-6) reflGain *= 1.0 - 0.07 * hvBore_;
        const double boreDc = physix_rt::flushDenormal(bellLp_ - boreDcX_ + boreDcPole_ * boreDcY_);
        boreDcX_ = bellLp_;
        boreDcY_ = boreDc;
        nextRev[kBellSections - 1] = reflGain * boreDc;

        const double pOutOfBell = klRev_[0];
        klFwd_ = nextFwd;
        klRev_ = nextRev;

        boreRev_.push(pOutOfBell);

        // Combine radiating bell high-pass with warm acoustic near-field body
        double radHp = bellHighPass;
        if (geom.radFcRatio > 0.0)
        {
            double radIn = pAtBell;
            // The delay is driven by the sample going in, which leads the one read out by the
            // 0.6 ms base delay: half a period near 833 Hz, where the steepening would turn into
            // darkening. So it fades out, linearly in pitch, from G4 (392 Hz) to F#5 (740 Hz).
            const double steepMs = geom.radSteepMs * std::clamp((78.0 - static_cast<double>(midiNote_)) / 11.0, 0.0, 1.0);
            if (geom.radSteepMs > 0.0)   // stays in the path at 0, so slurs across F#5 do not jump
            {
                // Louder (higher pressure) parts of the wave travel faster: a pressure-dependent
                // delay. Its decrease is limited to 0.85 sample per sample, so a later sample does
                // not overtake an earlier one on the steep side.
                radDelay_.push(pAtBell);
                const double base = 0.0006 * fs_;
                // What drives the delay. The incoming sample leads the outgoing one by the base
                // delay, so near 833 Hz it works against the wave: on low notes that lands on
                // harmonics 4-6 and hollows them (h5 18-24 dB down at G3-Bb3, where a real Bb3 holds
                // h1-h8 within 4 dB). Driven by the outgoing sample it steepens every harmonic, which
                // fills the low register but is far too bright above E4 (sampled-trumpet score). So
                // the drive crosses over from the outgoing sample at C4 and below to the incoming
                // one from E4 up.
                const double outW   = std::clamp((64.0 - static_cast<double>(midiNote_)) / 4.0, 0.0, 1.0);
                const double pDrive = outW > 0.0 ? outW * radDelay_.read(radDel_) + (1.0 - outW) * pAtBell
                                                 : pAtBell;
                double want = std::clamp(base - steepMs * 0.001 * fs_ * pDrive, 2.0, 2.0 * base);
                want   = std::max(want, radDel_ - 0.85);
                radDel_ = want;
                radIn  = radDelay_.read(want);
            }
            const double radAlpha = getRadAlphaCached(std::clamp(geom.radFcRatio * bellFc, 100.0, 0.38 * fs_));
            radLp_ = physix_rt::flushDenormal(radLp_ + radAlpha * (radIn - radLp_));
            radHp  = radIn - radLp_;
        }
        const double rawRad = geom.radHpMix * radHp + geom.radLpMix * bellLp_;
        const double warmAlpha = getWarmAlphaCached(std::min(geom.warmCutoffHz, 0.42 * fs_));
        warmLp_ = physix_rt::flushDenormal(warmLp_ + warmAlpha * (rawRad - warmLp_));

        lastBoreP_   = lip_.getBorePressure();
        lastLipDisp_ = lip_.getLipDisplacement();
        return warmLp_ * 1.15;
    }

    // ========================================================================
    // CLARINET STEP: Single-Reed + Cylindrical Odd-Harmonic Bore (T_rt = 1/(2*f0))
    // ========================================================================
    double stepClarinet(double pMouth,
                        double f0,
                        const BrassParams& params,
                        double breathNoise) noexcept
    {
        // Clarinet cylindrical bore: bell cutoff tuned warm & woody (cached exp & phase delay)
        const double fb = std::clamp(params.flareBright, 0.05, 1.0);
        const double bellFc    = std::clamp(1100.0 + 2600.0 * fb, 400.0, 0.38 * fs_);
        const double bellAlpha = getBellAlphaCached(bellFc);
        const double bellPole  = 1.0 - bellAlpha;

        const double bellPhaseDelay = getBellPhaseDelayCached(f0, bellPole);
        const double reedPhaseDelay = getReedPhaseDelayCached(f0);

        // Closed-open cylindrical bore: one round-trip equals HALF a period (T_0 / 2)!
        const double halfPeriod = std::max(6.0, (0.5 * fs_ / f0) - bellPhaseDelay - reedPhaseDelay);
        const double legDelay   = std::max(2.5, 0.5 * halfPeriod);

        const double pMinus = boreRev_.read(legDelay);
        const double pPlus  = reed_.process(pMouth * 0.82, pMinus, params.lipTension, 0.72, breathNoise);

        boreFwd_.push(pPlus);
        double pAtBell = boreFwd_.read(legDelay);
        if (valvePass_ != 1.0)
            pAtBell *= valvePass_;

        // Open cylindrical bell: low frequencies reflect with INVERTED polarity (-bellLp_),
        // creating pure odd harmonics (1, 3, 5, 7...)! High frequencies radiate out!
        bellLp_ = physix_rt::flushDenormal(bellLp_ + bellAlpha * (pAtBell - bellLp_));
        const double bellHighPass = pAtBell - bellLp_;

        double reflGain = noteHeld_ ? 0.935 : 0.84;
        boreRev_.push(-reflGain * bellLp_);

        const double rawRad = 0.72 * bellHighPass + 0.38 * bellLp_;
        const double warmAlpha = getWarmAlphaCached(std::min(2800.0 + 3200.0 * fb, 0.42 * fs_));
        warmLp_ = physix_rt::flushDenormal(warmLp_ + warmAlpha * (rawRad - warmLp_));

        lastBoreP_   = reed_.getBorePressure();
        lastLipDisp_ = reed_.getReedDisplacement();
        return warmLp_ * 0.92;
    }

    // ========================================================================
    // FLUTE STEP: Air-Jet Delay (tanh) + Open-Open Cylindrical Flute Bore
    // ========================================================================
    double stepFlute(double pMouth,
                     double f0,
                     const BrassParams& params,
                     double breathNoise) noexcept
    {
        const double fb = std::clamp(params.flareBright, 0.05, 1.0);
        const double bellFc    = std::clamp(1600.0 + 3400.0 * fb, 600.0, 0.38 * fs_);
        const double bellAlpha = getBellAlphaCached(bellFc);
        const double bellPole  = 1.0 - bellAlpha;

        const double bellPhaseDelay = getBellPhaseDelayCached(f0, bellPole);

        // Open-open flute bore: two inverting open ends => full period round-trip T_rt = fs / f0
        const double roundTrip = std::max(8.0, (fs_ / f0) - bellPhaseDelay);
        const double legDelay  = std::max(3.0, 0.5 * roundTrip);

        const double pReturn = boreRev_.read(legDelay);

        // Open embouchure reflection (-r_emb) + active air-jet pressure injection
        const double embRefl = noteHeld_ ? -0.76 : -0.62;
        const double pJet    = jet_.process(pMouth * 0.95, pReturn, f0, params.lipTension, breathNoise);
        const double pFwd    = std::clamp(embRefl * pReturn + pJet, -2.0, 2.0);

        boreFwd_.push(pFwd);
        double pAtFar = boreFwd_.read(legDelay);
        if (valvePass_ != 1.0)
            pAtFar *= valvePass_;

        // Open far-end radiation split: low freq reflect with -1, high freq radiate out
        bellLp_ = physix_rt::flushDenormal(bellLp_ + bellAlpha * (pAtFar - bellLp_));
        const double bellHighPass = pAtFar - bellLp_;

        double farRefl = noteHeld_ ? -0.945 : -0.84;
        boreRev_.push(farRefl * bellLp_);

        // Flute radiates from both embouchure and far end/toneholes
        const double rawRad = 0.62 * bellHighPass + 0.44 * bellLp_ + 0.14 * pJet;
        const double warmAlpha = getWarmAlphaCached(std::min(3600.0 + 3800.0 * fb, 0.42 * fs_));
        warmLp_ = physix_rt::flushDenormal(warmLp_ + warmAlpha * (rawRad - warmLp_));

        lastBoreP_   = jet_.getBorePressure();
        lastLipDisp_ = jet_.getJetDisplacement();
        return warmLp_ * 1.15;
    }

    double fs_        = 48000.0;
    int    midiNote_  = 60;
    double intonation_   = 1.0;
    double itBp1_ = 0.0, itBp2_ = 0.0, itPrev_ = 0.0, itSinceCross_ = -1.0, itLastFrac_ = 0.0;
    std::array<double, 128> learnedIntonation_ = [] { std::array<double, 128> a{}; a.fill(1.0); return a; }();
    double targetF0_  = 261.63;
    double currentF0_ = 261.63;
    double velocity_  = 0.75;
    bool   noteHeld_  = false;

    BrassPlayerProfile profile_{};
    uint32_t rng_ = 13579u;

    FractionalDelayLine boreFwd_;
    FractionalDelayLine radDelay_;     // trumpet radiated-wave steepening (<= 1.2 ms)
    double radDel_ = 0.0, radLp_ = 0.0, cachedRadFc_ = -1.0, cachedRadAlpha_ = 0.0;
    FractionalDelayLine boreRev_;
    TongueValve         tongue_;
    LipReedExciter      lip_;
    SingleReedExciter   reed_;
    AirJetExciter       jet_;

    std::array<double, kBellSections> klFwd_{};
    std::array<double, kBellSections> klRev_{};

    double bellLp_      = 0.0;
    double bellRadLp_   = 0.0;
    double boreDcPole_  = 0.9992;
    double outDcPole_   = 0.9965;
    double noiseLpAlpha_ = 0.22;
    double energyPole_  = 0.993;
    double attackBurstDecay_ = 0.9988;
    double vibEnvAlpha_ = 0.000065;
    double reedAlpha_   = 0.36;
    double reedPole_    = 0.64;
    double cachedAttSec_ = -1.0;
    double attackAlpha_  = 0.001;
    double cachedRelSec_ = -1.0;
    double releaseAlpha_ = 0.001;
    double cachedGlideSec_ = -1.0;
    double glideAlpha_   = 0.001;
    double cachedItF0_   = -1.0;
    double cachedItG_    = 0.01;
    double cachedItA1_   = 0.9;
    double cachedBellFc_ = -1.0;
    double cachedBellAlpha_ = 0.2;
    double cachedWarmFc_ = -1.0;
    double cachedWarmAlpha_ = 0.3;
    double cachedPhaseF0_ = -1.0;
    double cachedPhasePole_ = -1.0;
    double cachedBellPhaseDelay_ = 1.0;
    double cachedReedPhaseF0_ = -1.0;
    double cachedReedPhaseDelay_ = 1.0;
    double boreDcX_     = 0.0;
    double boreDcY_     = 0.0;
    double outDcX_      = 0.0;
    double outDcY_      = 0.0;
    double warmLp_      = 0.0;
    double noiseLp_     = 0.0;
    double breathEnv_   = 0.0;
    double attackBurst_ = 0.0;
    double vibPhase_    = 0.0;
    double driftPhase_  = 0.0;
    static constexpr size_t kHumBands = 3;
    static constexpr std::array<double, kHumBands> kHumHz = { 0.7, 5.0, 20.0 };
    std::array<double, kHumBands> humAlpha_{}, humNorm_{}, humPitch_{}, humAir_{}, humLip_{};
    uint32_t humRng_ = 0x1234567u;
    bool   humanised_ = false;
    double tongueTimeScale_ = 1.0;   // the light "d" touch's time, by tube length (trumpet 1)   // the last noteOn drew human variation (trumpet)
    double humVibDepth_ = 1.0, humVibRate_ = 1.0, humNoteCents_ = 0.0, humNoteCentsCur_ = 0.0;
    int    humVibWait_ = 0;
    double humFade_ = 1.0, humFadeAlpha_ = 0.0, humNoteAir_ = 0.0, humNoteAirCur_ = 0.0;
    double humWhite() noexcept
    {
        humRng_ ^= humRng_ << 13; humRng_ ^= humRng_ >> 17; humRng_ ^= humRng_ << 5;
        return static_cast<double>(humRng_ >> 8) * (2.0 / 16777216.0) - 1.0;
    }
    void seedHumanise() noexcept
    {
        humRng_ = (profile_.rngSeed * 2246822519u) ^ 0x9E3779B9u;
        if (humRng_ == 0u) humRng_ = 0x1234567u;
    }
    double humUniform() noexcept { return 0.5 * (humWhite() + 1.0); }
    // How much of the air and lip wobble a note gets: full from G5 up, a quarter at C4 and below.
    double humRegisterDepth() const noexcept
    {
        return std::clamp(0.25 + 0.75 * (static_cast<double>(midiNote_) - 60.0) / 19.0, 0.25, 1.0);
    }
    double vibEnv_      = 0.0;
    int    onsetWait_   = 0;
    double energy_      = 0.0;
    double lastBoreP_   = 0.0;
    double lastLipDisp_ = 0.0;

    // Articulation state (latched per note)
    ArtVector art_ = kNeutralArt;
    int64_t noteClock_      = 0;
    int64_t gateSamples_    = 0;
    int64_t gestureSamples_ = 0;
    int64_t gestureTotal_   = 0;
    double  gestureBend_    = 0.0;
    double  gestureULast_   = 0.0;
    bool    prePending_     = false;   // breath pre-pressure still to be applied (after the onset stagger)
    double  tonguePre_      = 0.0;     // breath level waiting behind the tongue at the attack
    double  tongueDepth_    = 0.0;     // how far the tongue closes for the attack
    double  tongueOpenSec_  = 0.012;   // how fast it lets go
    double  noteStop_       = 0.0;     // how soon the tongue ends the note (0 never .. 1 at once)
    double  stopSlowSec_    = 1.0;     // the slowest tongue return: 8 release times
    double  accentState_    = 0.0;
    double  accentPole_     = 0.999;
    double  susLevel_       = 1.0;
    double  swellState_     = 0.0;
    double  swellPole_      = 0.9999;
    double  attackMul_      = 1.0;     // breath ramp time against the Attack knob
    double  burstLevel_     = 1.0;
    double  tongueExcess_   = 0.0;
    bool    shapedEnv_      = false;
    double  levelGain_      = 1.0;
    double  fadeGain_       = 1.0;
    double  fadeAlpha_      = 0.0;
    bool    fading_         = false;
    double  scoopAmt_       = 0.0;
    int     transitLeft_    = 0;       // valve travel of a slur, samples left
    int     transitTotal_   = 1;
    double  transitLoss_    = 0.0;
    double  valvePass_      = 1.0;     // fraction of the bore wave the valves let through
    double  lipBend_        = 1.0;
    int64_t scoopTotal_     = 1;
    int64_t scoopHold_      = 0;
    double  kickCents_      = 0.0;
    double  settleCents_    = 0.0;
    double  kickPole_       = 0.99;
    double  settlePole_     = 0.999;
    bool    slurGlideActive_ = false;
    double  slurGlideAlpha_  = 0.01;
    double  cachedSlurGlideSec_ = -1.0;
    double  shakePhase_     = 0.0;
    double  flutterPhase_   = 0.0;
    double  growlPhase_     = 0.0;
    double  halfValve_      = 0.0;
    double  hvBore_         = 0.0;
    int     learnFreeze_    = 0;
    double  followAlpha_    = 0.001;
};

} // namespace physix_brass
