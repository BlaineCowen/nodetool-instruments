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

    void prepare(double sampleRate)
    {
        fs_ = std::max(8000.0, sampleRate);
        attackBurstDecay_ = physix_rt::expDecayPole(0.018, fs_);
        vibEnvAlpha_      = physix_rt::expSmoothAlpha(0.32, fs_);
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
        gapAlpha_         = physix_rt::expSmoothAlpha(0.0025, fs_);
        followAlpha_      = physix_rt::expSmoothAlpha(0.025, fs_);
        swellPole_        = physix_rt::expDecayPole(0.9, fs_);
        kickPole_         = physix_rt::expDecayPole(0.005, fs_);
        settlePole_       = physix_rt::expDecayPole(0.035, fs_);
        cachedSlurGlideSec_ = -1.0;
        const int maxDelay = static_cast<int>(fs_ / 28.0) + 128;
        boreFwd_.prepare(maxDelay);
        boreRev_.prepare(maxDelay);
        lip_.prepare(fs_);
        reed_.prepare(fs_);
        jet_.prepare(fs_);
        reset();
    }

    void reset()
    {
        boreFwd_.reset();
        boreRev_.reset();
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
        resetArticulationState();
        art_ = kNeutralArt;
    }

    void setPlayerProfile(const BrassPlayerProfile& profile) noexcept
    {
        profile_ = profile;
        rng_     = profile.rngSeed | 1u;
    }

    void noteOn(int midiNote, double velocity01, double startF0, const BrassParams& params,
                const ArtVector& art = kNeutralArt)
    {
        // Re-articulating a bore that is still sounding: a tongue harder than
        // neutral stops the air first (measured: about -20 dB for ~18 ms).
        const bool sounding = energy_ >= 1.0e-6;
        latchArticulation(art);
        noteClock_      = 0;
        gestureSamples_ = 0;
        relShorten_     = 0.0;
        slurGlideActive_ = false;
        kickCents_ = settleCents_ = 0.0;
        shakePhase_ = flutterPhase_ = growlPhase_ = 0.0;
        scoopSemi_  = -5.0 * std::clamp(art[kArtScoop], 0.0, 1.0);
        scoopTotal_ = std::max<int64_t>(1, static_cast<int64_t>((0.08 + 0.17 * std::clamp(art[kArtScoop], 0.0, 1.0)) * fs_));
        // Hold the bottom of the scoop while the note speaks, so the bend is heard.
        scoopHold_  = static_cast<int64_t>(0.8 * params.attackSec * attMul_ * fs_);
        if (sounding && tongueExcess_ > 0.0)
        {
            gapSamples_   = std::max(1, static_cast<int>(tongueExcess_ * 0.018 * fs_));
            gapFloor_     = std::pow(0.1, tongueExcess_);
            pendingBurst_ = burstLevel_;
        }
        else
        {
            gapSamples_ = 0;
        }

        midiNote_   = midiNote;
        velocity_   = std::clamp(velocity01, 0.08, 1.0);
        targetF0_   = 440.0 * std::pow(2.0, (static_cast<double>(midiNote) - 69.0) / 12.0);
        if (startF0 > 25.0 && params.slideGlideSec > 0.002)
            currentF0_ = startF0;
        else
            currentF0_ = targetF0_;

        // Intonation loop: start from what this voice learned for the note last time.
        intonation_     = learnedIntonation_[static_cast<size_t>(std::clamp(midiNote, 0, 127))];
        itBp1_ = itBp2_ = 0.0;
        itPrev_         = 0.0;
        itSinceCross_   = -1.0;

        noteHeld_    = true;
        vibEnv_      = 0.0;
        vibPhase_    = profile_.vibStartPhase;
        driftPhase_  = profile_.vibStartPhase * 0.67;
        if (gapSamples_ == 0)
            attackBurst_ = burstLevel_;   // otherwise the burst fires when the tongue releases

        const double spread = std::clamp(params.ensembleSpread, 0.0, 1.0);
        onsetWait_ = static_cast<int>(profile_.attackDelaySec * spread * fs_);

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

    // Lip slur onto a new note on the SAME bore: no new voice, breath carries
    // through. Legato sets how much the air dips (-20 dB tongued .. -3 dB slur,
    // measured on real players); glide sets the pitch path (6 ms jump with a
    // measured overshoot .. smeared 250 ms portamento).
    void slurTo(int midiNote, double velocity01, const ArtVector& art)
    {
        const double prevF0 = targetF0_;
        latchArticulation(art);
        const double l = std::clamp(art[kArtLegato], 0.0, 1.0);
        const double g = std::clamp(art[kArtGlide], 0.0, 1.0);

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
        kickCents_   = dir * std::min(100.0, 25.0 * std::abs(interval)) * (1.0 - g);
        settleCents_ = dir * 15.0 * (1.0 - g);

        const double glideSec = 0.006 * std::pow(0.25 / 0.006, g);
        if (std::abs(glideSec - cachedSlurGlideSec_) > 1.0e-9)
        {
            cachedSlurGlideSec_ = glideSec;
            slurGlideAlpha_     = physix_rt::expSmoothAlpha(glideSec, fs_);
        }
        slurGlideActive_ = true;

        // At low legato the change is articulated by the tongue setting (same floor as
        // a tongued repeat); at full legato only the air dip of a lip slur is left.
        const double tongueFloorDb = std::min(-7.0, -20.0 * tongueExcess_);
        gapSamples_   = std::max(1, static_cast<int>((0.018 + (0.012 - 0.018) * l) * fs_));
        gapFloor_     = std::pow(10.0, (tongueFloorDb + (-7.0 - tongueFloorDb) * l) / 20.0);   // -7 dB reads ~-3 dB
        pendingBurst_ = burstLevel_ + (0.35 - burstLevel_) * l;

        noteHeld_       = true;
        noteClock_      = 0;
        gestureSamples_ = 0;
        relShorten_     = 0.0;
        scoopSemi_      = 0.0;
    }

    // A new tongued note stops this (releasing) note: the tongue cuts the air.
    void tongueStop(double amount) noexcept
    {
        if (!noteHeld_)
            relShorten_ = std::max(relShorten_, std::clamp(amount, 0.0, 1.0));
    }

    bool isGesturing() const noexcept { return gestureSamples_ > 0; }

    // The next note of the line interrupts a fall/doit still in progress.
    void cutGesture() noexcept
    {
        if (gestureSamples_ > 0)
        {
            gestureSamples_ = 0;
            noteHeld_       = false;
            relShorten_     = std::max(relShorten_, 0.6);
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
                noteHeld_ = false;
        }

        // 1. Breath pressure envelope (expressive brass/woodwind attack & release; cached exp)
        const bool active      = noteHeld_ && (onsetWait_ == 0);
        double targetEnv = active ? 1.0 : 0.0;
        bool gapping = false;
        if (active)
        {
            if (accentState_ != 0.0 || susLevel_ != 1.0)
            {
                targetEnv = susLevel_ + accentState_;
                accentState_ = physix_rt::flushDenormal(accentState_ * accentPole_);
            }
            if (swellState_ > 0.0)
            {
                targetEnv *= 1.0 - swellState_;
                swellState_ = physix_rt::flushDenormal(swellState_ * swellPole_);
            }
            if (gestureTotal_ > 0 && gestureSamples_ > 0)
                targetEnv *= 1.0 - gestureU * gestureU;
            if (gapSamples_ > 0)
            {
                targetEnv *= gapFloor_;
                gapping = true;
                if (--gapSamples_ == 0)
                    attackBurst_ = pendingBurst_;   // the tongue releases: consonant burst
            }
        }
        double envAlpha = 0.0;
        if (gapping)
        {
            envAlpha = gapAlpha_;
        }
        else if (targetEnv > breathEnv_)
        {
            const double attSec = std::max(0.008, params.attackSec * attMul_ * (0.85 + 0.30 * spread));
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
            double relSec = std::max(0.025, params.releaseSec);
            if (relShorten_ > 0.0)
                relSec = std::max(0.008, relSec * std::pow(std::min(1.0, 0.012 / relSec), relShorten_));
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
        const double vibTarget = noteHeld_ ? 1.0 : 0.0;
        vibEnv_ = physix_rt::flushDenormal(vibEnv_ + vibEnvAlpha_ * (vibTarget - vibEnv_));
        vibPhase_   += kTwoPi * (params.vibratoRate * profile_.vibRateScale) / fs_;
        if (vibPhase_ > kTwoPi) vibPhase_ -= kTwoPi;
        driftPhase_ += kTwoPi * profile_.driftRateHz / fs_;
        if (driftPhase_ > kTwoPi) driftPhase_ -= kTwoPi;

        const double slowDriftCents = std::sin(driftPhase_) * 2.4 * spread;
        const double totalCents     = profile_.detuneCents * spread + slowDriftCents;
        const double vibDepth       = params.vibratoDepth * art_[kArtVibrato];
        const double vibSemi        = (vibDepth > 1.0e-6 && vibEnv_ > 1.0e-6)
                                          ? (std::sin(vibPhase_) * vibDepth * vibEnv_)
                                          : 0.0;

        // Articulation pitch gestures (semitones on top of vibrato and drift)
        double extraSemi   = 0.0;
        double pressureMul = 1.0;
        double noiseMul    = 1.0;
        bool   pitchMoving = false;
        if (scoopSemi_ != 0.0)
        {
            // Lip up from below along a smooth (1-u)^2 curve, landing exactly on time.
            const double u = std::clamp(static_cast<double>(noteClock_ - scoopHold_) / static_cast<double>(scoopTotal_), 0.0, 1.0);
            extraSemi += scoopSemi_ * (1.0 - u) * (1.0 - u);
            if (u >= 1.0) scoopSemi_ = 0.0;
            pitchMoving = true;
        }
        if (kickCents_ != 0.0 || settleCents_ != 0.0)
        {
            extraSemi += 0.01 * (kickCents_ + settleCents_);
            kickCents_   = std::abs(kickCents_)   < 1.0e-3 ? 0.0 : kickCents_ * kickPole_;
            settleCents_ = std::abs(settleCents_) < 1.0e-3 ? 0.0 : settleCents_ * settlePole_;
            pitchMoving = true;
        }
        if (gestureTotal_ > 0 && (gestureSamples_ > 0 || !noteHeld_))
        {
            const double u = noteHeld_ ? gestureU : gestureULast_;
            extraSemi += gestureBend_ < 0.0 ? -12.0 * (-gestureBend_) * std::pow(u, 1.8)
                                            :   7.0 * gestureBend_    * std::pow(u, 1.5);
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
            pressureMul *= (1.0 - 0.85 * flutter * closure) / (1.0 - 0.425 * flutter);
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
        if (halfValve_ > 1.0e-6)
        {
            extraSemi -= 0.35 * halfValve_;
            noiseMul  *= 1.0 + 3.0 * halfValve_;
        }
        if (live.bendSemis != 0.0)
            extraSemi += live.bendSemis;

        double semis = vibSemi + totalCents * 0.01;
        if (extraSemi != 0.0)
            semis += extraSemi;
        const double f0 = std::clamp(currentF0_ * std::exp2(semis * (1.0 / 12.0)),
                                     30.0, 3200.0);

        // 4. Resolve effective instrument profile (BrassEnsemble auto-voicing by register)
        WindInstrument effInst = params.instrument;
        if (effInst == WindInstrument::BrassEnsemble)
        {
            if (midiNote_ < 50)      effInst = WindInstrument::Trombone;
            else if (midiNote_ < 64) effInst = WindInstrument::FrenchHorn;
            else                     effInst = WindInstrument::Trumpet;
        }

        // Fast PRNG for organic breath turbulence (SR-invariant LP)
        rng_ = rng_ * 1664525u + 1013904223u;
        const double white = (static_cast<double>(rng_ & 0xFFFFu) / 32768.0) - 1.0;
        noiseLp_ = physix_rt::flushDenormal(noiseLp_ + noiseLpAlpha_ * (white - noiseLp_));
        double breathNoise = noiseLp_ * (0.45 + 1.35 * attackBurst_);
        if (noiseMul != 1.0)
            breathNoise *= noiseMul;

        // Subtle air-support swell
        const double airMod = 1.0 + 0.045 * std::cos(driftPhase_ * 1.15);
        double pMouth = std::clamp(params.breathPressure, 0.10, 1.40)
                      * (0.45 + 0.65 * velocity_) * breathEnv_ * airMod;
        if (pressureMul != 1.0 || live.dynamics != 1.0)
            pMouth = std::min(2.4, pMouth * pressureMul * live.dynamics);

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
        gapSamples_ = 0; gapFloor_ = 1.0; pendingBurst_ = 1.0;
        accentState_ = 0.0; susLevel_ = 1.0; swellState_ = 0.0;
        attMul_ = 1.0; burstLevel_ = 1.0; tongueExcess_ = 0.0; shapedEnv_ = false;
        relShorten_ = 0.0;
        scoopSemi_ = 0.0; kickCents_ = 0.0; settleCents_ = 0.0;
        slurGlideActive_ = false;
        shakePhase_ = flutterPhase_ = growlPhase_ = 0.0;
        halfValve_ = 0.0; learnFreeze_ = 0; gestureULast_ = 0.0; scoopTotal_ = 1; scoopHold_ = 0;
    }

    // Turn an articulation vector into this note's envelope and gesture state.
    // Every mapping is exact at the neutral point (factors of 1.0, offsets of 0).
    void latchArticulation(const ArtVector& art) noexcept
    {
        art_ = art;
        const double tongue = std::clamp(art[kArtTongue], 0.0, 1.0);
        tongueExcess_ = std::max(0.0, (tongue - 0.5) * 2.0);
        attMul_       = std::exp2((0.5 - tongue) * 2.6);   // 0.38x .. 2.5x the attack knob
        burstLevel_   = 2.0 * tongue;                      // consonant strength
        const double accent  = std::clamp(art[kArtAccent], 0.0, 1.0);
        const double sustain = std::clamp(art[kArtSustain], 0.05, 1.0);
        susLevel_    = sustain;
        accentState_ = (1.0 + 0.8 * accent) - sustain;     // decays to the sustain level
        if (accentState_ != 0.0)
            accentPole_ = physix_rt::expDecayPole(0.10 + 0.25 * sustain, fs_);
        swellState_  = 0.6 * std::clamp(art[kArtSwell], 0.0, 1.0);
        shapedEnv_   = accentState_ != 0.0 || sustain != 1.0 || swellState_ > 0.0;
        const double len = std::clamp(art[kArtLength], 0.0, 1.0);
        gateSamples_ = len > 1.0e-6 ? static_cast<int64_t>(0.05 * std::pow(len, -1.5) * fs_) : 0;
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
        relShorten_ = std::clamp(art_[kArtLength] + std::min(1.0, 1.6 * tongueExcess_) * shortHeld, 0.0, 1.0);
        if (std::abs(gestureBend_) > 1.0e-6)
        {
            gestureTotal_   = std::max<int64_t>(1, static_cast<int64_t>(std::abs(gestureBend_) * 0.7 * fs_));
            gestureSamples_ = gestureTotal_;
            shapedEnv_      = true;
        }
        else
        {
            noteHeld_ = false;
        }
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
    };

    static HornGeometry geometryForBrass(WindInstrument inst, double flareBright) noexcept
    {
        const double fb = std::clamp(flareBright, 0.05, 1.0);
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
        const auto geom = geometryForBrass(inst, params.flareBright);

        // Bell reflection low-pass cutoff (cached exp & phase delay)
        // Half valve: a partly closed valve is a lossy, darker bore.
        const double hvBell   = halfValve_ > 1.0e-6 ? 1.0 - 0.45 * halfValve_ : 1.0;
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
                                             geom.lipQ, geom.zBore, geom.lipWidth, breathNoise);

        // 3. Nonlinear brassy wave steepening (Cuivré) at loud blowing pressures
        const double pPlus = lip_.applyCuivreSteepening(pPlusRaw, pMouth, params.flareBright, params.cuivreDrive);

        // 4. Push forward pressure wave into the main fractional slide/valve bore
        boreFwd_.push(pPlus);
        double pIntoBell = boreFwd_.read(halfDelay);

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
        if (halfValve_ > 1.0e-6) reflGain *= 1.0 - 0.07 * halfValve_;
        const double boreDc = physix_rt::flushDenormal(bellLp_ - boreDcX_ + boreDcPole_ * boreDcY_);
        boreDcX_ = bellLp_;
        boreDcY_ = boreDc;
        nextRev[kBellSections - 1] = reflGain * boreDc;

        const double pOutOfBell = klRev_[0];
        klFwd_ = nextFwd;
        klRev_ = nextRev;

        boreRev_.push(pOutOfBell);

        // Combine radiating bell high-pass with warm acoustic near-field body
        const double rawRad = 0.78 * bellHighPass + 0.34 * bellLp_;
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
        const double pAtBell = boreFwd_.read(legDelay);

        // Open cylindrical bell: low frequencies reflect with INVERTED polarity (-bellLp_),
        // creating pure odd harmonics (1, 3, 5, 7...)! High frequencies radiate out!
        bellLp_ = physix_rt::flushDenormal(bellLp_ + bellAlpha * (pAtBell - bellLp_));
        const double bellHighPass = pAtBell - bellLp_;

        double reflGain = noteHeld_ ? 0.935 : 0.84;
        if (halfValve_ > 1.0e-6) reflGain *= 1.0 - 0.07 * halfValve_;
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
        const double pAtFar = boreFwd_.read(legDelay);

        // Open far-end radiation split: low freq reflect with -1, high freq radiate out
        bellLp_ = physix_rt::flushDenormal(bellLp_ + bellAlpha * (pAtFar - bellLp_));
        const double bellHighPass = pAtFar - bellLp_;

        double farRefl = noteHeld_ ? -0.945 : -0.84;
        if (halfValve_ > 1.0e-6) farRefl *= 1.0 - 0.07 * halfValve_;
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
    FractionalDelayLine boreRev_;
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
    int     gapSamples_     = 0;
    double  gapFloor_       = 1.0;
    double  pendingBurst_   = 1.0;
    double  accentState_    = 0.0;
    double  accentPole_     = 0.999;
    double  susLevel_       = 1.0;
    double  swellState_     = 0.0;
    double  swellPole_      = 0.9999;
    double  attMul_         = 1.0;
    double  burstLevel_     = 1.0;
    double  tongueExcess_   = 0.0;
    bool    shapedEnv_      = false;
    double  relShorten_     = 0.0;
    double  scoopSemi_      = 0.0;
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
    int     learnFreeze_    = 0;
    double  gapAlpha_       = 0.1;
    double  followAlpha_    = 0.001;
};

} // namespace physix_brass
