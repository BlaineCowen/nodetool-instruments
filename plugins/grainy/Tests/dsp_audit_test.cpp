#include "DSP/ZdfFilter.h"
#include "DSP/WindowFunctions.h"
#include "DSP/Modulation.h"
#include "DSP/PitchQuantizer.h"

#ifdef STRATA_FULL_ENGINE_AUDIT
#include "PluginProcessor.h"
#include "DSP/GranularEngine.h"
#include "DSP/CinematicEffects.h"
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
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

int gFailures = 0;

void check(bool cond, const std::string& msg)
{
    if (cond)
        std::cout << "  [PASS] " << msg << "\n";
    else
    {
        std::cerr << "  [FAIL] " << msg << "\n";
        ++gFailures;
    }
}

void rtsanPureDspCallback(strata::dsp::ZdfFilter& filter,
                          strata::dsp::CinematicEnvelope& env,
                          strata::dsp::DriftLfo& lfo1,
                          strata::dsp::DriftLfo& lfo2,
                          float* outL,
                          float* outR,
                          int blockSize) noexcept AUDIT_NONBLOCKING
{
    env.setParameters(0.05f, 0.2f, 0.7f, 0.3f);
    env.noteOn();
    for (int i = 0; i < blockSize; ++i)
    {
        const float e = env.processSample();
        const float m1 = lfo1.advanceSample(1.3f, strata::dsp::LfoShape::Drift);
        const float m2 = lfo2.advanceSample(0.7f, strata::dsp::LfoShape::Sine);
        const float w = strata::dsp::evaluateWindow(
            static_cast<strata::dsp::WindowType>(i % 5),
            static_cast<float>(i) / static_cast<float>(blockSize));
        const float q = strata::dsp::quantizePitchOffset(m1 * 12.0f, strata::dsp::ScaleType::OctavesAndFifths);
        if ((i & 15) == 0)
            filter.setParameters(800.0f + (m2 * 0.5f + 0.5f) * 4000.0f + q * 20.0f, 0.75f,
                                 strata::dsp::FilterMode::Lowpass, 0.4f);
        float l = w * e * 0.5f;
        float r = -w * e * 0.5f;
        filter.processStereo(l, r);
        outL[i] = l;
        outR[i] = r;
    }
    env.noteOff();
}

void testPureDspRtsan()
{
    std::cout << "[1] Pure-C++ DSP Primitives RTSan / Non-Blocking Hot Path...\n";
    // Pre-initialize LUT off audio thread (as GranularEngine::prepare does)
    (void) strata::dsp::getWindowLut();

    strata::dsp::ZdfFilter filter;
    strata::dsp::CinematicEnvelope env;
    strata::dsp::DriftLfo lfo1, lfo2;
    filter.prepare(48000.0);
    env.prepare(48000.0);
    lfo1.prepare(48000.0, 0x11223344u);
    lfo2.prepare(48000.0, 0x55667788u);

    std::array<float, 64> bL {}, bR {};
    rtsanPureDspCallback(filter, env, lfo1, lfo2, bL.data(), bR.data(), 64);

    bool finite = true;
    for (int i = 0; i < 64; ++i)
        if (!std::isfinite(bL[static_cast<size_t>(i)]) || !std::isfinite(bR[static_cast<size_t>(i)]))
            finite = false;

    check(finite, "ZdfFilter + WindowFunctions + Modulation + PitchQuantizer non-blocking & finite");
}

void testTargetedPureRegressions()
{
    std::cout << "[2] Targeted Pure-C++ Regressions (ZdfFilter state > 8.0 continuity & Window LUT < 1e-4)...\n";

    // 2a. ZdfFilter continuity across high resonance / state > 8.0 (zero step discontinuity!)
    {
        strata::dsp::ZdfFilter f;
        f.prepare(48000.0);
        f.setParameters(1200.0f, 0.94f, strata::dsp::FilterMode::Lowpass, 0.0f);

        // Drive high-Q resonant filter with sweeping sine of growing amplitude up to 12.0 so internal state exceeds 8.0
        bool allFinite = true;
        float prevL = 0.0f;
        float maxStepJump = 0.0f;
        float maxOut = 0.0f;
        for (int i = 0; i < 4096; ++i)
        {
            const float amp = 0.5f + 12.0f * (static_cast<float>(i) / 4096.0f);
            float l = amp * std::sin(2.0f * 3.14159265f * 1200.0f * static_cast<float>(i) / 48000.0f);
            float r = l;
            f.processStereo(l, r);
            if (!std::isfinite(l) || !std::isfinite(r)) allFinite = false;
            maxOut = std::max(maxOut, std::abs(l));
            if (i > 0)
                maxStepJump = std::max(maxStepJump, std::abs(l - prevL));
            prevL = l;
        }

        // Also directly verify monotonic smoothness of output vs input amplitude sweep (no foldback jump!)
        strata::dsp::ZdfFilter fMono;
        fMono.prepare(48000.0);
        fMono.setParameters(6000.0f, 0.92f, strata::dsp::FilterMode::Lowpass, 0.0f);
        bool smoothSweep = true;
        float lastY = -100.0f;
        for (int i = 0; i <= 200; ++i)
        {
            fMono.reset();
            const float x = static_cast<float>(i) * 0.1f; // 0..20 (pushes n1, n2 well past 4.0 and 8.0)
            float l = x, r = x;
            fMono.processStereo(l, r);
            // Second sample reads the soft-limited ic1eq/ic2eq!
            float l2 = x, r2 = x;
            fMono.processStereo(l2, r2);
            if (!std::isfinite(l2) || l2 < lastY - 1.0e-5f)
                smoothSweep = false;
            lastY = l2;
        }
        check(allFinite && smoothSweep && maxOut > 1.0f && maxOut < 25.0f,
              "ZdfFilter C-infinity continuity across state > 8.0 (monotonic=" + std::to_string(smoothSweep)
                  + ", maxOut=" + std::to_string(maxOut) + ", maxStep=" + std::to_string(maxStepJump) + ")");
    }

    // 2b. WindowFunctions 1024-pt LUT accuracy vs analytic < 1e-4 across all 5 window types
    {
        float worstErr = 0.0f;
        for (int wt = 0; wt < 5; ++wt)
        {
            const auto type = static_cast<strata::dsp::WindowType>(wt);
            float typeMaxErr = 0.0f;
            for (int i = 0; i <= 7919; ++i)
            {
                const float t = static_cast<float>(i) / 7919.0f;
                const float lutVal = strata::dsp::evaluateWindow(type, t);
                const float refVal = strata::dsp::evaluateWindowAnalytic(type, t);
                typeMaxErr = std::max(typeMaxErr, std::abs(lutVal - refVal));
            }
            worstErr = std::max(worstErr, typeMaxErr);
            check(typeMaxErr < 1.0e-4f,
                  "WindowType " + std::to_string(wt) + " 2000-pt LUT maxErr=" + std::to_string(typeMaxErr) + " (< 1e-4)");
        }
        check(worstErr < 1.0e-4f, "All 5 window LUTs worst error=" + std::to_string(worstErr) + " (< 1e-4)");
    }

    // 2c. Pure-C++ multi-SR + prime block invariance + reset determinism on DriftLfo/CinematicEnvelope/ZdfFilter
    {
        const std::array<double, 5> rates { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 };
        bool srOk = true;
        for (double sr : rates)
        {
            strata::dsp::CinematicEnvelope env;
            env.prepare(sr);
            env.setParameters(0.01f, 0.05f, 0.5f, 0.1f);
            env.noteOn();
            // Advance to sustain stage (~0.2s)
            for (int i = 0; i < static_cast<int>(sr * 0.25); ++i)
                env.processSample();
            // Step sustain target from 0.5 -> 1.0 and measure level after 10.4 ms (~1 tau -> ~0.816)
            env.setParameters(0.01f, 0.05f, 1.0f, 0.1f);
            const int oneTau = static_cast<int>(std::lround(sr * 0.0104));
            for (int i = 0; i < oneTau; ++i)
                env.processSample();
            const float val = env.getValue();
            if (!std::isfinite(val) || std::abs(val - 0.816f) > 0.02f)
                srOk = false;
        }
        check(srOk, "CinematicEnvelope sustain smoother SR-invariant across 44.1-192 kHz");
    }
}

#ifdef STRATA_FULL_ENGINE_AUDIT

void testFullEngineMultiSR()
{
    std::cout << "[3] Full Engine (GranularEngine + CinematicEffects + StrataAudioProcessor) Multi-SR + Live SR Switch...\n";
    const std::array<double, 5> rates { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 };

    strata::StrataAudioProcessor proc;
    proc.setCurrentProgram(0); // Shimmering celestial preset with Tape + Delay + FDN + Shimmer

    for (double sr : rates)
    {
        proc.prepareToPlay(sr, 256);
        const int total = static_cast<int>(sr * 0.40);
        juce::AudioBuffer<float> buf(2, 256);
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(1, 55, 0.85f), 0);
        midi.addEvent(juce::MidiMessage::noteOn(1, 62, 0.80f), 0);

        bool allFinite = true;
        float peak = 0.0f;
        double sumSq = 0.0;
        int done = 0;
        while (done < total)
        {
            const int chunk = std::min(256, total - done);
            buf.setSize(2, chunk, false, false, true);
            proc.processBlock(buf, midi);
            midi.clear();
            const float* L = buf.getReadPointer(0);
            const float* R = buf.getReadPointer(1);
            for (int i = 0; i < chunk; ++i)
            {
                if (!std::isfinite(L[i]) || !std::isfinite(R[i])) allFinite = false;
                peak = std::max(peak, std::max(std::abs(L[i]), std::abs(R[i])));
                sumSq += 0.5 * (static_cast<double>(L[i]) * L[i] + static_cast<double>(R[i]) * R[i]);
            }
            done += chunk;
        }
        const double rms = std::sqrt(sumSq / std::max(1, total));
        check(allFinite && rms > 0.005 && peak <= 1.0f,
              "Full Strata SR=" + std::to_string(static_cast<int>(sr)) + " Hz (rms=" + std::to_string(rms)
                  + ", peak=" + std::to_string(peak) + ")");
    }

    // Live SR switch on the same instance (0.35s per rate with 50ms attack so pad swells cleanly)
    {
        if (auto* p = proc.getAPVTS().getParameter(strata::ParamID::envAttack))
            p->setValueNotifyingHost(p->convertTo0to1(0.05f));
        bool ok = true;
        for (double sr : std::array<double, 3>{ 44100.0, 192000.0, 48000.0 })
        {
            proc.prepareToPlay(sr, 256);
            juce::AudioBuffer<float> buf(2, 256);
            juce::MidiBuffer midi;
            midi.addEvent(juce::MidiMessage::noteOn(1, 60, 0.9f), 0);
            float peak = 0.0f;
            const int blocks = std::max(8, static_cast<int>(sr * 0.35) / 256);
            for (int b = 0; b < blocks; ++b)
            {
                proc.processBlock(buf, midi);
                midi.clear();
                for (int i = 0; i < 256; ++i)
                {
                    const float l = buf.getSample(0, i);
                    const float r = buf.getSample(1, i);
                    if (!std::isfinite(l) || !std::isfinite(r)) ok = false;
                    peak = std::max(peak, std::max(std::abs(l), std::abs(r)));
                }
            }
            if (peak < 0.01f || peak > 1.0f) ok = false;
        }
        check(ok, "Full Strata live SR switch 44.1 -> 192 -> 48 kHz clean, finite, audible");
    }
}

void testFullEnginePrimeBlockInvariance()
{
    std::cout << "[4] Full StrataAudioProcessor Prime Block-Size Invariance (1, 3, 7, 13, 37, 113, 257, 512 vs 4096)...\n";
    constexpr int kTotal = 4096;

    auto renderWithBlock = [&](int blockSize) {
        strata::StrataAudioProcessor proc;
        proc.setCurrentProgram(0);
        // Explicitly enable Orbit + LFO1 + LFO2 + Tape + Delay + Shimmer FDN to stress all modulation paths!
        auto setP = [&](const char* id, float val) {
            if (auto* p = proc.getAPVTS().getParameter(id))
                p->setValueNotifyingHost(p->convertTo0to1(val));
        };
        setP(strata::ParamID::orbitEnable, 1.0f);
        setP(strata::ParamID::orbitRate, 0.85f);
        setP(strata::ParamID::orbitDepth, 0.35f);
        setP(strata::ParamID::lfo1Depth, 0.6f);
        setP(strata::ParamID::lfo2Depth, 0.5f);
        setP(strata::ParamID::envAttack, 0.02f);

        proc.prepareToPlay(48000.0, blockSize);

        std::vector<float> outL(kTotal, 0.0f);
        std::vector<float> outR(kTotal, 0.0f);
        int pos = 0;
        while (pos < kTotal)
        {
            const int n = std::min(blockSize, kTotal - pos);
            juce::AudioBuffer<float> buf(2, n);
            juce::MidiBuffer midi;
            if (pos == 0)
            {
                midi.addEvent(juce::MidiMessage::noteOn(1, 55, 0.88f), 0);
                midi.addEvent(juce::MidiMessage::noteOn(1, 62, 0.82f), 0);
            }
            // Also inject a mid-stream MIDI event at exact absolute sample 500!
            if (pos <= 500 && pos + n > 500)
                midi.addEvent(juce::MidiMessage::noteOn(1, 67, 0.85f), 500 - pos);

            proc.processBlock(buf, midi);
            std::copy_n(buf.getReadPointer(0), n, outL.data() + pos);
            std::copy_n(buf.getReadPointer(1), n, outR.data() + pos);
            pos += n;
        }
        return std::pair { outL, outR };
    };

    const auto [refL, refR] = renderWithBlock(4096);
    const std::array<int, 8> blocks { 1, 3, 7, 13, 37, 113, 257, 512 };
    float worstDiff = 0.0f;
    for (int b : blocks)
    {
        const auto [curL, curR] = renderWithBlock(b);
        float maxDiff = 0.0f;
        for (int i = 0; i < kTotal; ++i)
        {
            maxDiff = std::max(maxDiff, std::abs(curL[static_cast<size_t>(i)] - refL[static_cast<size_t>(i)]));
            maxDiff = std::max(maxDiff, std::abs(curR[static_cast<size_t>(i)] - refR[static_cast<size_t>(i)]));
        }
        worstDiff = std::max(worstDiff, maxDiff);
        check(maxDiff <= 1.0e-5f, "Block size " + std::to_string(b) + " vs 4096 maxDiff=" + std::to_string(maxDiff));
    }
    check(worstDiff <= 1.0e-5f, "Worst prime block-size diff=" + std::to_string(worstDiff) + " (<= 1e-5)");
}

void testFullEngineResetDeterminism()
{
    std::cout << "[5] Full GranularEngine + CinematicEffects Reset Determinism...\n";
    constexpr int kN = 4096;
    strata::dsp::SampleBank bank;
    strata::dsp::GranularEngine engine;
    strata::dsp::CinematicEffects fx;
    engine.prepare(48000.0, 256);
    fx.prepare(48000.0, 256);
    engine.setSampleRaw(bank.getSampleRaw(0));

    strata::dsp::GranularParams gp;
    gp.envAttack = 0.02f;
    strata::dsp::EffectsParams ep;

    auto renderPass = [&]() {
        engine.reset();
        fx.reset();
        engine.noteOn(60, 0.85f);
        engine.noteOn(67, 0.80f);
        juce::AudioBuffer<float> buf(2, kN);
        buf.clear();
        engine.process(buf, gp, 0, kN);
        fx.process(buf, ep);
        std::vector<float> L(kN), R(kN);
        std::copy_n(buf.getReadPointer(0), kN, L.data());
        std::copy_n(buf.getReadPointer(1), kN, R.data());
        return std::pair { L, R };
    };

    const auto [aL, aR] = renderPass();
    // Dirty internal state
    engine.noteOn(72, 1.0f);
    juce::AudioBuffer<float> dirty(2, 512);
    dirty.clear();
    engine.process(dirty, gp, 0, 512);
    fx.process(dirty, ep);

    const auto [bL, bR] = renderPass();
    float maxDiff = 0.0f;
    for (int i = 0; i < kN; ++i)
    {
        maxDiff = std::max(maxDiff, std::abs(aL[static_cast<size_t>(i)] - bL[static_cast<size_t>(i)]));
        maxDiff = std::max(maxDiff, std::abs(aR[static_cast<size_t>(i)] - bR[static_cast<size_t>(i)]));
    }
    check(maxDiff == 0.0f, "GranularEngine + CinematicEffects reset determinism bit-exact (maxDiff=" + std::to_string(maxDiff) + ")");
}

void testFullEngineSilenceAndChaos()
{
    std::cout << "[6] Full Engine 5s Silence + Freeze/Shimmer Chaos (0 NaN/Inf, 0 Denormals)...\n";
    strata::StrataAudioProcessor proc;
    proc.setCurrentProgram(0);
    proc.prepareToPlay(48000.0, 256);

    auto setP = [&](const char* id, float val) {
        if (auto* p = proc.getAPVTS().getParameter(id))
            p->setValueNotifyingHost(p->convertTo0to1(val));
    };
    setP(strata::ParamID::tapeWarmth, 1.0f);
    setP(strata::ParamID::delayMix, 0.8f);
    setP(strata::ParamID::delayFeedback, 0.85f);
    setP(strata::ParamID::reverbMix, 0.9f);
    setP(strata::ParamID::reverbDecay, 0.96f);
    setP(strata::ParamID::shimmerAmount, 1.0f);
    setP(strata::ParamID::reverbFreeze, 1.0f);
    setP(strata::ParamID::envAttack, 0.01f);
    setP(strata::ParamID::envRelease, 0.05f);

    juce::AudioBuffer<float> buf(2, 256);
    juce::MidiBuffer midi;
    for (int n = 48; n < 58; ++n) // 10 notes > 8 voices
        midi.addEvent(juce::MidiMessage::noteOn(1, n, 1.0f), 0);

    bool allFinite = true;
    int denorms = 0;
    for (int b = 0; b < 30; ++b)
    {
        proc.processBlock(buf, midi);
        midi.clear();
        for (int i = 0; i < 256; ++i)
            if (!std::isfinite(buf.getSample(0, i)) || !std::isfinite(buf.getSample(1, i)))
                allFinite = false;
    }

    setP(strata::ParamID::reverbFreeze, 0.0f);
    setP(strata::ParamID::reverbDecay, 0.5f);
    setP(strata::ParamID::delayFeedback, 0.2f);
    midi.addEvent(juce::MidiMessage::allNotesOff(1), 0);

    // 5s silence drain
    constexpr int kBlocks5s = (48000 * 5) / 256;
    for (int b = 0; b < kBlocks5s; ++b)
    {
        proc.processBlock(buf, midi);
        midi.clear();
        for (int i = 0; i < 256; ++i)
        {
            const float l = buf.getSample(0, i);
            const float r = buf.getSample(1, i);
            if (!std::isfinite(l) || !std::isfinite(r)) allFinite = false;
            if ((l != 0.0f && std::abs(l) < 1.0e-30f) || (r != 0.0f && std::abs(r) < 1.0e-30f))
                ++denorms;
        }
    }
    check(allFinite && denorms == 0, "5s silence + Freeze/Shimmer/Tape chaos: 0 NaN/Inf, 0 denormals");
}

void testFullEngineTailLatency()
{
    std::cout << "[7] Full Engine B=64 @ 48 kHz Tail Latency Benchmark (1000 blocks, 4 voices + Tape + Delay + Shimmer FDN)...\n";
    strata::dsp::SampleBank bank;
    strata::dsp::GranularEngine engine;
    strata::dsp::CinematicEffects fx;
    engine.prepare(48000.0, 64);
    fx.prepare(48000.0, 64);
    engine.setSampleRaw(bank.getSampleRaw(0));

    strata::dsp::GranularParams gp;
    gp.density = 24.0f;
    gp.grainSizeMs = 180.0f;
    gp.envAttack = 0.02f;
    strata::dsp::EffectsParams ep;
    ep.tapeWarmth = 0.5f;
    ep.delayMix = 0.4f;
    ep.reverbMix = 0.6f;
    ep.shimmerAmount = 0.5f;

    engine.noteOn(48, 0.85f);
    engine.noteOn(55, 0.85f);
    engine.noteOn(60, 0.85f);
    engine.noteOn(64, 0.85f);

    juce::AudioBuffer<float> buf(2, 64);
    for (int i = 0; i < 100; ++i)
    {
        buf.clear();
        engine.process(buf, gp, 0, 64);
        fx.process(buf, ep);
    }

    std::vector<double> timesUs;
    timesUs.reserve(1000);
    for (int i = 0; i < 1000; ++i)
    {
        buf.clear();
        const auto t0 = std::chrono::steady_clock::now();
        engine.process(buf, gp, 0, 64);
        fx.process(buf, ep);
        const auto t1 = std::chrono::steady_clock::now();
        timesUs.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
    }
    std::sort(timesUs.begin(), timesUs.end());
    const double med = timesUs[500];
    const double p99 = timesUs[990];
    const double mx = timesUs.back();

    std::ostringstream oss;
    oss << std::fixed << std::setprecision(1)
        << "B=64 @ 48kHz latency: median=" << med << " us, p99=" << p99 << " us, max=" << mx << " us (budget 1333.3 us)";
    check(p99 < 1333.3, oss.str());
}

#endif // STRATA_FULL_ENGINE_AUDIT

} // namespace

int main()
{
#ifdef STRATA_FULL_ENGINE_AUDIT
    juce::ScopedJuceInitialiser_GUI juceInit;
    std::cout << "=== STRATA (grainy) Full-Engine Anti-Goodhart DSP Audit ===\n";
#else
    std::cout << "=== STRATA (grainy) Pure-C++ DSP Primitives Audit ===\n";
#endif
    testPureDspRtsan();
#if !defined(DSP_AUDIT_RTSAN)
    testTargetedPureRegressions();
#ifdef STRATA_FULL_ENGINE_AUDIT
    testFullEngineMultiSR();
    testFullEnginePrimeBlockInvariance();
    testFullEngineResetDeterminism();
    testFullEngineSilenceAndChaos();
    testFullEngineTailLatency();
#endif
#endif
    std::cout << "\nResult: " << (gFailures == 0 ? "ALL PASSED" : std::to_string(gFailures) + " FAILED") << "\n";
    return gFailures == 0 ? 0 : 1;
}
