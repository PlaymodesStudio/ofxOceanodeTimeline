//
//  ofxOceanodeTimelineTempoWander.h
//  ofxOceanodeTimeline
//
//  Wander: a tempo lane's points drawn at random (the lane's "Wander..."
//  popup). What a Random Oscillator into BPM Control does in the canvas, as
//  points of the BPM lane: a new tempo every N beats, anywhere between Low
//  and High, and, with the Dip chance, a period that ends down toward the Dip
//  floor instead (the music slows right down, and comes back over the next
//  period). The lane's own interpolation eases from point to point (Sigmoid
//  or Linear; Step jumps).
//
//  The points are ordinary ones, written once: a tempo map is one for every
//  pass. Seconds, the ruler, the clips' widths and the scheduler's look ahead
//  are all read from it from beat 0, so a map drawn anew while it plays would
//  move everything after the playhead. "Another" draws the next seed. (A tempo
//  drawn anew while it plays: ofxOceanodeTimelineTempoLfo.h.)
//
//  Pure (the model only). Header only.
//

#pragma once

#include "ofxOceanodeTimelineModel.h"
#include "ofJson.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace ofxOceanodeTimelineTempoWanderTools {

using Settings = ofxOceanodeTimelineTempoWander;

inline void clamp(Settings& w) {
    auto finite = [](double v, double fallback) { return std::isfinite(v) ? v : fallback; };
    w.every = std::clamp(finite(w.every, 16.0), 0.25, 1024.0);
    w.length = std::clamp(finite(w.length, 0.0), 0.0, 100000.0);
    w.low = std::clamp(static_cast<float>(finite(w.low, 100.0)), 1.0f, 999.0f);
    w.high = std::clamp(static_cast<float>(finite(w.high, 120.0)), w.low, 999.0f);
    w.dipChance = std::clamp(static_cast<float>(finite(w.dipChance, 0.0)), 0.0f, 1.0f);
    w.dipFloor = std::clamp(static_cast<float>(finite(w.dipFloor, 40.0)), 1.0f, w.high);
    w.seed = std::clamp(w.seed, 1, 99999);
}

// A number in 0..1 from the seed, the point and which draw of it.
inline double unit(int seed, uint64_t point, uint64_t stream) {
    uint64_t x = static_cast<uint64_t>(seed) * 0x9e3779b97f4a7c15ULL + point * 0xbf58476d1ce4e5b9ULL + stream * 0x94d049bb133111ebULL + 0x7E3A0ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return static_cast<double>(x >> 11) * (1.0 / 9007199254740992.0);
}

// The beats it draws over: its own length, else the loop, else 64 periods.
inline double span(const Settings& w, bool loopEnabled, double loopEndBeat) {
    if(w.length > 0.0) return w.length;
    if(loopEnabled && loopEndBeat > 0.0) return loopEndBeat;
    return w.every * 64.0;
}

// The points: one at 0 and one at the end of each period, up to `beats`.
// Point k (the end of period k - 1) is drawn between Low and High, or, when
// that period dips, between the Dip floor and Low. With `closed` the last
// point takes the first's tempo, so a loop of that length wraps without a
// jump. All within minimum..maximum (the lane's range).
inline std::vector<ofxOceanodeTimelineCurvePoint> points(Settings w, double beats, bool closed, float minimum, float maximum) {
    clamp(w);
    std::vector<ofxOceanodeTimelineCurvePoint> out;
    if(beats <= 0.0) return out;
    const int periods = std::max(1, std::min(4096, static_cast<int>(std::ceil(beats / w.every - 1e-9))));
    auto tempo = [&](int k) {
        const bool dips = k > 0 && w.dipChance > 0.0f && unit(w.seed, static_cast<uint64_t>(k), 1) < w.dipChance;
        const double u = unit(w.seed, static_cast<uint64_t>(k), 0);
        const double value = dips ? w.dipFloor + (std::max(w.dipFloor, w.low) - w.dipFloor) * u : w.low + (w.high - w.low) * u;
        return std::clamp(static_cast<float>(value), minimum, maximum);
    };
    for(int k = 0; k <= periods; ++k) {
        const double beat = std::min(beats, k * w.every);
        if(!out.empty() && beat <= out.back().beat + 1e-9) break;
        out.push_back({beat, tempo(closed && k == periods ? 0 : k)});
    }
    return out;
}

// Saved under "tempo" as "wander", only once points were drawn from it.
inline ofJson toJson(const Settings& w) {
    return {{"every", w.every}, {"length", w.length}, {"low", w.low}, {"high", w.high}, {"dipChance", w.dipChance},
            {"dipFloor", w.dipFloor}, {"seed", w.seed}};
}
inline Settings fromJson(const ofJson& tempo) {
    Settings w;
    if(!tempo.is_object() || !tempo.contains("wander") || !tempo["wander"].is_object()) return w;
    const auto& j = tempo["wander"];
    w.every = j.value("every", w.every);
    w.length = j.value("length", w.length);
    w.low = j.value("low", w.low);
    w.high = j.value("high", w.high);
    w.dipChance = j.value("dipChance", w.dipChance);
    w.dipFloor = j.value("dipFloor", w.dipFloor);
    w.seed = j.value("seed", w.seed);
    clamp(w);
    w.drawn = true;
    return w;
}

}  // namespace ofxOceanodeTimelineTempoWanderTools
