// Coverage matrix for the Physix Brass articulation layer.
// 6 instruments x 19 articulations x low/mid/high note x velocity {0.2, 1.0}
// x breath pressure {0.3, 1.35} x {44.1, 96} kHz. Each articulated render is
// compared with the neutral (upstream-identical) render of the same case:
//   - finite and peak <= 1.01
//   - speaks if the neutral render speaks (sustain RMS within 20 dB of neutral)
//   - sustained pitch within 35 cents of neutral (no overblown / regime flip)
// plus: CC1 at 20 and 127 with the level-shaping articulations, no level step when a neutral
// note re-strikes a voice still sounding Fortepiano, notes held 3 s keep sounding unless the articulation is staccato-range,
// and a legato line across the ensemble's section splits stays finite.
//   build: clang++ -std=c++20 -O2 -pthread -o brass_coverage tools/brass_coverage.cpp
#include "../brass/src/dsp/BrassSynth.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace physix_brass;

namespace
{
struct Result { bool finite = true; double peak = 0, rmsDb = -200, cents = NAN; };

BrassParams baseParams(int inst)
{
    BrassParams p;
    p.instrument     = static_cast<WindInstrument>(inst);
    p.ensembleSpread = inst == 0 ? 0.78 : 0.12;
    p.vibratoDepth   = 0.0;
    p.roomMix        = 0.0;
    return p;
}

double pitchCents(const std::vector<double>& x, double fs, double f0, int a, int b)
{
    // normalised autocorrelation peak near the expected period
    const int minLag = static_cast<int>(fs / (f0 * 1.3)), maxLag = static_cast<int>(fs / (f0 * 0.77));
    if (b - a < 2 * maxLag) return NAN;
    double best = -1, bestLag = minLag;
    for (int lag = minLag; lag <= maxLag; ++lag)
    {
        double c = 0, e0 = 0, e1 = 0;
        for (int i = a; i < b - lag; ++i) { c += x[i] * x[i + lag]; e0 += x[i] * x[i]; e1 += x[i + lag] * x[i + lag]; }
        const double r = c / std::sqrt(e0 * e1 + 1e-30);
        if (r > best) { best = r; bestLag = lag; }
    }
    if (best < 0.5) return NAN;
    // parabolic refinement
    auto rAt = [&](int lag) { double c = 0, e0 = 0, e1 = 0; for (int i = a; i < b - lag; ++i) { c += x[i] * x[i + lag]; e0 += x[i] * x[i]; e1 += x[i + lag] * x[i + lag]; } return c / std::sqrt(e0 * e1 + 1e-30); };
    const int L = static_cast<int>(bestLag);
    const double y0 = rAt(L - 1), y1 = best, y2 = rAt(L + 1);
    const double d = 0.5 * (y0 - y2) / (y0 - 2 * y1 + y2 + 1e-30);
    return 1200.0 * std::log2((fs / (L + d)) / f0);
}

Result render(BrassParams p, int note, double vel, double fs, double holdSec, double winA, double winB, int cc1 = -1)
{
    BrassSynth s;
    s.prepare(fs);
    s.setParameters(p);
    if (cc1 >= 0) s.controller(1, cc1);
    const int n = static_cast<int>((holdSec + 0.4) * fs);
    std::vector<double> x(static_cast<size_t>(n));
    Result r;
    s.noteOn(note, vel);
    for (int i = 0; i < n; ++i)
    {
        if (i == static_cast<int>(holdSec * fs)) s.noteOff(note);
        float l = 0, rr = 0;
        s.renderSample(l, rr);
        r.finite = r.finite && std::isfinite(l) && std::isfinite(rr);
        r.peak = std::max({ r.peak, (double) std::abs(l), (double) std::abs(rr) });
        x[static_cast<size_t>(i)] = 0.5 * (l + rr);
    }
    const int a = static_cast<int>(winA * fs), b = static_cast<int>(winB * fs);
    double e = 0;
    for (int i = a; i < b; ++i) e += x[i] * x[i];
    r.rmsDb = 10 * std::log10(e / std::max(1, b - a) + 1e-30);
    const double f0 = 440.0 * std::pow(2.0, (note - 69) / 12.0);
    r.cents = pitchCents(x, fs, f0, a, b);
    return r;
}

bool pitchAxisArt(int a)
{
    // articulations whose sustained pitch is meant to differ from neutral
    return a == 13 /*Doit*/ || a == 12 /*Fall*/ || a == 14 /*Shake*/ || a == 15 /*Flutter AM*/ || a == 16 /*Growl*/ || a == 17 /*Half Valve*/;
}
} // namespace

int main()
{
    const int notes[6][3] = { { 41, 58, 74 }, { 41, 55, 72 }, { 55, 67, 81 }, { 40, 50, 65 }, { 52, 64, 79 }, { 60, 72, 88 } };
    const double rates[2] = { 44100.0, 96000.0 };
    std::atomic<int> cases{ 0 }, fails{ 0 };
    std::mutex io;
    auto report = [&](const std::string& s) { std::lock_guard<std::mutex> g(io); std::printf("%s\n", s.c_str()); };

    std::vector<std::thread> th;
    for (int si = 0; si < 2; ++si)
        for (int inst = 0; inst < 6; ++inst)
            th.emplace_back([&, si, inst] {
                const double fs = rates[si];
                for (int ni = 0; ni < 3; ++ni)
                    for (double vel : { 0.2, 1.0 })
                        for (double bp : { 0.3, 1.35 })
                        {
                            auto p = baseParams(inst);
                            p.breathPressure = bp;
                            const int note = notes[inst][ni];
                            const Result ref    = render(p, note, vel, fs, 1.2, 0.6, 1.1);
                            const Result refAtk = render(p, note, vel, fs, 1.2, 0.01, 0.06);
                            for (int a = 0; a < kNumNamedArts - 1; ++a)
                            {
                                auto q = p; q.artA = q.artB = a;
                                const bool shortArt = kNamedArts[a].v[kArtLength] >= 0.5;
                                const Result r = shortArt ? render(q, note, vel, fs, 1.2, 0.01, 0.06)
                                                          : render(q, note, vel, fs, 1.2, 0.6, 1.1);
                                ++cases;
                                std::string why;
                                if (!r.finite) why += " non-finite";
                                if (r.peak > 1.01) why += " peak=" + std::to_string(r.peak);
                                const Result& rr = shortArt ? refAtk : ref;   // short notes: compare attack windows
                                const bool refSpeaks = rr.rmsDb > -70;
                                if (refSpeaks && r.rmsDb < rr.rmsDb - 20) why += " silent(" + std::to_string((int) r.rmsDb) + " vs " + std::to_string((int) rr.rmsDb) + " dB)";
                                if (!shortArt && !pitchAxisArt(a) && refSpeaks && std::isfinite(ref.cents)
                                    && (!std::isfinite(r.cents) || std::abs(r.cents - ref.cents) > 35))
                                    why += " pitch " + (std::isfinite(r.cents) ? std::to_string((int) r.cents) + "c" : std::string("unpitched")) + " vs neutral " + std::to_string((int) ref.cents) + "c";
                                if (!why.empty())
                                {
                                    ++fails;
                                    char buf[200];
                                    std::snprintf(buf, sizeof buf, "FAIL sr=%.0f inst=%d note=%d vel=%.1f bp=%.2f art=%-13s",
                                                  fs, inst, note, vel, bp, std::string(kNamedArts[a].name).c_str());
                                    report(buf + why);
                                }
                            }
                        }
            });
    for (auto& t : th) t.join();

    // Quiet and loud CC1 with the level-shaping articulations: must still speak.
    int cc1Fails = 0, cc1Cases = 0;
    for (int cc : { 20, 127 })
        for (int inst = 0; inst < 6; ++inst)
            for (int ni = 0; ni < 3; ++ni)
                for (double vel : { 0.2, 1.0 })
                    for (double bp : { 0.3, 0.78, 1.35 })
                    {
                        auto p = baseParams(inst); p.breathPressure = bp;
                        const Result ref = render(p, notes[inst][ni], vel, 44100.0, 1.2, 0.6, 1.1, cc);
                        for (int a : { 6 /*Sforzando*/, 7 /*Fortepiano*/, 8 /*Swell*/, 17 /*Half Valve*/ })
                        {
                            auto q = p; q.artA = q.artB = a;
                            const Result r = render(q, notes[inst][ni], vel, 44100.0, 1.2, 0.6, 1.1, cc);
                            ++cc1Cases;
                            if (!r.finite || r.peak > 1.01 || (ref.rmsDb > -80 && r.rmsDb < ref.rmsDb - 20))
                            {
                                ++cc1Fails;
                                char buf[200];
                                std::snprintf(buf, sizeof buf, "FAIL CC1=%d inst=%d note=%d vel=%.1f bp=%.2f art=%s: %.0f vs %.0f dB peak %.2f",
                                              cc, inst, notes[inst][ni], vel, bp, std::string(kNamedArts[a].name).c_str(), r.rmsDb, ref.rmsDb, r.peak);
                                report(buf);
                            }
                        }
                    }

    // A neutral note re-struck on a voice still sounding Fortepiano must not jump in level.
    int carryFails = 0;
    for (int inst : { 2, 4 })
    {
        auto p = baseParams(inst); auto q = p; q.artA = q.artB = 7;
        BrassSynth s; s.prepare(44100.0); s.setParameters(q);
        const int n = static_cast<int>(2.4 * 44100.0);
        double prev = 0, stepFirstOnset = 0, stepRestrike = 0;
        for (int i = 0; i < n; ++i)
        {
            if (i == 0) s.noteOn(67, 0.8);
            if (i == static_cast<int>(1.8 * 44100.0)) { auto r = p; r.artA = r.artB = kArtCustom; s.setParameters(r); s.noteOn(67, 0.8); }
            float l = 0, rr = 0; s.renderSample(l, rr);
            const double x = 0.5 * (l + rr), d = std::abs(x - prev); prev = x;
            if (i < static_cast<int>(0.1 * 44100.0)) stepFirstOnset = std::max(stepFirstOnset, d);
            else if (i >= static_cast<int>(1.8 * 44100.0) && i < static_cast<int>(1.9 * 44100.0)) stepRestrike = std::max(stepRestrike, d);
        }
        if (stepRestrike > 1.5 * stepFirstOnset)
        {
            ++carryFails;
            report("FAIL inst=" + std::to_string(inst) + " neutral after Fortepiano steps " + std::to_string(stepRestrike) + " vs onset " + std::to_string(stepFirstOnset));
        }
    }

    // Held 3 s: only staccato-range articulations may stop on their own.
    int holdFails = 0;
    for (int a = 0; a < kNumNamedArts - 1; ++a)
    {
        if (kNamedArts[a].v[kArtLength] >= 0.5) continue;
        auto q = baseParams(2); q.artA = q.artB = a;
        const Result r = render(q, 67, 0.8, 48000.0, 3.0, 2.7, 2.95);
        if (r.rmsDb < -60) { ++holdFails; report("FAIL hold-3s " + std::string(kNamedArts[a].name) + " stopped while held (" + std::to_string((int) r.rmsDb) + " dB)"); }
    }

    // Legato line across the ensemble splits (49->50, 63->64 and back) stays finite and sounding.
    int splitFails = 0;
    {
        auto p = baseParams(0); p.artA = p.artB = 1;
        BrassSynth s; s.prepare(48000.0); s.setParameters(p);
        const int line[] = { 47, 49, 50, 52, 62, 63, 64, 66, 64, 63, 50, 49 };
        bool finite = true; double peak = 0, minRms = 1e9;
        int prev = -1;
        for (int k = 0; k < 12; ++k)
        {
            s.noteOn(line[k], 0.8);
            double e = 0;
            for (int i = 0; i < 14400; ++i)
            {
                if (i == 960 && prev >= 0) s.noteOff(prev);
                float l = 0, r = 0; s.renderSample(l, r);
                finite = finite && std::isfinite(l) && std::isfinite(r);
                peak = std::max(peak, (double) std::abs(l));
                if (i > 7200) e += 0.25 * (l + r) * (l + r);
            }
            minRms = std::min(minRms, 10 * std::log10(e / 7200 + 1e-30));
            prev = line[k];
        }
        if (!finite || peak > 1.01 || minRms < -60) { ++splitFails; report("FAIL ensemble legato across splits: finite=" + std::to_string(finite) + " peak=" + std::to_string(peak) + " minRms=" + std::to_string(minRms)); }
    }

    std::printf("\ncoverage: %d articulated cases, %d failed; CC1 %d/%d failed; carry-over %d; hold-3s %d; ensemble split-slur %d\n",
                cases.load(), fails.load(), cc1Fails, cc1Cases, carryFails, holdFails, splitFails);
    return (fails == 0 && cc1Fails == 0 && carryFails == 0 && holdFails == 0 && splitFails == 0) ? 0 : 1;
}
