// Headless Physix Brass renderer: plays a text event script through BrassSynth
// and writes a 32-bit float stereo WAV. Used for regression (bit-exact compare)
// and for measuring articulations without a host.
//
// Script lines (times in seconds, '#' starts a comment):
//   sr 48000                  sample rate (first line only)
//   len 6.0                   total length
//   param <name> <value>      BrassParams field (see applyParam)
//   on  <t> <note> <vel01>    note on
//   off <t> <note>            note off
//   cc  <t> <num> <0..127>    MIDI controller
//   bend <t> <-1..1>          pitch bend
//   set <t> <name> <value>    timed param change (art_<axis> sets a Custom axis)
#include "../brass/src/dsp/BrassSynth.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

using namespace physix_brass;

namespace
{
struct Event
{
    double      t    = 0.0;
    std::string kind;
    double      a = 0.0, b = 0.0;
    std::string name;
};

bool applyParam(BrassParams& p, const std::string& n, double v)
{
    if (n == "instrument")     { p.instrument = static_cast<WindInstrument>(static_cast<int>(v)); return true; }
    if (n == "breathPressure") { p.breathPressure = v; return true; }
    if (n == "lipTension")     { p.lipTension = v; return true; }
    if (n == "flareBright")    { p.flareBright = v; return true; }
    if (n == "ensembleSpread") { p.ensembleSpread = v; return true; }
    if (n == "attackSec")      { p.attackSec = v; return true; }
    if (n == "releaseSec")     { p.releaseSec = v; return true; }
    if (n == "vibratoRate")    { p.vibratoRate = v; return true; }
    if (n == "vibratoDepth")   { p.vibratoDepth = v; return true; }
    if (n == "slideGlideSec")  { p.slideGlideSec = v; return true; }
    if (n == "cuivreDrive")    { p.cuivreDrive = v; return true; }
    if (n == "roomMix")        { p.roomMix = v; return true; }
    if (n == "masterGain")     { p.masterGain = v; return true; }
#ifndef PHYSIX_BRASS_BASELINE   // the upstream engine (regression baseline) has no articulation layer
    if (n == "artA")           { p.artA = static_cast<int>(v); return true; }
    if (n == "artB")           { p.artB = static_cast<int>(v); return true; }
    if (n == "artBlend")       { p.artBlend = v; return true; }
    if (n == "velToBlend")     { p.velToBlend = v; return true; }
    if (n == "velToDynamics")  { p.velToDynamics = v; return true; }
    if (n == "velToAttack")    { p.velToAttack = v; return true; }
    if (n == "attackHardness") { p.attackHardness = v; return true; }
    if (n == "muteMorph")      { p.muteMorph = v; return true; }
    if (n == "wah")            { p.wah = v; return true; }
    if (n == "bendRangeSemis") { p.bendRangeSemis = v; return true; }
    if (n == "keyswitches")    { p.keyswitches = v > 0.5; return true; }
    for (size_t i = 0; i < kArtDims.size(); ++i)
        if (n == "art_" + std::string(kArtDims[i].id)) { p.customArt[i] = v; return true; }
#endif
    return false;
}

void writeWavF32(const std::string& path, const std::vector<float>& inter, int sr)
{
    std::ofstream out(path, std::ios::binary);
    auto w16 = [&](uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };
    auto w32 = [&](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    const uint32_t dataSize = static_cast<uint32_t>(inter.size() * 4);
    out.write("RIFF", 4); w32(36 + dataSize); out.write("WAVE", 4);
    out.write("fmt ", 4); w32(16); w16(3); w16(2);
    w32(static_cast<uint32_t>(sr)); w32(static_cast<uint32_t>(sr * 8)); w16(8); w16(32);
    out.write("data", 4); w32(dataSize);
    out.write(reinterpret_cast<const char*>(inter.data()), static_cast<std::streamsize>(dataSize));
}
} // namespace

int main(int argc, char** argv)
{
    if (argc < 3)
    {
        std::cerr << "usage: render_brass <script.txt> <out.wav>\n";
        return 2;
    }
    std::ifstream in(argv[1]);
    if (!in) { std::cerr << "cannot open " << argv[1] << "\n"; return 2; }

    int sr = 48000;
    double len = 4.0;
    BrassParams params;
    std::vector<Event> events;
    std::string line;
    while (std::getline(in, line))
    {
        if (auto h = line.find('#'); h != std::string::npos) line.resize(h);
        std::istringstream ss(line);
        std::string k;
        if (!(ss >> k)) continue;
        if (k == "sr")  { ss >> sr; continue; }
        if (k == "len") { ss >> len; continue; }
        if (k == "param")
        {
            std::string n; double v = 0.0; ss >> n >> v;
            if (!applyParam(params, n, v)) { std::cerr << "unknown param " << n << "\n"; return 2; }
            continue;
        }
        Event e; e.kind = k;
        ss >> e.t;
        if (k == "on")        ss >> e.a >> e.b;
        else if (k == "off")  ss >> e.a;
        else if (k == "cc")   ss >> e.a >> e.b;
        else if (k == "bend") ss >> e.a;
        else if (k == "set")  ss >> e.name >> e.a;   // timed param change
        else { std::cerr << "unknown event " << k << "\n"; return 2; }
        events.push_back(e);
    }
    std::stable_sort(events.begin(), events.end(), [](const Event& x, const Event& y) { return x.t < y.t; });

    BrassSynth synth;
    synth.prepare(static_cast<double>(sr));
    synth.setParameters(params);

    const int n = static_cast<int>(len * sr);
    std::vector<float> inter(static_cast<size_t>(n) * 2, 0.0f);
    size_t ei = 0;
    constexpr int kBlock = 256; // parameters are pushed once per block, as in the plugin
    for (int i = 0; i < n; ++i)
    {
        if (i % kBlock == 0)
            synth.setParameters(params);
        while (ei < events.size() && events[ei].t * sr <= i)
        {
            const auto& e = events[ei++];
            if (e.kind == "on")        synth.noteOn(static_cast<int>(e.a), e.b);
            else if (e.kind == "off")  synth.noteOff(static_cast<int>(e.a));
            else if (e.kind == "set")
            {
                applyParam(params, e.name, e.a);
                synth.setParameters(params);
            }
#ifndef PHYSIX_BRASS_BASELINE
            else if (e.kind == "cc")   synth.controller(static_cast<int>(e.a), static_cast<int>(e.b));
            else if (e.kind == "bend") synth.pitchBend(e.a);
#endif
            else { std::cerr << "event " << e.kind << " not supported by this synth\n"; return 2; }
        }
        float l = 0.0f, r = 0.0f;
        synth.renderSample(l, r);
        inter[static_cast<size_t>(i) * 2]     = l;
        inter[static_cast<size_t>(i) * 2 + 1] = r;
    }
    writeWavF32(argv[2], inter, sr);
    return 0;
}
