#pragma once

#include "WebsterHornBore.h"
#include "../../../src/dsp/DspSafety.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string_view>
#include <vector>

namespace physix_brass
{

struct BrassPreset
{
    std::string_view name;
    WindInstrument   instrument     = WindInstrument::BrassEnsemble;
    float            breathPressure = 0.72f;
    float            lipTension     = 0.50f;
    float            flareBright    = 0.65f;
    float            ensembleSpread = 0.78f;
    float            attackSec      = 0.085f;
    float            releaseSec     = 0.22f;
    float            vibratoRate    = 5.2f;
    float            vibratoDepth   = 0.14f;
    float            slideGlideSec  = 0.035f;
    float            cuivreDrive    = 0.50f;
    float            roomMix        = 0.48f;
    float            masterGain     = 0.80f;
};

inline constexpr std::array<BrassPreset, 6> kBrassPresets = {{
    {
        "Symphonic Brass Ensemble",
        WindInstrument::BrassEnsemble,
        0.78f, 0.50f, 0.68f, 0.84f,
        0.090f, 0.28f, 5.0f, 0.12f,
        0.025f, 0.56f, 0.54f, 0.80f
    },
    {
        "Heroic French Horns",
        WindInstrument::FrenchHorn,
        0.74f, 0.44f, 0.52f, 0.78f,
        0.110f, 0.32f, 4.8f, 0.14f,
        0.030f, 0.46f, 0.58f, 0.82f
    },
    {
        "Orchestral Solo Trumpet",
        WindInstrument::Trumpet,
        0.84f, 0.58f, 0.82f, 0.12f,
        0.042f, 0.16f, 5.6f, 0.08f,   // vibrato 0.08 st: each note then varies it (WebsterHornBore)
        0.015f, 0.68f, 0.44f, 0.78f
    },
    {
        "Tenor Slide Trombone",
        WindInstrument::Trombone,
        0.80f, 0.46f, 0.66f, 0.20f,
        0.068f, 0.24f, 4.9f, 0.15f,
        0.125f, 0.62f, 0.48f, 0.80f
    },
    {
        "Warm Orchestral Clarinet",
        WindInstrument::Clarinet,
        0.66f, 0.52f, 0.56f, 0.14f,
        0.055f, 0.18f, 5.3f, 0.16f,
        0.018f, 0.22f, 0.46f, 0.84f
    },
    {
        "Concert Air-Jet Flute",
        WindInstrument::Flute,
        0.70f, 0.50f, 0.72f, 0.14f,
        0.060f, 0.19f, 5.5f, 0.22f,
        0.015f, 0.15f, 0.50f, 0.86f
    }
}};

struct BrassTelemetry
{
    int   activeVoices    = 0;
    int   lastMidiNote    = 60;
    float lipDisplacement = 0.0f;
    float borePressure    = 0.0f;
    int   articulationA   = kArtCustom; // effective A (keyswitch or parameter)
    int   articulationB   = kArtCustom;
    float articulationBlend = 0.0f;
    float muteMorph       = 0.0f;
    std::array<float, 128> scopeSamples{};
    std::array<float, 64>  pressureHistory{};
    std::array<float, 64>  lipHistory{};
};

// 8-Channel Walsh-Hadamard Symphonic Brass Concert Hall FDN (warm brass bloom & stage width)
class BrassConcertHallFdn
{
public:
    static constexpr int kOrder = 8;

    void prepare(double sampleRate)
    {
        fs_ = std::max(8000.0, sampleRate);
        static constexpr std::array<double, kOrder> kDelayMs = {
            24.7, 31.3, 38.9, 46.1, 53.7, 61.9, 69.3, 77.9
        };
        constexpr double targetRt60 = 2.25;
        for (size_t i = 0; i < kOrder; ++i)
        {
            const int smp = std::max(64, static_cast<int>(std::round(kDelayMs[i] * 0.001 * fs_)));
            delays_[i]  = smp;
            buf_[i].assign(static_cast<size_t>(smp + 8), 0.0);
            write_[i]   = 0;
            lp_[i]      = 0.0;
            gain_[i]    = std::pow(10.0, -3.0 * (kDelayMs[i] * 0.001) / targetRt60);
            lpCoeff_[i] = physix_rt::fdnLpFromRef48k(0.22 + 0.032 * static_cast<double>(i), fs_);
        }
        warmAlpha_ = 1.0 - std::exp(-kTwoPi * std::min(6200.0, 0.42 * fs_) / fs_);
        reset();
    }

    void reset()
    {
        for (size_t i = 0; i < kOrder; ++i)
        {
            std::fill(buf_[i].begin(), buf_[i].end(), 0.0);
            write_[i] = 0;
            lp_[i]    = 0.0;
        }
        warmL_ = 0.0;
        warmR_ = 0.0;
    }

    void process(double inL, double inR, double roomMix, double& outL, double& outR) noexcept
    {
        std::array<double, kOrder> x{};
        for (size_t i = 0; i < kOrder; ++i)
        {
            const int size = static_cast<int>(buf_[i].size());
            int rIdx = write_[i] - delays_[i];
            if (rIdx < 0) rIdx += size;
            const double d = buf_[i][static_cast<size_t>(rIdx)];
            lp_[i] = physix_rt::flushDenormal((1.0 - lpCoeff_[i]) * d + lpCoeff_[i] * lp_[i]);
            x[i]   = lp_[i] * gain_[i];
        }

        // Fast 8-point orthogonal Walsh-Hadamard transform
        auto butterfly = [](double& a, double& b) noexcept
        {
            const double s = a + b, d = a - b;
            a = s; b = d;
        };
        for (size_t i = 0; i < 8; i += 2) butterfly(x[i], x[i + 1]);
        for (size_t i = 0; i < 8; i += 4) { butterfly(x[i], x[i + 2]); butterfly(x[i + 1], x[i + 3]); }
        for (size_t i = 0; i < 4; ++i)    butterfly(x[i], x[i + 4]);

        constexpr double kNorm = 0.35355339059327376; // 1 / sqrt(8)
        double hallL = 0.0, hallR = 0.0;
        for (size_t i = 0; i < kOrder; ++i)
        {
            const double mixed = x[i] * kNorm;
            const double sign  = (i & 1) ? -1.0 : 1.0;
            const double feed  = ((i < 4) ? inL : inR) * 0.38 * sign;
            buf_[i][static_cast<size_t>(write_[i])] = mixed + feed;
            if (++write_[i] >= static_cast<int>(buf_[i].size()))
                write_[i] = 0;

            if (i < 4) hallL += mixed * sign;
            else       hallR += mixed * sign;
        }

        warmL_ = physix_rt::flushDenormal(warmL_ + warmAlpha_ * (hallL - warmL_));
        warmR_ = physix_rt::flushDenormal(warmR_ + warmAlpha_ * (hallR - warmR_));

        const double mix = std::clamp(roomMix, 0.0, 1.0);
        outL = inL + mix * warmL_ * 0.62;
        outR = inR + mix * warmR_ * 0.62;
    }

private:
    double fs_        = 48000.0;
    double warmAlpha_ = 0.35;
    double warmL_     = 0.0;
    double warmR_     = 0.0;

    std::array<std::vector<double>, kOrder> buf_{};
    std::array<int, kOrder>                 delays_{};
    std::array<int, kOrder>                 write_{};
    std::array<double, kOrder>              gain_{};
    std::array<double, kOrder>              lp_{};
    std::array<double, kOrder>              lpCoeff_{};
};

// Stereo mute model on the radiated sound: low cut -> formant peak -> high cut.
// Morphs continuously open -> straight -> cup -> harmon (see kMuteNodes), with
// a wah (plunger / stem hand) control. Coefficients follow the smoothed morph.
class MuteFilter
{
public:
    void prepare(double sampleRate)
    {
        fs_ = std::max(8000.0, sampleRate);
        reset();
    }

    void reset()
    {
        for (auto& c : st_) c.fill(0.0);
        counter_ = 0;
        lastMorph_ = lastWah_ = -1.0;
    }

    void process(double& l, double& r, double morph, double wah) noexcept
    {
        if ((counter_++ & 15) == 0 && (std::abs(morph - lastMorph_) > 1.0e-6 || std::abs(wah - lastWah_) > 1.0e-6))
        {
            lastMorph_ = morph;
            lastWah_   = wah;
            const auto m = muteAt(morph, wah);
            const double ny = 0.45 * fs_;
            setSvf(hp_, std::min(m.hpHz, ny), m.hpQ);
            pkA_ = std::pow(10.0, m.pkDb / 40.0);
            setSvf(pk_, std::min(m.pkHz, ny), m.pkQ * pkA_);   // bell: k = 1 / (Q * A)
            pkM_ = pk_.k * (pkA_ * pkA_ - 1.0);
            setSvf(lp_, std::min(m.lpHz, ny), m.lpQ);
            gain_ = std::pow(10.0, m.gainDb / 20.0);
        }
        l = run(l, 0);
        r = run(r, 1);
    }

private:
    struct Svf { double a1 = 0, a2 = 0, a3 = 0, k = 1; };

    void setSvf(Svf& f, double fc, double q) noexcept
    {
        const double g = std::tan(kPi * std::max(10.0, fc) / fs_);
        f.k  = 1.0 / std::max(0.1, q);
        f.a1 = 1.0 / (1.0 + g * (g + f.k));
        f.a2 = g * f.a1;
        f.a3 = g * f.a2;
    }

    // One TPT SVF tick; returns {band, low}; state s[0], s[1]
    static void tick(const Svf& f, double x, double* s, double& band, double& low) noexcept
    {
        const double v3 = x - s[1];
        const double v1 = f.a1 * s[0] + f.a2 * v3;
        const double v2 = s[1] + f.a2 * s[0] + f.a3 * v3;
        s[0] = physix_rt::flushDenormal(2.0 * v1 - s[0]);
        s[1] = physix_rt::flushDenormal(2.0 * v2 - s[1]);
        band = v1;
        low  = v2;
    }

    double run(double x, int ch) noexcept
    {
        double* s = st_[static_cast<size_t>(ch)].data();
        double b = 0, lo = 0;
        tick(hp_, x, s, b, lo);
        const double hp = x - hp_.k * b - lo;
        tick(pk_, hp, s + 2, b, lo);
        const double pk = hp + pkM_ * b;
        tick(lp_, pk, s + 4, b, lo);
        return lo * gain_;
    }

    double fs_ = 48000.0;
    Svf hp_, pk_, lp_;
    double pkA_ = 1.0, pkM_ = 0.0, gain_ = 1.0;
    std::array<std::array<double, 6>, 2> st_{};
    uint32_t counter_ = 0;
    double lastMorph_ = -1.0, lastWah_ = -1.0;
};

// ============================================================================
// 8-Voice Polyphonic Aeroacoustic Brass & Woodwind Synthesizer
// Each voice runs a 3-player brass/wind section (or 1-player solo when
// ensembleSpread < 0.25) with symphony stage panning into an 8-ch Hall FDN.
// ============================================================================
class BrassSynth
{
public:
    static constexpr int kMaxVoices       = 8;
    static constexpr int kPlayersPerVoice = 3;
    // A softened attack never goes below this tongue: a light "d" that only partly closes.
    static constexpr double kLightestTongue = 0.56;
    // A "d" within this time of the previous note's release carries on on the same bore.
    static constexpr double kDTongueGapSec  = 0.080;

    void prepare(double sampleRate)
    {
        fs_ = std::max(8000.0, sampleRate);
        declickPole_   = physix_rt::expDecayPole(0.005, fs_);
        ensembleAlpha_ = physix_rt::expSmoothAlpha(0.020, fs_);
        cachedSpread_  = -1.0;

        // 3-player brass desk profiles: center principal + flanking section players
        static constexpr std::array<BrassPlayerProfile, kPlayersPerVoice> kBaseProfiles = {{
            {  0.0, 1.00, 0.00, 0.000, 0.23, 0.50, 0x24681357u },
            { -5.8, 0.92, 2.09, 0.016, 0.29, 0.30, 0x75318642u },
            { +6.1, 1.09, 4.19, 0.028, 0.34, 0.70, 0x9A8B7C6Du }
        }};

        for (size_t vi = 0; vi < kMaxVoices; ++vi)
        {
            for (size_t pi = 0; pi < kPlayersPerVoice; ++pi)
            {
                auto prof = kBaseProfiles[pi];
                prof.vibStartPhase += static_cast<double>(vi) * 1.23;
                prof.rngSeed       ^= static_cast<uint32_t>(vi * 2654435761u);
                voices_[vi].players[pi].prepare(fs_);
                voices_[vi].players[pi].setPlayerProfile(prof);
            }
        }

        hall_.prepare(fs_);
        mute_.prepare(fs_);
        liveAlpha_ = physix_rt::expSmoothAlpha(0.010, fs_);
        reset();
    }

    void reset()
    {
        for (auto& v : voices_)
        {
            v.active        = false;
            v.keyHeld       = false;
            v.sustained     = false;
            v.midiNote      = -1;
            v.age           = 0;
            v.silentSamples = 0;
            v.lastOutL      = 0.0;
            v.lastOutR      = 0.0;
            v.declickL      = 0.0;
            v.declickR      = 0.0;
            for (auto& pl : v.players)
                pl.reset();
        }
        hall_.reset();
        mute_.reset();
        keyDown_.fill(false);
        keyStamp_.fill(0);
        stampCounter_ = 0;
        live_.dynamics = dynTarget_;
        live_.bendSemis = bendTarget_ * params_.bendRangeSemis;
        live_.shake = modTarget_[0]; live_.flutter = modTarget_[1];
        live_.growl = modTarget_[2]; live_.halfValve = modTarget_[3];
        expr_  = exprTarget_;
        dynGain_ = dynGainTarget_;
        muteS_ = muteTarget();
        wahS_  = wahTarget();
        sustainPedal_    = false;
        ensembleWeight_  = computeEnsembleTarget(params_.ensembleSpread);
        lastPlayedF0_    = 0.0;
        sampleClock_     = 0;
        lastNoteOnClock_ = 0;
        lastVoiceIdx_    = 0;
        scopeIdx_        = 0;
        histIdx_         = 0;
        scopeRing_.fill(0.0f);
        pressureRing_.fill(0.0f);
        lipRing_.fill(0.0f);
    }

    void setParameters(const BrassParams& p) noexcept
    {
        bool anyActive = false;
        for (const auto& v : voices_)
            if (v.active) { anyActive = true; break; }
        // Last touched wins: moving a parameter takes it back from keyswitch / CC.
        if (p.artA != params_.artA)            ksArt_   = -1;
        if (p.artBlend != params_.artBlend)    blendCC_ = -1.0;
        if (p.attackHardness != params_.attackHardness) attackCC_ = -1.0;
        if (p.muteMorph != params_.muteMorph)  muteCC_  = -1.0;
        if (p.wah != params_.wah)              wahCC_   = -1.0;
        params_ = p;
        if (!anyActive)
            ensembleWeight_ = computeEnsembleTarget(params_.ensembleSpread);
    }

    void setSustainPedal(bool down) noexcept
    {
        if (sustainPedal_ == down)
            return;
        sustainPedal_ = down;
        if (!down)
        {
            for (auto& v : voices_)
            {
                if (v.active && v.sustained && !v.keyHeld)
                {
                    v.sustained = false;
                    for (auto& pl : v.players)
                        pl.noteOff();
                }
            }
        }
    }

    void allNotesOff() noexcept
    {
        sustainPedal_ = false;
        keyDown_.fill(false);
        for (auto& v : voices_)
        {
            if (v.active)
            {
                v.keyHeld   = false;
                v.sustained = false;
                for (auto& pl : v.players)
                    pl.noteOff();
            }
        }
    }

    void noteOn(int midiNote, double velocity01)
    {
        if (isKeyswitch(midiNote))
        {
            ksArt_ = midiNote - params_.keyswitchBase;
            return;
        }
        midiNote = std::clamp(midiNote, 0, 127);
        keyDown_[static_cast<size_t>(midiNote)]  = true;
        keyStamp_[static_cast<size_t>(midiNote)] = ++stampCounter_;

        double softness = 0.0, lineTongue = 0.0;
        const ArtVector art = articulationFor(velocity01, &softness, &lineTongue);
        // Notes that start together (a chord) stay polyphonic and never glide or slur.
        const bool isChordNote = (sampleClock_ - lastNoteOnClock_) < static_cast<uint64_t>(0.040 * fs_);

        // Legato: exactly one held line -> slur on the same bore instead of a new voice.
        if (art[kArtLegato] > 1.0e-6 && !isChordNote)
        {
            int heldIdx = -1, heldCount = 0;
            for (int i = 0; i < kMaxVoices; ++i)
            {
                const auto& hv = voices_[static_cast<size_t>(i)];
                if (hv.active && hv.keyHeld) { ++heldCount; heldIdx = i; }
            }
            if (heldCount == 1 && voices_[static_cast<size_t>(heldIdx)].midiNote != midiNote
                && sameSection(voices_[static_cast<size_t>(heldIdx)].midiNote, midiNote))
            {
                lastNoteOnClock_ = sampleClock_;
                slurVoice(voices_[static_cast<size_t>(heldIdx)], midiNote, velocity01, art);
                lastVoiceIdx_ = heldIdx;
                return;
            }
        }

        // A "d" right after the previous note of the line (trumpet): the tongue only brushes the
        // air stream and the lips keep buzzing, so the note carries on on the same bore.
        if (softness > 0.0 && !isChordNote && lightTongueInstrument(params_.instrument))
        {
            int heldCount = 0, heldIdx = -1;
            for (int i = 0; i < kMaxVoices; ++i)
                if (voices_[static_cast<size_t>(i)].active && voices_[static_cast<size_t>(i)].keyHeld) { ++heldCount; heldIdx = i; }
            auto& rv = voices_[static_cast<size_t>(lastVoiceIdx_)];
            // The previous note was let go just before (detached), or is still held by a key the
            // player has not lifted yet (keys overlap when playing connected on a keyboard: as
            // separate voices the old note sounded on under the new one and nothing re-articulated).
            const bool justReleased = heldCount == 0 && !rv.keyHeld
                && sampleClock_ - rv.releaseClock <= static_cast<uint64_t>(kDTongueGapSec * fs_);
            const bool overlapped = heldCount == 1 && heldIdx == lastVoiceIdx_ && rv.keyHeld && rv.midiNote != midiNote;
            if ((justReleased || overlapped) && rv.active && !rv.sustained
                && rv.players[0].getEnergy() >= 1.0e-6 && !rv.players[0].isGesturing())
            {
                lastNoteOnClock_ = sampleClock_;
                rv.midiNote  = midiNote;
                rv.keyHeld   = true;
                rv.sustained = false;
                rv.velocity  = velocity01;
                rv.art       = art;
                for (auto& pl : rv.players)
                    pl.tongueTo(midiNote, pressureVelocity(velocity01), art, softness, lineTongue);
                lastPlayedF0_ = 440.0 * std::pow(2.0, (static_cast<double>(midiNote) - 69.0) / 12.0);
                return;
            }
        }

        // A tongued note stops whatever is still ringing from the previous note.
        const double tongueExcess = std::max(0.0, (art[kArtTongue] - 0.5) * 2.0);
        // Only the previous note of the line, never unrelated chord tails.
        bool lineSounding = false;
        if (!isChordNote)
        {
            auto& rv = voices_[static_cast<size_t>(lastVoiceIdx_)];
            if (rv.active && !rv.keyHeld && !rv.sustained)
            {
                lineSounding = tongueExcess > 0.0 && rv.midiNote != midiNote && rv.players[0].getEnergy() >= 1.0e-6;
                for (auto& pl : rv.players)
                {
                    pl.cutGesture();   // the next note interrupts a fall / doit
                    if (tongueExcess > 0.0)
                        pl.tongueStop(tongueExcess);
                }
            }
        }

        int idx = -1;
        for (int i = 0; i < kMaxVoices; ++i)
        {
            if (voices_[static_cast<size_t>(i)].active && voices_[static_cast<size_t>(i)].midiNote == midiNote)
            {
                idx = i;
                break;
            }
        }
        if (idx < 0)
        {
            for (int i = 0; i < kMaxVoices; ++i)
            {
                if (!voices_[static_cast<size_t>(i)].active)
                {
                    idx = i;
                    break;
                }
            }
        }
        if (idx < 0)
        {
            uint64_t oldest = 0;
            idx = 0;
            for (int i = 0; i < kMaxVoices; ++i)
            {
                if (voices_[static_cast<size_t>(i)].age >= oldest)
                {
                    oldest = voices_[static_cast<size_t>(i)].age;
                    idx = i;
                }
            }
        }

        auto& v = voices_[static_cast<size_t>(idx)];
        const bool stealing = v.active && (v.midiNote != midiNote);
        if (stealing)
        {
            v.declickL += v.lastOutL;
            v.declickR += v.lastOutR;
        }
        v.active        = true;
        v.keyHeld       = true;
        v.sustained     = false;
        v.midiNote      = midiNote;
        v.age           = 0;
        v.silentSamples = 0;
        v.velocity      = velocity01;

        // Symphony orchestra brass & woodwind stage seating:
        // Horns back-left (0.32), Woodwinds center-left/center (0.44..0.54),
        // Trumpets back-center-right (0.60), Trombones back-right (0.72).
        double sectionCenter = 0.50;
        switch (params_.instrument)
        {
            case WindInstrument::BrassEnsemble:
                if (midiNote < 50)      sectionCenter = 0.70; // Trombones / Low Brass
                else if (midiNote < 64) sectionCenter = 0.34; // French Horns
                else                    sectionCenter = 0.58; // Trumpets
                break;
            case WindInstrument::FrenchHorn: sectionCenter = 0.34; break;
            case WindInstrument::Trumpet:    sectionCenter = 0.58; break;
            case WindInstrument::Trombone:   sectionCenter = 0.68; break;
            case WindInstrument::Clarinet:   sectionCenter = 0.44; break;
            case WindInstrument::Flute:      sectionCenter = 0.48; break;
        }
        v.sectionPanCenter = sectionCenter;
        updateVoicePan(v, std::clamp(params_.ensembleSpread, 0.0, 1.0));

        // Portamento only for melodic lines: notes that start together (a chord)
        // must not glide from each other's pitch.
        lastNoteOnClock_ = sampleClock_;
        const double startF0 = (lastPlayedF0_ > 25.0 && !isChordNote) ? lastPlayedF0_ : 0.0;
        v.art = art;
        for (auto& pl : v.players)
            pl.noteOn(midiNote, pressureVelocity(velocity01), startF0, params_, art, lineSounding);

        lastPlayedF0_ = 440.0 * std::pow(2.0, (static_cast<double>(midiNote) - 69.0) / 12.0);
        lastVoiceIdx_ = idx;
    }

    void noteOff(int midiNote)
    {
        if (isKeyswitch(midiNote))
            return;
        midiNote = std::clamp(midiNote, 0, 127);
        keyDown_[static_cast<size_t>(midiNote)] = false;
        for (auto& v : voices_)
        {
            if (v.active && v.midiNote == midiNote)
            {
                // Releasing the top of a legato pair slurs back to the key still held.
                if (v.keyHeld && v.art[kArtLegato] > 1.0e-6 && !sustainPedal_)
                {
                    const int back = mostRecentUnvoicedKey();
                    if (back >= 0 && sameSection(v.midiNote, back))
                    {
                        slurVoice(v, back, v.velocity, v.art);
                        continue;
                    }
                }
                v.keyHeld = false;
                v.releaseClock = sampleClock_;
                if (sustainPedal_)
                {
                    v.sustained = true;
                }
                else
                {
                    v.sustained = false;
                    for (auto& pl : v.players)
                        pl.noteOff();
                }
            }
        }
    }

    // MIDI CC map: 1/2 dynamics (breath pressure), 11 expression, 21 A->B blend,
    // 22 mute morph, 23 wah, 24 flutter, 25 shake, 26 growl, 27 half valve, 28 attack hardness.
    void controller(int cc, int value) noexcept
    {
        const double v = std::clamp(value, 0, 127) / 127.0;
        switch (cc)
        {
            case 1: case 2:
                // Dynamics = breath pressure (timbre) + loudness. The lip model alone only
                // spans ~6 dB, a real trumpet pp..ff ~30 dB. CC 100 is unity on both.
                dynTarget_     = 0.35 + 0.85 * v;
                dynGainTarget_ = v < 100.0 / 127.0 ? std::pow(10.0, -24.0 * (1.0 - v * 127.0 / 100.0) / 20.0)
                                                   : std::pow(10.0, 2.0 * (v * 127.0 - 100.0) / 27.0 / 20.0);
                break;
            case 11: exprTarget_ = v; break;
            case 21: blendCC_ = v; break;
            case 22: muteCC_  = v; break;
            case 23: wahCC_   = v; break;
            case 24: modTarget_[1] = v; break;
            case 25: modTarget_[0] = v; break;
            case 26: modTarget_[2] = v; break;
            case 27: modTarget_[3] = v; break;
            case 28: attackCC_ = v; break;   // attack hardness: 64 = as played
            case 121: // Reset All Controllers: back to "untouched" (parameters rule again)
                dynTarget_ = 1.0; dynGainTarget_ = 1.0; exprTarget_ = 1.0; bendTarget_ = 0.0;
                modTarget_.fill(0.0);
                blendCC_ = muteCC_ = wahCC_ = attackCC_ = -1.0;
                break;
            default: break;
        }
    }

    // Pitch wheel, normalised -1 .. +1 (range: params.bendRangeSemis).
    void pitchBend(double norm) noexcept { bendTarget_ = std::clamp(norm, -1.0, 1.0); }

    int currentArticulationA() const noexcept { return effectiveA(); }

    void renderSample(float& outL, float& outR) noexcept
    {
        ++sampleClock_;
        double stageL = 0.0;
        double stageR = 0.0;
        const double spread = std::clamp(params_.ensembleSpread, 0.0, 1.0);
        if (std::abs(spread - cachedSpread_) > 1.0e-5)
        {
            cachedSpread_ = spread;
            for (auto& v : voices_)
                updateVoicePan(v, spread);
        }

        // Smooth solo <-> 3-player ensemble crossfade across ensembleSpread in [0.15 .. 0.35] (zero click at 0.25!)
        const double ensTarget = computeEnsembleTarget(spread);
        ensembleWeight_ += ensembleAlpha_ * (ensTarget - ensembleWeight_);
        const bool   runFlankers = (ensembleWeight_ > 1.0e-5);
        const int    numActive   = runFlankers ? kPlayersPerVoice : 1;
        const double leadGain    = 0.92 + ensembleWeight_ * (0.58 - 0.92);
        const double flankGain   = ensembleWeight_ * 0.58;

        // Smooth the real-time MIDI controls (exactly idle when untouched).
        live_.dynamics  += liveAlpha_ * (dynTarget_ - live_.dynamics);
        live_.bendSemis += liveAlpha_ * (bendTarget_ * params_.bendRangeSemis - live_.bendSemis);
        live_.shake     += liveAlpha_ * (modTarget_[0] - live_.shake);
        live_.flutter   += liveAlpha_ * (modTarget_[1] - live_.flutter);
        live_.growl     += liveAlpha_ * (modTarget_[2] - live_.growl);
        live_.halfValve += liveAlpha_ * (modTarget_[3] - live_.halfValve);
        expr_  += liveAlpha_ * (exprTarget_ - expr_);
        dynGain_ += liveAlpha_ * (dynGainTarget_ - dynGain_);
        muteS_ += liveAlpha_ * (muteTarget() - muteS_);
        wahS_  += liveAlpha_ * (wahTarget() - wahS_);
        snapIdle(live_.dynamics, dynTarget_);
        snapIdle(live_.bendSemis, bendTarget_ * params_.bendRangeSemis);
        snapIdle(live_.shake, modTarget_[0]);
        snapIdle(live_.flutter, modTarget_[1]);
        snapIdle(live_.growl, modTarget_[2]);
        snapIdle(live_.halfValve, modTarget_[3]);
        snapIdle(expr_, exprTarget_);
        snapIdle(dynGain_, dynGainTarget_);
        snapIdle(muteS_, muteTarget());
        snapIdle(wahS_, wahTarget());

        for (auto& v : voices_)
        {
            if (!v.active)
                continue;
            ++v.age;

            bool   anyHeld   = false;
            double maxEnv    = 0.0;
            double maxEnergy = 0.0;
            double vL        = 0.0;
            double vR        = 0.0;

            for (int pi = 0; pi < numActive; ++pi)
            {
                const size_t psi = static_cast<size_t>(pi);
                auto& pl = v.players[psi];
                const double s = pl.step(params_, live_);
                if (!std::isfinite(s))
                {
                    pl.reset();
                    continue;
                }

                const double pGain = (pi == 0) ? leadGain : flankGain;
                vL += s * pGain * v.panL[psi];
                vR += s * pGain * v.panR[psi];

                anyHeld   = anyHeld || pl.isHeld();
                maxEnv    = std::max(maxEnv, pl.getBreathEnv());
                maxEnergy = std::max(maxEnergy, pl.getEnergy());
            }

            if (std::abs(v.declickL) > 1.0e-7 || std::abs(v.declickR) > 1.0e-7)
            {
                vL += v.declickL;
                vR += v.declickR;
                v.declickL *= declickPole_;
                v.declickR *= declickPole_;
            }
            else
            {
                v.declickL = 0.0;
                v.declickR = 0.0;
            }
            v.lastOutL = vL;
            v.lastOutR = vR;
            stageL += vL;
            stageR += vR;

            if (!anyHeld && maxEnv < 1.0e-3 && maxEnergy < 1.0e-8)
            {
                if (++v.silentSamples > static_cast<uint64_t>(0.22 * fs_))
                    v.active = false;
            }
            else
            {
                v.silentSamples = 0;
            }
        }

        if (muteS_ > 1.0e-6 || wahS_ < 1.0 - 1.0e-6)
            mute_.process(stageL, stageR, muteS_, wahS_);
        if (expr_ != 1.0 || dynGain_ != 1.0)
        {
            stageL *= expr_ * dynGain_;
            stageR *= expr_ * dynGain_;
        }

        double hallL = 0.0, hallR = 0.0;
        hall_.process(stageL, stageR, params_.roomMix, hallL, hallR);

        const double gain = std::clamp(params_.masterGain, 0.0, 2.0) * 0.52;
        auto softLimit = [](double x) noexcept -> float
        {
            constexpr double kThresh = 0.84;
            constexpr double kKnee   = 0.15;
            const double ax = std::abs(x);
            if (ax <= kThresh) return static_cast<float>(x);
            const double lim = kThresh + kKnee * std::tanh((ax - kThresh) / kKnee);
            return static_cast<float>(x >= 0.0 ? lim : -lim);
        };

        outL = softLimit(hallL * gain);
        outR = softLimit(hallR * gain);

        scopeRing_[static_cast<size_t>(scopeIdx_)] = 0.5f * (outL + outR);
        scopeIdx_ = (scopeIdx_ + 1) & 127;

        if ((scopeIdx_ & 3) == 0)
        {
            const auto& pl = voices_[static_cast<size_t>(lastVoiceIdx_)].players[0];
            pressureRing_[static_cast<size_t>(histIdx_)] = static_cast<float>(pl.getLastBorePressure());
            lipRing_[static_cast<size_t>(histIdx_)]      = static_cast<float>(pl.getLastLipDisp());
            histIdx_ = (histIdx_ + 1) & 63;
        }
    }

    BrassTelemetry captureTelemetry() const noexcept
    {
        BrassTelemetry t;
        for (const auto& v : voices_)
            if (v.active)
                ++t.activeVoices;

        const auto& lv = voices_[static_cast<size_t>(lastVoiceIdx_)];
        t.lastMidiNote    = lv.midiNote >= 24 ? lv.midiNote : 60;
        t.lipDisplacement = static_cast<float>(lv.players[0].getLastLipDisp());
        t.borePressure    = static_cast<float>(lv.players[0].getLastBorePressure());
        t.articulationA     = effectiveA();
        t.articulationB     = std::clamp(params_.artB, 0, kNumNamedArts - 1);
        t.articulationBlend = static_cast<float>(blendCC_ >= 0.0 ? blendCC_ : params_.artBlend);
        t.muteMorph         = static_cast<float>(muteS_);

        for (int i = 0; i < 128; ++i)
            t.scopeSamples[static_cast<size_t>(i)] = scopeRing_[static_cast<size_t>((scopeIdx_ + i) & 127)];
        for (int i = 0; i < 64; ++i)
        {
            const size_t idx = static_cast<size_t>((histIdx_ + i) & 63);
            t.pressureHistory[static_cast<size_t>(i)] = pressureRing_[idx];
            t.lipHistory[static_cast<size_t>(i)]      = lipRing_[idx];
        }
        return t;
    }

private:
    struct Voice
    {
        bool     active           = false;
        bool     keyHeld          = false;
        bool     sustained        = false;
        int      midiNote         = -1;
        uint64_t age              = 0;
        uint64_t silentSamples    = 0;
        uint64_t releaseClock     = 0;   // sampleClock_ at the key's release
        double   sectionPanCenter = 0.50;
        double   lastOutL         = 0.0;
        double   lastOutR         = 0.0;
        double   declickL         = 0.0;
        double   declickR         = 0.0;
        double   velocity         = 0.75;
        ArtVector art             = kNeutralArt;
        std::array<double, kPlayersPerVoice> panL{};
        std::array<double, kPlayersPerVoice> panR{};
        std::array<WebsterHornBore, kPlayersPerVoice> players;
    };

    // In the auto-split ensemble a slur may not cross into another section's horn.
    bool sameSection(int a, int b) const noexcept
    {
        if (params_.instrument != WindInstrument::BrassEnsemble) return true;
        auto sec = [](int n) { return n < 50 ? 0 : (n < 64 ? 1 : 2); };
        return sec(a) == sec(b);
    }

    bool isKeyswitch(int note) const noexcept
    {
        return params_.keyswitches && note >= params_.keyswitchBase
            && note < params_.keyswitchBase + kNumNamedArts;
    }

    int effectiveA() const noexcept
    {
        return std::clamp(ksArt_ >= 0 ? ksArt_ : params_.artA, 0, kNumNamedArts - 1);
    }

    const ArtVector& namedVector(int i) const noexcept
    {
        return i == kArtCustom ? params_.customArt : kNamedArts[static_cast<size_t>(i)].v;
    }

    // The solo brass that carry a light "d" on the same bore (each checked with tongue_d_check.py).
    // Not the ensemble (section splits) and not the reed / jet instruments.
    static constexpr bool lightTongueInstrument(WindInstrument i) noexcept
    {
        return i == WindInstrument::Trumpet || i == WindInstrument::Trombone || i == WindInstrument::FrenchHorn;
    }

    // softness (optional out): how far Velocity -> Attack / Attack Hardness moved a tongued
    // articulation toward a "d" (0: as played .. 1: the lightest tongue). Exactly 0 at defaults.
    ArtVector articulationFor(double velocity01, double* softness = nullptr, double* lineTongue = nullptr) const noexcept
    {
        const int a = effectiveA();
        const int b = std::clamp(params_.artB, 0, kNumNamedArts - 1);
        double blend = blendCC_ >= 0.0 ? blendCC_ : params_.artBlend;
        const double vt = std::clamp(params_.velToBlend, 0.0, 1.0);
        if (vt > 0.0)
            blend += (std::clamp(velocity01, 0.0, 1.0) - blend) * vt;
        ArtVector art = lerpArt(namedVector(a), namedVector(b), std::clamp(blend, 0.0, 1.0));
        if (softness != nullptr)
            *softness = 0.0;
        if (lineTongue != nullptr)
            *lineTongue = art[kArtTongue];
        // Attack, apart from dynamics: velocity and/or the Attack Hardness control set how hard the
        // tongue lets go, whatever the blowing pressure. Harder moves toward "ta" (up to 1.0).
        // Softer keeps a tongued articulation tongued: it becomes a lighter "d" (down to
        // kLightestTongue, a tongue that only partly closes), never a breath attack with no tongue.
        // Within half a step (0.01) of zero is zero: a host's float parameter at its default reads
        // about -2e-8, not 0, and any softness at all sends a note down the same-bore "d" path.
        // CC28 at 64 (as played) reads 0.008, also zero here.
        auto snap = [](double x) { return std::abs(x) < 0.01 ? 0.0 : x; };
        const double va   = snap(std::clamp(params_.velToAttack, 0.0, 1.0));
        const double hard = snap(std::clamp(attackCC_ >= 0.0 ? 2.0 * attackCC_ - 1.0 : params_.attackHardness, -1.0, 1.0));
        if (va > 0.0 || hard != 0.0)
        {
            const double tLine = art[kArtTongue];
            double t = tLine;
            if (va > 0.0)
                t += va * ((0.3 + 0.7 * std::clamp(velocity01, 0.0, 1.0)) - t);
            t += 0.5 * hard;
            if (t >= tLine || tLine <= kLightestTongue)
            {
                art[kArtTongue] = std::clamp(t, 0.0, 1.0);
            }
            else
            {
                const double soft = std::clamp((tLine - t) / 0.5, 0.0, 1.0);
                art[kArtTongue] = tLine - (tLine - kLightestTongue) * soft;
                if (softness != nullptr)
                    *softness = soft;
            }
        }
        return art;
    }

    // The velocity that sets the blowing pressure. With Velocity -> Dynamics below 1 it moves
    // toward a fixed mf (0.75), leaving the dynamics to CC1/CC2 and the velocity to the attack.
    double pressureVelocity(double velocity01) const noexcept
    {
        const double k = std::clamp(params_.velToDynamics, 0.0, 1.0);
        return k >= 1.0 ? velocity01 : 0.75 + k * (velocity01 - 0.75);
    }

    double muteTarget() const noexcept { return std::clamp(muteCC_ >= 0.0 ? muteCC_ : params_.muteMorph, 0.0, 1.0); }
    double wahTarget() const noexcept  { return std::clamp(wahCC_ >= 0.0 ? wahCC_ : params_.wah, 0.0, 1.0); }

    static void snapIdle(double& x, double target) noexcept
    {
        if (std::abs(x - target) < 1.0e-9) x = target;
    }

    int mostRecentUnvoicedKey() const noexcept
    {
        int best = -1;
        uint64_t bestStamp = 0;
        for (int k = 0; k < 128; ++k)
        {
            if (!keyDown_[static_cast<size_t>(k)] || keyStamp_[static_cast<size_t>(k)] < bestStamp)
                continue;
            bool voiced = false;
            for (const auto& v : voices_)
                if (v.active && v.keyHeld && v.midiNote == k) { voiced = true; break; }
            if (!voiced) { best = k; bestStamp = keyStamp_[static_cast<size_t>(k)]; }
        }
        return best;
    }

    void slurVoice(Voice& v, int midiNote, double velocity01, const ArtVector& art) noexcept
    {
        v.midiNote  = midiNote;
        v.keyHeld   = true;
        v.sustained = false;
        v.velocity  = velocity01;
        v.art       = art;
        for (auto& pl : v.players)
            pl.slurTo(midiNote, pressureVelocity(velocity01), art);
        lastPlayedF0_ = 440.0 * std::pow(2.0, (static_cast<double>(midiNote) - 69.0) / 12.0);
    }

    static double computeEnsembleTarget(double spread) noexcept
    {
        return std::clamp((spread - 0.15) / 0.20, 0.0, 1.0);
    }

    static void updateVoicePan(Voice& v, double spread) noexcept
    {
        for (size_t pi = 0; pi < kPlayersPerVoice; ++pi)
        {
            const double playerOffset = (v.players[pi].getPan() - 0.5) * 0.72 * spread;
            const double pan = std::clamp(v.sectionPanCenter + playerOffset, 0.08, 0.92);
            v.panL[pi] = std::cos(pan * 0.5 * kPi);
            v.panR[pi] = std::sin(pan * 0.5 * kPi);
        }
    }

    double      fs_             = 48000.0;
    double      declickPole_    = 0.9958;
    double      ensembleAlpha_  = 0.001;
    double      ensembleWeight_ = 1.0;
    double      cachedSpread_   = -1.0;
    bool        sustainPedal_   = false;
    BrassParams params_{};
    std::array<Voice, kMaxVoices> voices_{};
    BrassConcertHallFdn hall_;
    MuteFilter          mute_;

    // MIDI articulation / performance state (not cleared by reset(): it is controller state)
    int    ksArt_      = -1;    // articulation chosen by keyswitch (-1: use parameter)
    double blendCC_    = -1.0;  // CC overrides (-1: use parameter)
    double attackCC_   = -1.0;  // CC28 attack hardness as 0..1 (-1: use parameter)
    double muteCC_     = -1.0;
    double wahCC_      = -1.0;
    double dynTarget_  = 1.0;
    double exprTarget_ = 1.0;
    double dynGainTarget_ = 1.0;
    double dynGain_    = 1.0;
    double bendTarget_ = 0.0;
    std::array<double, 4> modTarget_{}; // shake, flutter, growl, half valve
    LiveControls live_{};
    double expr_       = 1.0;
    double muteS_      = 0.0;
    double wahS_       = 1.0;
    double liveAlpha_  = 0.002;
    std::array<bool, 128>     keyDown_{};
    std::array<uint64_t, 128> keyStamp_{};
    uint64_t stampCounter_ = 0;

    double lastPlayedF0_ = 0.0;
    uint64_t sampleClock_     = 0;
    uint64_t lastNoteOnClock_ = 0;
    int    lastVoiceIdx_ = 0;
    int    scopeIdx_     = 0;
    int    histIdx_      = 0;
    std::array<float, 128> scopeRing_{};
    std::array<float, 64>  pressureRing_{};
    std::array<float, 64>  lipRing_{};
};

} // namespace physix_brass
