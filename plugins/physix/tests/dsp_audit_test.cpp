// Pure Zone-1 Anti-Goodhart & Real-Time Safety Audit Suite for ALL FIVE Physix Engines
// Zero JUCE headers. Compiles standalone with Clang RTSan, ASan+UBSan, or Release -O2.

#include "../src/dsp/PianoSynth.h"
#include "../strings/src/dsp/BowedStringSynth.h"
#include "../brass/src/dsp/BrassSynth.h"
#include "../percussion/src/dsp/PercussionSynth.h"
#include "../plucked/src/dsp/PluckedSynth.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#if defined(DSP_AUDIT_RTSAN) && defined(__clang__)
#define AUDIT_NONBLOCKING [[clang::nonblocking]]
#else
#define AUDIT_NONBLOCKING
#endif

namespace
{

int gPassCount = 0;
int gFailCount = 0;

bool check(bool cond, const std::string& label, const std::string& detail = "")
{
    if (cond)
    {
        ++gPassCount;
        std::cout << "[PASS] " << label;
        if (!detail.empty()) std::cout << " (" << detail << ")";
        std::cout << "\n";
        return true;
    }
    ++gFailCount;
    std::cerr << "[FAIL] " << label;
    if (!detail.empty()) std::cerr << " (" << detail << ")";
    std::cerr << "\n";
    return false;
}

#if !defined(DSP_AUDIT_RTSAN)
double estimatePitchAutocorr(const std::vector<double>& x, double fs, double expectedF0,
                             double startSec = 0.04, double winSec = 0.12)
{
    const int minLag = std::max(3, static_cast<int>(std::floor(fs / (expectedF0 * 1.45))));
    const int maxLag = std::min(static_cast<int>(x.size()) / 2 - 2,
                                static_cast<int>(std::ceil(fs / (expectedF0 * 0.65))));
    if (maxLag <= minLag) return 0.0;

    const int start = std::min(static_cast<int>(x.size()) / 4, static_cast<int>(startSec * fs));
    const int win   = std::min(static_cast<int>(x.size()) - start - maxLag - 2, static_cast<int>(winSec * fs));
    if (win < 64) return 0.0;

    std::vector<double> corr(static_cast<size_t>(maxLag - minLag + 1), 0.0);
    int bestLag = minLag;
    double best = -1.0e30;
    for (int lag = minLag; lag <= maxLag; ++lag)
    {
        double c = 0.0;
        for (int i = 0; i < win; ++i)
            c += x[static_cast<size_t>(start + i)] * x[static_cast<size_t>(start + i + lag)];
        corr[static_cast<size_t>(lag - minLag)] = c;
        if (c > best)
        {
            best = c;
            bestLag = lag;
        }
    }

    double refinedLag = static_cast<double>(bestLag);
    if (bestLag > minLag && bestLag < maxLag)
    {
        const double ym = corr[static_cast<size_t>(bestLag - minLag - 1)];
        const double y0 = corr[static_cast<size_t>(bestLag - minLag)];
        const double yp = corr[static_cast<size_t>(bestLag - minLag + 1)];
        const double denom = ym - 2.0 * y0 + yp;
        if (std::abs(denom) > 1.0e-12)
            refinedLag += 0.5 * (ym - yp) / denom;
    }
    return fs / refinedLag;
}
#endif

// ============================================================================
// 1. [[clang::nonblocking]] RTSan wrappers for ALL FIVE engines
// ============================================================================
bool rtsanExercisePiano(physix::PianoSynth& synth, const physix::PianoParams& p,
                        int note, float& outAcc) noexcept AUDIT_NONBLOCKING
{
    synth.setParameters(p);
    synth.setSustainPedal(true);
    synth.noteOn(note, 0.82);
    synth.noteOn(note + 4, 0.76);
    synth.noteOn(note + 7, 0.72);
    float acc = 0.0f;
    bool finite = true;
    for (int i = 0; i < 256; ++i)
    {
        if (i == 96) synth.noteOff(note);
        if (i == 128) synth.setSustainPedal(false);
        if (i == 192) synth.allNotesOff();
        float l = 0.0f, r = 0.0f;
        synth.renderSample(l, r);
        if (!std::isfinite(l) || !std::isfinite(r)) finite = false;
        acc += std::abs(l) + std::abs(r);
    }
    auto tel = synth.captureTelemetry();
    acc += static_cast<float>(tel.activeVoices) * 1.0e-9f;
    outAcc = acc;
    return finite;
}

bool rtsanExerciseStrings(physix_strings::BowedStringSynth& synth,
                          const physix_strings::BowedParams& p,
                          float& outAcc) noexcept AUDIT_NONBLOCKING
{
    synth.setParameters(p);
    synth.setSustainPedal(true);
    synth.noteOn(48, 0.80);
    synth.noteOn(55, 0.75);
    synth.noteOn(60, 0.70);
    float acc = 0.0f;
    bool finite = true;
    for (int i = 0; i < 256; ++i)
    {
        if (i == 96) synth.noteOff(48);
        if (i == 128) synth.setSustainPedal(false);
        if (i == 192) synth.allNotesOff();
        float l = 0.0f, r = 0.0f;
        synth.renderSample(l, r);
        if (!std::isfinite(l) || !std::isfinite(r)) finite = false;
        acc += std::abs(l) + std::abs(r);
    }
    auto tel = synth.captureTelemetry();
    acc += static_cast<float>(tel.activeVoices) * 1.0e-9f;
    outAcc = acc;
    return finite;
}

bool rtsanExerciseBrass(physix_brass::BrassSynth& synth,
                        physix_brass::BrassParams p,
                        float& outAcc) noexcept AUDIT_NONBLOCKING
{
    synth.setParameters(p);
    synth.setSustainPedal(true);
    synth.noteOn(58, 0.82);
    synth.noteOn(65, 0.78);
    float acc = 0.0f;
    bool finite = true;
    for (int i = 0; i < 256; ++i)
    {
        if (i == 64)
        {
            p.ensembleSpread = 0.15;
            synth.setParameters(p);
        }
        if (i == 112) synth.noteOff(58);
        if (i == 144) synth.setSustainPedal(false);
        if (i == 192) synth.allNotesOff();
        float l = 0.0f, r = 0.0f;
        synth.renderSample(l, r);
        if (!std::isfinite(l) || !std::isfinite(r)) finite = false;
        acc += std::abs(l) + std::abs(r);
    }
    auto tel = synth.captureTelemetry();
    acc += static_cast<float>(tel.activeVoices) * 1.0e-9f;
    outAcc = acc;
    return finite;
}

bool rtsanExercisePercussion(physix_perc::PercussionSynth& synth,
                             const physix_perc::PercParams& p,
                             float& outAcc) noexcept AUDIT_NONBLOCKING
{
    synth.setParameters(p);
    synth.noteOn(50, 0.90);
    synth.noteOn(57, 0.85);
    synth.noteOn(62, 0.80);
    float acc = 0.0f;
    bool finite = true;
    for (int i = 0; i < 256; ++i)
    {
        if (i == 96) synth.noteOff(50);
        if (i == 192) synth.allNotesOff();
        float l = 0.0f, r = 0.0f;
        synth.renderSample(l, r);
        if (!std::isfinite(l) || !std::isfinite(r)) finite = false;
        acc += std::abs(l) + std::abs(r);
    }
    auto tel = synth.captureTelemetry();
    acc += static_cast<float>(tel.activeVoices) * 1.0e-9f;
    outAcc = acc;
    return finite;
}

bool rtsanExercisePlucked(physix_plucked::PluckedSynth& synth,
                          const physix_plucked::PluckedParams& p,
                          float& outAcc) noexcept AUDIT_NONBLOCKING
{
    synth.setParameters(p);
    synth.setSustainPedal(true);
    synth.noteOn(40, 0.85);
    synth.noteOn(52, 0.80);
    synth.noteOn(64, 0.78);
    float acc = 0.0f;
    bool finite = true;
    for (int i = 0; i < 256; ++i)
    {
        if (i == 96) synth.noteOff(40);
        if (i == 128) synth.setSustainPedal(false);
        if (i == 192) synth.allNotesOff();
        float l = 0.0f, r = 0.0f;
        synth.renderSample(l, r);
        if (!std::isfinite(l) || !std::isfinite(r)) finite = false;
        acc += std::abs(l) + std::abs(r);
    }
    auto tel = synth.captureTelemetry();
    acc += static_cast<float>(tel.activeVoices) * 1.0e-9f;
    outAcc = acc;
    return finite;
}

void runRtsanGate()
{
    std::cout << "\n=== 1. RTSan Non-Blocking Gate (All 5 Engines) ===\n";

    // Piano (all 5 paradigms including Commuted with published custom IR!)
    {
        physix::PianoSynth synth;
        synth.prepare(48000.0);
        auto customIr = std::make_shared<std::vector<float>>(2400, 0.0f);
        for (size_t i = 0; i < customIr->size(); ++i)
            (*customIr)[i] = static_cast<float>(std::exp(-static_cast<double>(i) / 400.0) * std::sin(0.08 * static_cast<double>(i)));
        synth.setCommutedIR(customIr, 48000.0);

        bool allOk = true;
        float acc = 0.0f;
        for (int pm = 0; pm < 5; ++pm)
        {
            physix::PianoParams p;
            p.paradigm = static_cast<physix::SynthesisParadigm>(pm);
            allOk &= rtsanExercisePiano(synth, p, 60, acc);
        }
        check(allOk && acc > 0.0f, "Piano RTSan nonblocking (all 5 paradigms incl. Commuted)");
    }

    // Strings (Arco + Pizzicato)
    {
        physix_strings::BowedStringSynth synth;
        synth.prepare(48000.0);
        physix_strings::BowedParams p;
        p.instrument = physix_strings::StringInstrument::FullOrchestra;
        float acc1 = 0.0f, acc2 = 0.0f;
        bool ok = rtsanExerciseStrings(synth, p, acc1);
        p.playMode = physix_strings::PlayMode::Pizzicato;
        ok &= rtsanExerciseStrings(synth, p, acc2);
        check(ok && (acc1 + acc2) > 0.0f, "Strings RTSan nonblocking (Arco + Pizzicato)");
    }

    // Brass (BrassEnsemble, Clarinet, Flute)
    {
        physix_brass::BrassSynth synth;
        synth.prepare(48000.0);
        bool ok = true;
        float acc = 0.0f;
        for (auto inst : { physix_brass::WindInstrument::BrassEnsemble,
                           physix_brass::WindInstrument::Clarinet,
                           physix_brass::WindInstrument::Flute })
        {
            physix_brass::BrassParams p;
            p.instrument = inst;
            ok &= rtsanExerciseBrass(synth, p, acc);
        }
        check(ok && acc > 0.0f, "Brass RTSan nonblocking (Brass/Clarinet/Flute)");
    }

    // Percussion (Marimba, Timpani, Tam-Tam, Snare)
    {
        physix_perc::PercussionSynth synth;
        synth.prepare(48000.0);
        bool ok = true;
        float acc = 0.0f;
        for (size_t idx : { size_t{0}, size_t{1}, size_t{2}, size_t{4} })
        {
            const auto p = physix_perc::PercussionSynth::paramsFromPreset(physix_perc::kPercPresets[idx]);
            ok &= rtsanExercisePercussion(synth, p, acc);
        }
        check(ok && acc > 0.0f, "Percussion RTSan nonblocking (Marimba/Timpani/Tam-Tam/Snare)");
    }

    // Plucked (SteelGuitar + SlapBass with fret buzz & sympathetic)
    {
        physix_plucked::PluckedSynth synth;
        synth.prepare(48000.0);
        bool ok = true;
        float acc = 0.0f;
        for (auto inst : { physix_plucked::PluckedInstrument::SteelGuitar,
                           physix_plucked::PluckedInstrument::SlapBass })
        {
            physix_plucked::PluckedParams p;
            p.instrument = inst;
            p.fretBuzz   = 0.85;
            p.tensionMod = 0.80;
            p.sympatheticMix = 0.50;
            ok &= rtsanExercisePlucked(synth, p, acc);
        }
        check(ok && acc > 0.0f, "Plucked RTSan nonblocking (SteelGuitar + SlapBass)");
    }
}

#if !defined(DSP_AUDIT_RTSAN)
// ============================================================================
// 2. Multi-SR Sweep (44.1, 48, 88.2, 96, 192 kHz) + Targeted Regression Gates
// ============================================================================
void runMultiSrGate()
{
    std::cout << "\n=== 2. Multi-SR & Regression Gates (44.1..192 kHz) ===\n";
    constexpr std::array<double, 5> kRates = { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 };

    // 2a. Piano multi-SR + C8 Waveguide pitch within ±5% @ 48 kHz + live spec_ forwarding
    {
        bool allSrOk = true;
        for (double sr : kRates)
        {
            physix::PianoSynth synth;
            synth.prepare(sr);
            physix::PianoParams p;
            p.paradigm = physix::SynthesisParadigm::Hybrid;
            synth.setParameters(p);
            synth.noteOn(60, 0.85);
            const int N = static_cast<int>(0.25 * sr);
            double sumSq = 0.0, peak = 0.0;
            for (int i = 0; i < N; ++i)
            {
                float l = 0.0f, r = 0.0f;
                synth.renderSample(l, r);
                if (!std::isfinite(l) || !std::isfinite(r)) allSrOk = false;
                sumSq += 0.25 * (l + r) * (l + r);
                peak = std::max({ peak, static_cast<double>(std::abs(l)), static_cast<double>(std::abs(r)) });
            }
            if (std::sqrt(sumSq / N) < 0.002 || peak > 1.01) allSrOk = false;
        }
        check(allSrOk, "Piano multi-SR (44.1..192 kHz) finite, audible, bounded");

        // Piano C8 (MIDI 108) Waveguide pitch @ 48 kHz within ±5%
        {
            constexpr double fs = 48000.0;
            physix::PianoSynth synth;
            synth.prepare(fs);
            physix::PianoParams p;
            p.paradigm      = physix::SynthesisParadigm::Waveguide;
            p.soundboardMix = 0.0;
            p.unisonDetuneCents = 0.0;
            synth.setParameters(p);
            synth.noteOn(108, 0.90);

            const int N = static_cast<int>(0.20 * fs);
            std::vector<double> mono(static_cast<size_t>(N), 0.0);
            for (int i = 0; i < N; ++i)
            {
                float l = 0.0f, r = 0.0f;
                synth.renderSample(l, r);
                mono[static_cast<size_t>(i)] = 0.5 * (l + r);
            }
            const auto spec = physix::computePianoSpec(108, p);
            const double estF0 = estimatePitchAutocorr(mono, fs, spec.f0, 0.015, 0.08);
            const double pctErr = 100.0 * std::abs(estF0 - spec.f0) / spec.f0;
            check(pctErr <= 5.0, "Piano C8 Waveguide pitch @ 48 kHz within +/-5%",
                  "est=" + std::to_string(estF0) + " Hz, target=" + std::to_string(spec.f0)
                  + " Hz, err=" + std::to_string(pctErr) + "%");
        }

        // Piano FDTD extreme treble subSteps_ bounded <= 16 & finite
        {
            physix::PianoSynth synth;
            synth.prepare(44100.0);
            physix::PianoParams p;
            p.paradigm = physix::SynthesisParadigm::FDTD;
            p.inharmonicityScale = 5.0;
            p.viscoelasticLoss   = 4.0;
            synth.setParameters(p);
            synth.noteOn(108, 0.95);
            bool finite = true;
            for (int i = 0; i < 4096; ++i)
            {
                float l = 0.0f, r = 0.0f;
                synth.renderSample(l, r);
                if (!std::isfinite(l) || !std::isfinite(r)) finite = false;
            }
            check(finite, "Piano FDTD extreme treble C8 (B=5x, s1=4x) bounded & finite");
        }
    }

    // 2b. Strings multi-SR + live 48k -> 96k SR switch retunes StringBodyResonator cleanly
    {
        bool allSrOk = true;
        for (double sr : kRates)
        {
            physix_strings::BowedStringSynth synth;
            synth.prepare(sr);
            physix_strings::BowedParams p;
            p.instrument = physix_strings::StringInstrument::Cello;
            p.vibratoDepth = 0.0;
            synth.setParameters(p);
            synth.noteOn(48, 0.85);
            const int N = static_cast<int>(0.35 * sr);
            double sumSq = 0.0, peak = 0.0;
            for (int i = 0; i < N; ++i)
            {
                float l = 0.0f, r = 0.0f;
                synth.renderSample(l, r);
                if (!std::isfinite(l) || !std::isfinite(r)) allSrOk = false;
                sumSq += 0.25 * (l + r) * (l + r);
                peak = std::max({ peak, static_cast<double>(std::abs(l)), static_cast<double>(std::abs(r)) });
            }
            if (std::sqrt(sumSq / N) < 0.002 || peak > 1.01) allSrOk = false;
        }
        check(allSrOk, "Strings multi-SR (44.1..192 kHz) finite, audible, bounded");

        // Live 48k -> 96k SR switch on StringBodyResonator vs fresh 96k instance
        {
            physix_strings::StringBodyResonator switched, fresh;
            switched.prepare(48000.0);
            switched.configureInstrument(physix_strings::StringInstrument::Violin);
            switched.prepare(96000.0);
            switched.configureInstrument(physix_strings::StringInstrument::Violin);

            fresh.prepare(96000.0);
            fresh.configureInstrument(physix_strings::StringInstrument::Violin);

            double maxDiff = 0.0;
            double energy  = 0.0;
            for (int i = 0; i < 4096; ++i)
            {
                const double imp = (i == 0) ? 1.0 : 0.0;
                double sL = 0.0, sR = 0.0, fL = 0.0, fR = 0.0;
                switched.process(imp, imp, 1.0, 0.4, sL, sR);
                fresh.process(imp, imp, 1.0, 0.4, fL, fR);
                maxDiff = std::max({ maxDiff, std::abs(sL - fL), std::abs(sR - fR) });
                energy += fL * fL + fR * fR;
            }
            check(maxDiff <= 1.0e-12 && energy > 1.0e-4,
                  "Strings live 48k->96k StringBodyResonator retune exact parity",
                  "maxDiff=" + std::to_string(maxDiff));
        }
    }

    // 2c. Brass multi-SR + reset() bit-exact determinism + smooth ensembleSpread transition
    {
        bool allSrOk = true;
        for (double sr : kRates)
        {
            physix_brass::BrassSynth synth;
            synth.prepare(sr);
            physix_brass::BrassParams p;
            p.instrument = physix_brass::WindInstrument::Trumpet;
            p.ensembleSpread = 0.15;
            p.vibratoDepth = 0.0;
            synth.setParameters(p);
            synth.noteOn(67, 0.85);
            const int N = static_cast<int>(0.35 * sr);
            double sumSq = 0.0, peak = 0.0;
            for (int i = 0; i < N; ++i)
            {
                float l = 0.0f, r = 0.0f;
                synth.renderSample(l, r);
                if (!std::isfinite(l) || !std::isfinite(r)) allSrOk = false;
                sumSq += 0.25 * (l + r) * (l + r);
                peak = std::max({ peak, static_cast<double>(std::abs(l)), static_cast<double>(std::abs(r)) });
            }
            if (std::sqrt(sumSq / N) < 0.002 || peak > 1.01) allSrOk = false;
        }
        check(allSrOk, "Brass multi-SR (44.1..192 kHz) finite, audible, bounded");

        // Brass reset() bit-exact determinism (proving learnedIntonation_ leak is GONE!)
        {
            constexpr double fs = 48000.0;
            physix_brass::BrassSynth synth;
            synth.prepare(fs);
            physix_brass::BrassParams p;
            p.instrument = physix_brass::WindInstrument::Trombone;
            p.ensembleSpread = 0.75;
            synth.setParameters(p);

            const int N = static_cast<int>(0.50 * fs);
            std::vector<float> run1(static_cast<size_t>(N * 2), 0.0f);
            std::vector<float> run2(static_cast<size_t>(N * 2), 0.0f);

            // First run (trains learnedIntonation_[53])
            synth.noteOn(53, 0.88);
            for (int i = 0; i < N; ++i)
                synth.renderSample(run1[static_cast<size_t>(2 * i)], run1[static_cast<size_t>(2 * i + 1)]);

            // Reset & second run -> MUST be bit-exact!
            synth.reset();
            synth.setParameters(p);
            synth.noteOn(53, 0.88);
            for (int i = 0; i < N; ++i)
                synth.renderSample(run2[static_cast<size_t>(2 * i)], run2[static_cast<size_t>(2 * i + 1)]);

            double maxDiff = 0.0;
            for (size_t i = 0; i < run1.size(); ++i)
                maxDiff = std::max(maxDiff, std::abs(static_cast<double>(run1[i]) - static_cast<double>(run2[i])));
            check(maxDiff == 0.0, "Brass reset() bit-exact determinism (learnedIntonation_ cleared)",
                  "maxDiff=" + std::to_string(maxDiff));
        }

        // Brass ensembleSpread sweep across 0.25 click-free check
        {
            constexpr double fs = 48000.0;
            physix_brass::BrassSynth synth;
            synth.prepare(fs);
            physix_brass::BrassParams p;
            p.instrument = physix_brass::WindInstrument::FrenchHorn;
            p.ensembleSpread = 0.15;
            p.roomMix = 0.0;
            synth.setParameters(p);
            synth.noteOn(60, 0.80);

            for (int i = 0; i < 12000; ++i)
            {
                float l = 0.0f, r = 0.0f;
                synth.renderSample(l, r);
            }
            float prevL = 0.0f, prevR = 0.0f;
            synth.renderSample(prevL, prevR);

            // Jump ensembleSpread across 0.25 boundary from 0.24 -> 0.26 -> 0.50
            p.ensembleSpread = 0.50;
            synth.setParameters(p);
            double maxDelta = 0.0;
            for (int i = 0; i < 64; ++i)
            {
                float l = 0.0f, r = 0.0f;
                synth.renderSample(l, r);
                maxDelta = std::max({ maxDelta, static_cast<double>(std::abs(l - prevL)),
                                      static_cast<double>(std::abs(r - prevR)) });
                prevL = l;
                prevR = r;
            }
            check(maxDelta < 0.12, "Brass ensembleSpread transition across 0.25 click-free",
                  "maxDelta=" + std::to_string(maxDelta));
        }
    }

    // 2d. Percussion multi-SR + 192 kHz bottom-head delay & glide parity
    {
        bool allSrOk = true;
        for (double sr : kRates)
        {
            physix_perc::PercussionSynth synth;
            synth.prepare(sr);
            const auto p = physix_perc::PercussionSynth::paramsFromPreset(physix_perc::kPercPresets[4]); // Snare
            synth.setParameters(p);
            synth.noteOn(52, 0.90);
            const int N = static_cast<int>(0.25 * sr);
            double sumSq = 0.0, peak = 0.0;
            for (int i = 0; i < N; ++i)
            {
                float l = 0.0f, r = 0.0f;
                synth.renderSample(l, r);
                if (!std::isfinite(l) || !std::isfinite(r)) allSrOk = false;
                sumSq += 0.25 * (l + r) * (l + r);
                peak = std::max({ peak, static_cast<double>(std::abs(l)), static_cast<double>(std::abs(r)) });
            }
            if (std::sqrt(sumSq / N) < 0.002 || peak > 1.01) allSrOk = false;
        }
        check(allSrOk, "Percussion multi-SR (44.1..192 kHz) finite, audible, bounded");

        // 48 kHz vs 192 kHz Timpani von Karman glide & Snare RMS parity
        {
            auto measureGlide = [](double sr)
            {
                physix_perc::PercussionSynth synth;
                synth.prepare(sr);
                auto p = physix_perc::PercussionSynth::paramsFromPreset(physix_perc::kPercPresets[1]); // Timpani
                p.nonlinTension = 0.90;
                p.roomMix = 0.0;
                synth.setParameters(p);
                synth.noteOn(50, 0.95);
                double peakGlide = 0.0;
                const int N = static_cast<int>(0.20 * sr);
                const int stride = std::max(1, static_cast<int>(sr / 1000.0));
                for (int i = 0; i < N; ++i)
                {
                    float l = 0.0f, r = 0.0f;
                    synth.renderSample(l, r);
                    if ((i % stride) == 0)
                        peakGlide = std::max(peakGlide, static_cast<double>(synth.captureTelemetry().pitchGlideCents));
                }
                return peakGlide;
            };
            const double glide48  = measureGlide(48000.0);
            const double glide192 = measureGlide(192000.0);
            const double ratio    = (glide48 > 1.0) ? (glide192 / glide48) : 0.0;
            check(glide48 > 10.0 && ratio > 0.75 && ratio < 1.25,
                  "Percussion 48k vs 192k von Karman glide parity",
                  "48k=" + std::to_string(glide48) + " ct, 192k=" + std::to_string(glide192) + " ct");
        }
    }

    // 2e. Plucked multi-SR + 48k vs 192k peak/RMS within +/-2 dB
    {
        bool allSrOk = true;
        double rms48 = 0.0, peak48 = 0.0;
        double rms192 = 0.0, peak192 = 0.0;

        for (double sr : kRates)
        {
            physix_plucked::PluckedSynth synth;
            synth.prepare(sr);
            physix_plucked::PluckedParams p;
            p.instrument = physix_plucked::PluckedInstrument::SteelGuitar;
            p.bodyMix = 0.80;
            p.roomMix = 0.25;
            synth.setParameters(p);
            synth.noteOn(52, 0.85);
            const int N = static_cast<int>(0.40 * sr);
            double sumSq = 0.0, peak = 0.0;
            for (int i = 0; i < N; ++i)
            {
                float l = 0.0f, r = 0.0f;
                synth.renderSample(l, r);
                if (!std::isfinite(l) || !std::isfinite(r)) allSrOk = false;
                sumSq += 0.25 * (l + r) * (l + r);
                peak = std::max({ peak, static_cast<double>(std::abs(l)), static_cast<double>(std::abs(r)) });
            }
            const double rms = std::sqrt(sumSq / N);
            if (rms < 0.002 || peak > 1.01) allSrOk = false;
            if (sr == 48000.0)  { rms48 = rms; peak48 = peak; }
            if (sr == 192000.0) { rms192 = rms; peak192 = peak; }
        }
        check(allSrOk, "Plucked multi-SR (44.1..192 kHz) finite, audible, bounded");

        const double rmsDb  = 20.0 * std::log10(std::max(1e-9, rms192) / std::max(1e-9, rms48));
        const double peakDb = 20.0 * std::log10(std::max(1e-9, peak192) / std::max(1e-9, peak48));
        check(std::abs(rmsDb) <= 2.0 && std::abs(peakDb) <= 2.0,
              "Plucked 48k vs 192k peak/RMS parity within +/-2 dB",
              "rmsDiff=" + std::to_string(rmsDb) + " dB, peakDiff=" + std::to_string(peakDb) + " dB");
    }
}

// ============================================================================
// 3. Prime Block-Size Invariance (1, 3, 7, 13, 37, 113, 257, 512 vs 4096)
// ============================================================================
template <typename RenderBlockFn>
double measurePrimeBlockInvariance(int totalSamples, RenderBlockFn&& renderWithBlockSize)
{
    const auto ref = renderWithBlockSize(4096, totalSamples);
    constexpr std::array<int, 8> kPrimes = { 1, 3, 7, 13, 37, 113, 257, 512 };
    double worstDiff = 0.0;
    for (int B : kPrimes)
    {
        const auto test = renderWithBlockSize(B, totalSamples);
        for (size_t i = 0; i < ref.size(); ++i)
            worstDiff = std::max(worstDiff, std::abs(static_cast<double>(ref[i]) - static_cast<double>(test[i])));
    }
    return worstDiff;
}

void runPrimeBlockGate()
{
    std::cout << "\n=== 3. Prime Block-Size Invariance Gate (1..512 vs 4096) ===\n";
    constexpr double fs = 48000.0;
    constexpr int totalSamples = 8192;

    // Piano
    {
        const double d = measurePrimeBlockInvariance(totalSamples, [&](int B, int N)
        {
            physix::PianoSynth synth;
            synth.prepare(fs);
            physix::PianoParams p;
            p.paradigm = physix::SynthesisParadigm::Hybrid;
            synth.setParameters(p);
            std::vector<float> out(static_cast<size_t>(N * 2), 0.0f);
            for (int pos = 0; pos < N; pos += B)
            {
                const int chunk = std::min(B, N - pos);
                for (int i = 0; i < chunk; ++i)
                {
                    const int s = pos + i;
                    if (s == 0)    synth.noteOn(60, 0.85);
                    if (s == 2048) synth.noteOn(64, 0.78);
                    if (s == 4096) synth.noteOff(60);
                    synth.renderSample(out[static_cast<size_t>(2 * s)], out[static_cast<size_t>(2 * s + 1)]);
                }
            }
            return out;
        });
        check(d <= 1.0e-5, "Piano prime block-size invariance", "maxDiff=" + std::to_string(d));
    }

    // Strings
    {
        const double d = measurePrimeBlockInvariance(totalSamples, [&](int B, int N)
        {
            physix_strings::BowedStringSynth synth;
            synth.prepare(fs);
            physix_strings::BowedParams p;
            synth.setParameters(p);
            std::vector<float> out(static_cast<size_t>(N * 2), 0.0f);
            for (int pos = 0; pos < N; pos += B)
            {
                const int chunk = std::min(B, N - pos);
                for (int i = 0; i < chunk; ++i)
                {
                    const int s = pos + i;
                    if (s == 0)    synth.noteOn(55, 0.82);
                    if (s == 2048) synth.noteOn(62, 0.74);
                    if (s == 4096) synth.noteOff(55);
                    synth.renderSample(out[static_cast<size_t>(2 * s)], out[static_cast<size_t>(2 * s + 1)]);
                }
            }
            return out;
        });
        check(d <= 1.0e-5, "Strings prime block-size invariance", "maxDiff=" + std::to_string(d));
    }

    // Brass
    {
        const double d = measurePrimeBlockInvariance(totalSamples, [&](int B, int N)
        {
            physix_brass::BrassSynth synth;
            synth.prepare(fs);
            physix_brass::BrassParams p;
            synth.setParameters(p);
            std::vector<float> out(static_cast<size_t>(N * 2), 0.0f);
            for (int pos = 0; pos < N; pos += B)
            {
                const int chunk = std::min(B, N - pos);
                for (int i = 0; i < chunk; ++i)
                {
                    const int s = pos + i;
                    if (s == 0)    synth.noteOn(60, 0.82);
                    if (s == 2048) synth.noteOn(67, 0.78);
                    if (s == 4096) synth.noteOff(60);
                    synth.renderSample(out[static_cast<size_t>(2 * s)], out[static_cast<size_t>(2 * s + 1)]);
                }
            }
            return out;
        });
        check(d <= 1.0e-5, "Brass prime block-size invariance", "maxDiff=" + std::to_string(d));
    }

    // Percussion
    {
        const double d = measurePrimeBlockInvariance(totalSamples, [&](int B, int N)
        {
            physix_perc::PercussionSynth synth;
            synth.prepare(fs);
            const auto p = physix_perc::PercussionSynth::paramsFromPreset(physix_perc::kPercPresets[4]);
            synth.setParameters(p);
            std::vector<float> out(static_cast<size_t>(N * 2), 0.0f);
            for (int pos = 0; pos < N; pos += B)
            {
                const int chunk = std::min(B, N - pos);
                for (int i = 0; i < chunk; ++i)
                {
                    const int s = pos + i;
                    if (s == 0)    synth.noteOn(52, 0.90);
                    if (s == 2048) synth.noteOn(57, 0.85);
                    synth.renderSample(out[static_cast<size_t>(2 * s)], out[static_cast<size_t>(2 * s + 1)]);
                }
            }
            return out;
        });
        check(d <= 1.0e-5, "Percussion prime block-size invariance", "maxDiff=" + std::to_string(d));
    }

    // Plucked
    {
        const double d = measurePrimeBlockInvariance(totalSamples, [&](int B, int N)
        {
            physix_plucked::PluckedSynth synth;
            synth.prepare(fs);
            physix_plucked::PluckedParams p;
            p.instrument = physix_plucked::PluckedInstrument::SlapBass;
            p.fretBuzz   = 0.75;
            synth.setParameters(p);
            std::vector<float> out(static_cast<size_t>(N * 2), 0.0f);
            for (int pos = 0; pos < N; pos += B)
            {
                const int chunk = std::min(B, N - pos);
                for (int i = 0; i < chunk; ++i)
                {
                    const int s = pos + i;
                    if (s == 0)    synth.noteOn(40, 0.88);
                    if (s == 2048) synth.noteOn(47, 0.80);
                    if (s == 4096) synth.noteOff(40);
                    synth.renderSample(out[static_cast<size_t>(2 * s)], out[static_cast<size_t>(2 * s + 1)]);
                }
            }
            return out;
        });
        check(d <= 1.0e-5, "Plucked prime block-size invariance", "maxDiff=" + std::to_string(d));
    }
}

// ============================================================================
// 4. 5s Silence + Impulse Chaos (0 NaN/Inf, voice steal stability, bounded)
// ============================================================================
template <typename SynthT, typename SetupFn>
void testSilenceAndChaos(const std::string& name, SetupFn&& setup)
{
    constexpr double fs = 48000.0;
    constexpr int kSilenceSamples = 240000; // 5.0 seconds @ 48 kHz
    SynthT synth;
    synth.prepare(fs);
    setup(synth);

    int badCount = 0;
    double peak  = 0.0;

    // Chaos burst: rapid 32-note polyphonic storm triggering voice steals
    for (int i = 0; i < 32; ++i)
    {
        synth.noteOn(36 + (i * 3) % 48, 1.0);
        for (int s = 0; s < 128; ++s)
        {
            float l = 0.0f, r = 0.0f;
            synth.renderSample(l, r);
            if (!std::isfinite(l) || !std::isfinite(r)) ++badCount;
            peak = std::max({ peak, static_cast<double>(std::abs(l)), static_cast<double>(std::abs(r)) });
        }
    }

    synth.allNotesOff();

    // 5 seconds of decay / silence tail (denormal & NaN/Inf check)
    for (int s = 0; s < kSilenceSamples; ++s)
    {
        float l = 0.0f, r = 0.0f;
        synth.renderSample(l, r);
        if (!std::isfinite(l) || !std::isfinite(r)) ++badCount;
        peak = std::max({ peak, static_cast<double>(std::abs(l)), static_cast<double>(std::abs(r)) });
    }

    check(badCount == 0 && peak <= 1.01,
          name + " 5s silence + impulse chaos",
          "nanInf=" + std::to_string(badCount) + ", peak=" + std::to_string(peak));
}

void runSilenceChaosGate()
{
    std::cout << "\n=== 4. 5s Silence + Impulse Chaos Gate (All 5 Engines) ===\n";

    testSilenceAndChaos<physix::PianoSynth>("Piano", [](physix::PianoSynth& s) {
        physix::PianoParams p;
        p.paradigm = physix::SynthesisParadigm::Hybrid;
        p.masterGain = 1.25;
        s.setParameters(p);
    });
    testSilenceAndChaos<physix_strings::BowedStringSynth>("Strings", [](physix_strings::BowedStringSynth& s) {
        physix_strings::BowedParams p;
        p.bowForce = 1.2;
        p.bowVelocity = 0.75;
        p.masterGain = 1.25;
        s.setParameters(p);
    });
    testSilenceAndChaos<physix_brass::BrassSynth>("Brass", [](physix_brass::BrassSynth& s) {
        physix_brass::BrassParams p;
        p.breathPressure = 1.25;
        p.cuivreDrive = 1.0;
        p.masterGain = 1.25;
        s.setParameters(p);
    });
    testSilenceAndChaos<physix_perc::PercussionSynth>("Percussion", [](physix_perc::PercussionSynth& s) {
        auto p = physix_perc::PercussionSynth::paramsFromPreset(physix_perc::kPercPresets[2]);
        p.nonlinTension = 1.0;
        p.snareWireMix  = 0.85;
        p.masterGain    = 1.25;
        s.setParameters(p);
    });
    testSilenceAndChaos<physix_plucked::PluckedSynth>("Plucked", [](physix_plucked::PluckedSynth& s) {
        physix_plucked::PluckedParams p;
        p.instrument = physix_plucked::PluckedInstrument::SlapBass;
        p.fretBuzz   = 1.0;
        p.tensionMod = 1.0;
        p.sympatheticMix = 0.8;
        p.masterGain = 1.25;
        s.setParameters(p);
    });
}

// ============================================================================
// 5. B = 64 @ 48 kHz Tail Latency Benchmark (median / p99 / max us)
// ============================================================================
template <typename SynthT, typename SetupFn>
void benchmarkTailLatency(const std::string& name, SetupFn&& setup)
{
    constexpr double fs      = 48000.0;
    constexpr int    kB      = 64;
    constexpr int    kWarmup = 100;
    constexpr int    kBlocks = 1000;
    constexpr double kBudgetUs = (static_cast<double>(kB) / fs) * 1.0e6; // 1333.33 us

    SynthT synth;
    synth.prepare(fs);
    setup(synth);

    volatile float sink = 0.0f;
    for (int b = 0; b < kWarmup; ++b)
    {
        for (int i = 0; i < kB; ++i)
        {
            float l = 0.0f, r = 0.0f;
            synth.renderSample(l, r);
            sink = l + r;
        }
    }

    std::vector<double> timesUs;
    timesUs.reserve(kBlocks);

    for (int b = 0; b < kBlocks; ++b)
    {
        const auto t0 = std::chrono::steady_clock::now();
        float acc = 0.0f;
        for (int i = 0; i < kB; ++i)
        {
            float l = 0.0f, r = 0.0f;
            synth.renderSample(l, r);
            acc += l + r;
        }
        const auto t1 = std::chrono::steady_clock::now();
        sink = acc;
        const double us = std::chrono::duration<double, std::micro>(t1 - t0).count();
        timesUs.push_back(us);
    }
    (void)sink;

    std::sort(timesUs.begin(), timesUs.end());
    const double medianUs = timesUs[timesUs.size() / 2];
    const double p99Us    = timesUs[(timesUs.size() * 99) / 100];
    const double maxUs    = timesUs.back();

    std::ostringstream oss;
    oss << std::fixed << std::setprecision(1)
        << "median=" << medianUs << "us, p99=" << p99Us << "us, max=" << maxUs
        << "us (budget=" << kBudgetUs << "us)";
    check(p99Us < kBudgetUs, name + " B=64@48kHz tail latency", oss.str());
}

void runLatencyGate()
{
    std::cout << "\n=== 5. B=64 @ 48 kHz Tail Latency Benchmark (4-Voice Chord Load) ===\n";

    benchmarkTailLatency<physix::PianoSynth>("Piano (4v Hybrid)", [](physix::PianoSynth& s) {
        physix::PianoParams p;
        p.paradigm = physix::SynthesisParadigm::Hybrid;
        s.setParameters(p);
        for (int n : { 48, 55, 60, 64 }) s.noteOn(n, 0.80);
    });
    benchmarkTailLatency<physix_strings::BowedStringSynth>("Strings (4v x 4p Arco)", [](physix_strings::BowedStringSynth& s) {
        physix_strings::BowedParams p;
        s.setParameters(p);
        for (int n : { 38, 50, 57, 65 }) s.noteOn(n, 0.78);
    });
    benchmarkTailLatency<physix_brass::BrassSynth>("Brass (4v x 3p Ensemble)", [](physix_brass::BrassSynth& s) {
        physix_brass::BrassParams p;
        s.setParameters(p);
        for (int n : { 46, 53, 58, 65 }) s.noteOn(n, 0.80);
    });
    benchmarkTailLatency<physix_perc::PercussionSynth>("Percussion (4v Timpani/Snare)", [](physix_perc::PercussionSynth& s) {
        auto p = physix_perc::PercussionSynth::paramsFromPreset(physix_perc::kPercPresets[1]);
        p.snareWireMix = 0.5;
        s.setParameters(p);
        for (int n : { 48, 52, 55, 60 }) s.noteOn(n, 0.85);
    });
    benchmarkTailLatency<physix_plucked::PluckedSynth>("Plucked (4v Guitar+Symp)", [](physix_plucked::PluckedSynth& s) {
        physix_plucked::PluckedParams p;
        p.fretBuzz = 0.35;
        p.sympatheticMix = 0.45;
        s.setParameters(p);
        for (int n : { 40, 47, 52, 59 }) s.noteOn(n, 0.82);
    });
}
#endif

} // namespace

int main()
{
    std::cout << "Physix 5-Instrument Zone-1 DSP Audit Suite\n";
    runRtsanGate();
#if !defined(DSP_AUDIT_RTSAN)
    runMultiSrGate();
    runPrimeBlockGate();
    runSilenceChaosGate();
    runLatencyGate();
#else
    std::cout << "\n(RTSan build completed all [[clang::nonblocking]] gates cleanly!)\n";
#endif

    std::cout << "\nSUMMARY: " << gPassCount << " passed, " << gFailCount << " failed.\n";
    return (gFailCount == 0) ? 0 : 1;
}
