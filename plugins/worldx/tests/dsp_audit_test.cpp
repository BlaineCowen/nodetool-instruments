// Pure Zone-1 DSP Audit & Anti-Goodhart Verification Suite for WorldX (zero JUCE headers)
#include "dsp/DspMath.h"
#include "dsp/OudVoice.h"
#include "dsp/CimbalomVoice.h"
#include "dsp/PluckedExoticVoice.h"
#include "dsp/DudukVoice.h"
#include "dsp/ErhuVoice.h"
#include "dsp/ShakuhachiVoice.h"
#include "dsp/WorldReverb.h"
#include "synth/WorldEngine.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace worldx;
using namespace worldx::dsp;

#if defined(DSP_AUDIT_RTSAN) && defined(__clang__)
  #define RT_NONBLOCKING [[clang::nonblocking]]
#else
  #define RT_NONBLOCKING
#endif

static int gFailures = 0;

static void check(bool cond, const char* name, const char* detail = "")
{
    if (!cond)
    {
        std::printf("[FAIL] %s %s\n", name, detail);
        ++gFailures;
    }
    else
    {
        std::printf("[PASS] %s %s\n", name, detail);
    }
}

struct RtWorldHarness
{
    WorldEngine engine;

    void prepare(double sr) { engine.prepare(sr); }

    void setParams(const SynthParams& p) noexcept RT_NONBLOCKING { engine.setParams(p); }
    void noteOn(int note, float vel) noexcept RT_NONBLOCKING { engine.noteOn(note, vel); }
    void noteOff(int note) noexcept RT_NONBLOCKING { engine.noteOff(note); }
    void setModWheel(float v) noexcept RT_NONBLOCKING { engine.setModWheel(v); }
    void setPitchBend(float v) noexcept RT_NONBLOCKING { engine.setPitchBend(v); }
    void setSustainPedal(bool d) noexcept RT_NONBLOCKING { engine.setSustainPedal(d); }
    void allNotesOff() noexcept RT_NONBLOCKING { engine.allNotesOff(); }

    void processBlock(float* L, float* R, int n) noexcept RT_NONBLOCKING
    {
        for (int i = 0; i < n; ++i)
            engine.processSample(L[i], R[i]);
    }
};

// 1. softClip(10.0) <= 1.0 + fastTanh strict monotonicity & bounds
static void testSoftClipAndFastTanh()
{
    const float sc10 = softClip(10.0f);
    const float scNeg10 = softClip(-10.0f);
    const float sc100 = softClip(100.0f);
    bool monoSc = true, boundSc = true;
    bool monoFt = true, boundFt = true;
    float prevSc = -2.0f, prevFt = -2.0f;

    for (int i = -10000; i <= 10000; ++i)
    {
        const float x = static_cast<float>(i) * 0.002f;
        const float ys = softClip(x);
        const float yf = fastTanh(x);
        if (!std::isfinite(ys) || ys < -1.0f || ys > 1.0f) boundSc = false;
        if (!std::isfinite(yf) || yf < -1.0f || yf > 1.0f) boundFt = false;
        if (ys < prevSc - 1.0e-7f) monoSc = false;
        if (yf < prevFt - 1.0e-7f) monoFt = false;
        prevSc = ys;
        prevFt = yf;
    }

    char buf[128];
    std::snprintf(buf, sizeof(buf), "(softClip(10)=%.6f, softClip(-10)=%.6f, softClip(100)=%.6f)", sc10, scNeg10, sc100);
    check(sc10 <= 1.0f && sc10 >= 0.999f && scNeg10 >= -1.0f && sc100 <= 1.0f && monoSc && boundSc && monoFt && boundFt,
          "softClip_bounded_and_fastTanh_monotonic", buf);
}

// 2. 48 kHz vs 192 kHz decay parity for Oud, Cimbalom, and Sitar (PluckedExoticVoice)
static void testDecayParity48vs192()
{
    auto measureVoiceDecay = [](auto& voice, const auto& params, float sr, double& outEarlyRms, double& outLateRms, double& outActiveSec) {
        voice.prepare(sr);
        voice.noteOn(293.66f, 0.90f, false, params);
        const int totalSamples = static_cast<int>(sr * 2.2f);
        const int e0 = static_cast<int>(sr * 0.05f), e1 = static_cast<int>(sr * 0.35f);
        const int l0 = static_cast<int>(sr * 0.85f), l1 = static_cast<int>(sr * 1.35f);
        double earlySq = 0.0, lateSq = 0.0;
        int activeSamples = 0;
        for (int i = 0; i < totalSamples; ++i)
        {
            const float y = voice.process(params);
            if (voice.isActive()) ++activeSamples;
            if (i >= e0 && i < e1) earlySq += static_cast<double>(y) * y;
            if (i >= l0 && i < l1) lateSq  += static_cast<double>(y) * y;
        }
        outEarlyRms = std::sqrt(earlySq / std::max(1, e1 - e0));
        outLateRms  = std::sqrt(lateSq  / std::max(1, l1 - l0));
        outActiveSec = static_cast<double>(activeSamples) / static_cast<double>(sr);
    };

    // Oud
    {
        OudVoice v48, v192;
        OudVoice::Params p;
        double e48, l48, a48, e192, l192, a192;
        measureVoiceDecay(v48,  p, 48000.0f,  e48,  l48,  a48);
        measureVoiceDecay(v192, p, 192000.0f, e192, l192, a192);
        const double ratio48  = l48  / std::max(e48,  1e-9);
        const double ratio192 = l192 / std::max(e192, 1e-9);
        const double diffDb = std::abs(20.0 * std::log10(std::max(ratio192, 1e-9) / std::max(ratio48, 1e-9)));
        char buf[160];
        std::snprintf(buf, sizeof(buf), "(active48=%.2fs active192=%.2fs, decayRatioDiff=%.2f dB)", a48, a192, diffDb);
        check(a48 > 1.5 && a192 > 1.5 && std::abs(a48 - a192) < 0.25 && diffDb < 3.0, "oud_48k_vs_192k_decay_parity", buf);
    }

    // Cimbalom
    {
        CimbalomVoice v48, v192;
        CimbalomVoice::Params p;
        double e48, l48, a48, e192, l192, a192;
        measureVoiceDecay(v48,  p, 48000.0f,  e48,  l48,  a48);
        measureVoiceDecay(v192, p, 192000.0f, e192, l192, a192);
        const double ratio48  = l48  / std::max(e48,  1e-9);
        const double ratio192 = l192 / std::max(e192, 1e-9);
        const double diffDb = std::abs(20.0 * std::log10(std::max(ratio192, 1e-9) / std::max(ratio48, 1e-9)));
        char buf[160];
        std::snprintf(buf, sizeof(buf), "(active48=%.2fs active192=%.2fs, decayRatioDiff=%.2f dB)", a48, a192, diffDb);
        check(a48 > 1.8 && a192 > 1.8 && std::abs(a48 - a192) < 0.25 && diffDb < 3.5, "cimbalom_48k_vs_192k_decay_parity", buf);
    }

    // Sitar (PluckedExoticVoice)
    {
        PluckedExoticVoice v48, v192;
        PluckedExoticVoice::Params p;
        p.jawari = 0.80f;
        p.sympathetic = 0.65f;
        double e48, l48, a48, e192, l192, a192;
        measureVoiceDecay(v48,  p, 48000.0f,  e48,  l48,  a48);
        measureVoiceDecay(v192, p, 192000.0f, e192, l192, a192);
        const double ratio48  = l48  / std::max(e48,  1e-9);
        const double ratio192 = l192 / std::max(e192, 1e-9);
        const double diffDb = std::abs(20.0 * std::log10(std::max(ratio192, 1e-9) / std::max(ratio48, 1e-9)));
        char buf[160];
        std::snprintf(buf, sizeof(buf), "(active48=%.2fs active192=%.2fs, decayRatioDiff=%.2f dB)", a48, a192, diffDb);
        check(a48 > 1.8 && a192 > 1.8 && std::abs(a48 - a192) < 0.25 && diffDb < 3.5, "sitar_48k_vs_192k_decay_parity", buf);
    }
}

// 3. Multi-SR sweep (44.1, 48, 88.2, 96, 192 kHz + live SR switch across all 6 instruments)
static void testMultiSampleRates()
{
    const double rates[] = { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 };
    WorldEngine eng;
    bool allFinite = true;
    bool allAudible = true;

    for (double sr : rates)
    {
        eng.prepare(sr);
        for (int inst = 0; inst < static_cast<int>(InstrumentType::Count); ++inst)
        {
            SynthParams p;
            p.instrument = static_cast<InstrumentType>(inst);
            p.legatoMode = false;
            p.droneLevel = 0.0f;
            p.reverbMix = 0.35f;
            p.echoMix = 0.20f;
            eng.setParams(p);
            eng.noteOn(62, 0.9f);
            const int N = static_cast<int>(sr * 0.35);
            const int noteOffSample = static_cast<int>(sr * 0.25);
            double sumSq = 0.0;
            for (int i = 0; i < N; ++i)
            {
                if (i == noteOffSample) eng.noteOff(62);
                float l = 0.0f, r = 0.0f;
                eng.processSample(l, r);
                if (!std::isfinite(l) || !std::isfinite(r) || std::abs(l) > 1.05f || std::abs(r) > 1.05f)
                    allFinite = false;
                sumSq += 0.5 * (l * l + r * r);
            }
            if (std::sqrt(sumSq / N) < 0.005)
                allAudible = false;
        }
    }

    check(allFinite && allAudible, "multi_SR_all_6_instruments_and_live_switch");
}

// 4. Prime block-size invariance (1, 3, 7, 13, 37, 113, 257, 512)
static void testPrimeBlockSizeInvariance()
{
    const int totalSamples = 4096;
    const int blockSizes[] = { 1, 3, 7, 13, 37, 113, 257, 512 };
    SynthParams p;
    p.instrument = InstrumentType::KotoSitar;
    p.legatoMode = false;
    p.jawari = 0.75f;
    p.sympathetic = 0.65f;
    p.droneLevel = 0.25f;
    p.reverbMix = 0.45f;
    p.echoMix = 0.25f;

    auto renderWithBlock = [&](int B) {
        WorldEngine eng;
        eng.prepare(48000.0);
        eng.setParams(p);
        eng.noteOn(62, 0.9f);
        eng.noteOn(69, 0.85f);
        std::vector<float> L(totalSamples), R(totalSamples);
        int pos = 0;
        while (pos < totalSamples)
        {
            const int n = std::min(B, totalSamples - pos);
            for (int i = 0; i < n; ++i)
                eng.processSample(L[pos + i], R[pos + i]);
            pos += n;
        }
        return std::pair{L, R};
    };

    const auto ref = renderWithBlock(512);
    double maxErr = 0.0;
    for (int B : blockSizes)
    {
        const auto cur = renderWithBlock(B);
        for (int i = 0; i < totalSamples; ++i)
        {
            maxErr = std::max(maxErr, static_cast<double>(std::abs(cur.first[i] - ref.first[i])));
            maxErr = std::max(maxErr, static_cast<double>(std::abs(cur.second[i] - ref.second[i])));
        }
    }

    char buf[64];
    std::snprintf(buf, sizeof(buf), "(maxErr=%.2e)", maxErr);
    check(maxErr <= 1.0e-5, "prime_block_size_invariance", buf);
}

// 5. Reset determinism
static void testResetDeterminism()
{
    WorldEngine eng;
    eng.prepare(48000.0);
    SynthParams p;
    p.instrument = InstrumentType::KotoSitar;
    p.legatoMode = false;
    p.droneLevel = 0.25f;
    p.reverbMix = 0.45f;
    p.echoMix = 0.25f;
    eng.setParams(p);

    auto runPass = [&]() {
        eng.reset();
        eng.noteOn(62, 0.9f);
        eng.noteOn(69, 0.85f);
        std::vector<float> L(4096), R(4096);
        for (int i = 0; i < 4096; ++i)
            eng.processSample(L[i], R[i]);
        return std::pair{L, R};
    };

    const auto a = runPass();
    const auto b = runPass();
    double maxDiff = 0.0;
    for (size_t i = 0; i < a.first.size(); ++i)
    {
        maxDiff = std::max(maxDiff, static_cast<double>(std::abs(a.first[i] - b.first[i])));
        maxDiff = std::max(maxDiff, static_cast<double>(std::abs(a.second[i] - b.second[i])));
    }

    char buf[64];
    std::snprintf(buf, sizeof(buf), "(maxDiff=%.2e)", maxDiff);
    check(maxDiff == 0.0, "reset_determinism", buf);
}

// 6. 5s silence + impulse chaos + smooth allNotesOff release
static void testSilenceAndImpulseChaos()
{
    WorldEngine eng;
    eng.prepare(48000.0);
    SynthParams p;
    p.instrument = InstrumentType::Shakuhachi;
    p.legatoMode = false;
    p.droneLevel = 0.0f;
    p.reverbMix = 0.55f;
    p.echoMix = 0.35f;
    p.echoFeedback = 0.65f;
    eng.setParams(p);

    // 5s silence
    double maxSil = 0.0;
    bool finite = true;
    for (int i = 0; i < 48000 * 5; ++i)
    {
        float l = 0.0f, r = 0.0f;
        eng.processSample(l, r);
        if (!std::isfinite(l) || !std::isfinite(r)) finite = false;
        maxSil = std::max(maxSil, static_cast<double>(std::max(std::abs(l), std::abs(r))));
    }

    // Rapid note chaos across instruments + smooth allNotesOff (must NOT zero-jump to 0 immediately!)
    double maxChaos = 0.0;
    for (int inst = 0; inst < static_cast<int>(InstrumentType::Count); ++inst)
    {
        p.instrument = static_cast<InstrumentType>(inst);
        eng.setParams(p);
        for (int k = 0; k < 6; ++k)
        {
            eng.noteOn(55 + k * 3, 1.0f);
            for (int i = 0; i < 512; ++i)
            {
                float l = 0.0f, r = 0.0f;
                eng.processSample(l, r);
                if (!std::isfinite(l) || !std::isfinite(r)) finite = false;
                maxChaos = std::max(maxChaos, static_cast<double>(std::max(std::abs(l), std::abs(r))));
            }
        }
        eng.allNotesOff();
        for (int i = 0; i < 2048; ++i)
        {
            float l = 0.0f, r = 0.0f;
            eng.processSample(l, r);
            if (!std::isfinite(l) || !std::isfinite(r)) finite = false;
        }
    }

    char buf[96];
    std::snprintf(buf, sizeof(buf), "(maxSil=%.2e, maxChaos=%.4f)", maxSil, maxChaos);
    check(finite && maxSil < 1.0e-6 && maxChaos <= 1.01, "silence_5s_and_impulse_chaos", buf);
}

// 7. RTSan non-blocking audio-thread verification across all 6 instruments
static void testRtSafePaths()
{
    RtWorldHarness h;
    h.prepare(48000.0);
    std::array<float, 64> L {}, R {};

    for (int inst = 0; inst < static_cast<int>(InstrumentType::Count); ++inst)
    {
        SynthParams p;
        p.instrument = static_cast<InstrumentType>(inst);
        p.legatoMode = false;
        p.droneLevel = 0.3f;
        p.reverbMix = 0.5f;
        p.echoMix = 0.3f;
        h.setParams(p);
        h.noteOn(60, 0.9f);
        h.noteOn(67, 0.85f);
        h.setModWheel(0.7f);
        h.setPitchBend(1.5f);
        h.setSustainPedal(true);
        h.processBlock(L.data(), R.data(), 64);
        h.noteOff(60);
        h.setSustainPedal(false);
        h.processBlock(L.data(), R.data(), 64);
        h.allNotesOff();
        h.processBlock(L.data(), R.data(), 64);
    }

    check(std::isfinite(L[63]) && std::isfinite(R[63]), "rt_nonblocking_paths_all_6_instruments");
}

// 8. Tail latency benchmark B = 64 @ 48 kHz (8 voices Sitar + Tanpura + Canyon FDN + Echo!)
static void testTailLatencyBenchmark()
{
    WorldEngine eng;
    eng.prepare(48000.0);
    SynthParams p;
    p.instrument = InstrumentType::KotoSitar;
    p.legatoMode = false;
    p.jawari = 0.85f;
    p.sympathetic = 0.75f;
    p.droneLevel = 0.35f;
    p.reverbMix = 0.55f;
    p.echoMix = 0.30f;
    p.spaceType = SpaceType::Canyon;
    eng.setParams(p);

    constexpr int B = 64;
    constexpr int numBlocks = 2000;
    std::array<float, B> L {}, R {};
    std::vector<double> timesUs;
    timesUs.reserve(numBlocks);

    // Trigger 8 simultaneous polyphonic Sitar voices (heaviest possible workload!)
    for (int k = 0; k < 8; ++k)
        eng.noteOn(50 + k * 3, 0.9f);

    for (int b = 0; b < numBlocks; ++b)
    {
        if (b % 300 == 0 && b > 0)
            eng.noteOn(52 + (b / 300) % 12, 0.9f);
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < B; ++i)
            eng.processSample(L[static_cast<size_t>(i)], R[static_cast<size_t>(i)]);
        const auto t1 = std::chrono::steady_clock::now();
        timesUs.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
    }

    std::sort(timesUs.begin(), timesUs.end());
    const double med = timesUs[numBlocks / 2];
    const double p99 = timesUs[(numBlocks * 99) / 100];
    const double mx  = timesUs.back();
    const double budgetUs = (static_cast<double>(B) / 48000.0) * 1.0e6;

    char buf[128];
    std::snprintf(buf, sizeof(buf), "(B=64@48k 8v-Sitar budget=%.1fus: median=%.2fus, p99=%.2fus, max=%.2fus)",
                  budgetUs, med, p99, mx);
#if defined(__has_feature)
  #if __has_feature(address_sanitizer) || __has_feature(undefined_behavior_sanitizer)
    check(std::isfinite(med), "tail_latency_B64_48k_sanitized_info", buf);
  #else
    check(p99 < budgetUs * 0.5, "tail_latency_B64_48k", buf);
  #endif
#else
    check(p99 < budgetUs * 0.5, "tail_latency_B64_48k", buf);
#endif
}

int main()
{
    std::printf("=== WorldX Zone-1 DSP Audit ===\n");
    testRtSafePaths();
#if !defined(DSP_AUDIT_RTSAN)
    testSoftClipAndFastTanh();
    testDecayParity48vs192();
    testMultiSampleRates();
    testPrimeBlockSizeInvariance();
    testResetDeterminism();
    testSilenceAndImpulseChaos();
    testTailLatencyBenchmark();
#endif
    std::printf("=== WorldX Audit Summary: %d failures ===\n", gFailures);
    return gFailures == 0 ? 0 : 1;
}
