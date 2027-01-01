//
//  ofxOceanodeTimelineTempoLfo.h
//  ofxOceanodeTimeline
//
//  Tempo LFOs: a live layer over a BPM lane, as a conductor would: the tempo
//  in effect is the written one moved by the lane's LFOs, and held between a
//  minimum and a maximum. With seed 0 it is another tempo in every pass of
//  the loop and every play; with a seed above 0 always the same one.
//
//  The value at a beat is a pure function of the beat, the pass and the play
//  (the transport's generation), so the transport moving, the scheduler
//  looking ahead (past a loop wrap too), the clips and an offline render all
//  read and integrate the same one: TempoLfoCurve is what the transport
//  follows (ofxOceanodeTransport::setTempoCurve). The written points stay as
//  they are, and the editor draws its beats on them alone.
//
//  A cycle lasts `every` beats, counted from beat 0. Over a loop a whole
//  number of cycles long, what is drawn for the loop's end is what the next
//  pass starts from: the tempo goes through the wrap without a step.
//
//  Header only.
//

#pragma once

#include "ofxOceanodeTimelineModel.h"
#include "ofxOceanodeDeterministicRandom.h"
#include "ofxOceanodeTempoCurve.h"
#include "ofJson.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace ofxOceanodeTimelineTempoLfoTools {

using Lfo = ofxOceanodeTimelineTempoLfo;
using Settings = ofxOceanodeTimelineTempoLive;
enum Shape : int { Sine = 0, Triangle, Ramp, SmoothRamp, RandomSmooth, RandomSteps, ShapeCount };
inline const char* const* shapeNames() {
    static const char* const names[] = {"Sine", "Triangle", "Ramp", "Smooth ramp", "Random smooth", "Random steps"};
    return names;
}
inline bool randomShape(int shape) { return shape == RandomSmooth || shape == RandomSteps; }

inline void clamp(Lfo& l) {
    auto finite = [](auto v, auto fallback) { return std::isfinite(v) ? v : fallback; };
    l.shape = std::clamp(l.shape, 0, static_cast<int>(ShapeCount) - 1);
    l.every = std::clamp(finite(l.every, 16.0), 0.25, 4096.0);
    l.phase = std::clamp(finite(l.phase, 0.0f), 0.0f, 1.0f);
    l.low = std::clamp(finite(l.low, -10.0f), -999.0f, 999.0f);
    l.high = std::clamp(finite(l.high, 10.0f), -999.0f, 999.0f);
    if(l.high < l.low) std::swap(l.low, l.high);
    l.wait = std::clamp(finite(l.wait, 0.0f), 0.0f, 0.99f);
    l.curve = std::clamp(finite(l.curve, 1.0f), 0.1f, 20.0f);
    l.chance = std::clamp(finite(l.chance, 1.0f), 0.0f, 1.0f);
    l.seed = std::clamp(l.seed, 0, 99999);
}
inline void clamp(Settings& s) {
    for(auto& l : s.lfos) clamp(l);
    s.minimum = std::clamp(std::isfinite(s.minimum) ? s.minimum : 20.0f, 1.0f, 998.0f);
    s.maximum = std::clamp(std::isfinite(s.maximum) ? s.maximum : 300.0f, s.minimum, 999.0f);
}
inline bool active(const Settings& s) {
    return std::any_of(s.lfos.begin(), s.lfos.end(), [](const auto& l) { return l.on && l.chance > 0.0f; });
}

// The loop the beats are in (off: length 0).
struct Loop {
    double start = 0.0, end = 0.0;
    double length() const { return end > start + 1e-9 ? end - start : 0.0; }
};

// What one LFO draws: cycle k of pass p, for one play.
class Draws {
public:
    Draws(const Lfo& l, size_t index, double beat, const Loop& loop, uint64_t pass, uint64_t generation, uint64_t salt)
        : lfo(l), loop(loop), pass(pass), inLoop(beat >= loop.start - 1e-9) {
        namespace dice = ofxOceanodeDeterministicRandom;
        fresh = l.seed == 0;
        base = fresh ? dice::mix(dice::mix(salt ^ 0x7E3B0ULL) ^ generation) : dice::seedKey(l.seed, 0);
        base = dice::mix(base ^ (static_cast<uint64_t>(index + 1) * 0x9e3779b97f4a7c15ULL));
        // Cycles one loop is long, when that is a whole number of them.
        const double cycles = loop.length() / l.every;
        if(cycles >= 1.0 - 1e-6 && std::abs(cycles - std::round(cycles)) < 1e-6) perLoop = static_cast<int64_t>(std::llround(cycles));
    }
    double uniform(int64_t cycle, uint64_t stream) const {
        int64_t p = static_cast<int64_t>(pass);
        if(perLoop > 0) {
            // A cycle starting past the loop's end is the next pass's from the
            // loop's start; one before its start, the pass before's last ones.
            const double at = (static_cast<double>(cycle) - lfo.phase) * lfo.every;
            if(at >= loop.end - 1e-6) { cycle -= perLoop; ++p; }
            else if(inLoop && at < loop.start - 1e-6) { cycle += perLoop; --p; }
        }
        uint64_t key = base;
        if(fresh) key ^= static_cast<uint64_t>(p) * 0xd6e8feb86659fd93ULL;
        return ofxOceanodeDeterministicRandom::uniform(key, cycle, stream);
    }
    bool acts(int64_t cycle) const { return lfo.chance >= 1.0f || uniform(cycle, 1) < lfo.chance; }
    double between(int64_t cycle, uint64_t stream) const { return lfo.low + (lfo.high - lfo.low) * uniform(cycle, stream); }

private:
    const Lfo& lfo;
    Loop loop;
    uint64_t pass;
    bool inLoop;   // (before the loop, on the way to it: nothing came before)
    bool fresh = true;
    uint64_t base = 0;
    int64_t perLoop = 0;
};

// The core's Random Oscillator between points: from b to c, x 0..1.
inline double smooth(double a, double b, double c, double d, double x) {
    const double l0 = (c - a) * 0.5;
    const double l1 = l0 + (b - c);
    const double l2 = l1 + (d - b) * 0.5 + (b - c);
    return b + x * (l0 + x * (x * l2 - (l1 + l2)));
}

// The tempo in effect at a beat of a pass: the written one through each LFO.
inline double apply(const Settings& s, double written, double beat, const Loop& loop, uint64_t pass, uint64_t generation, uint64_t salt) {
    double bpm = written;
    bool any = false;
    for(size_t i = 0; i < s.lfos.size(); ++i) {
        const Lfo& l = s.lfos[i];
        if(!l.on || l.chance <= 0.0f) continue;
        any = true;
        const Draws draws(l, i, beat, loop, pass, generation, salt);
        const double at = beat / l.every + l.phase;
        const int64_t cycle = static_cast<int64_t>(std::floor(at + 1e-9));
        const double x = std::clamp(at - static_cast<double>(cycle), 0.0, 1.0);
        // Toward: a tempo it is pulled to (one under the Minimum counts as it).
        const auto target = [&](int64_t c) { return std::clamp(draws.between(c, 2), static_cast<double>(s.minimum), static_cast<double>(s.maximum)); };
        if(randomShape(l.shape)) {
            // Each point its own value, or none (its chance): on the written tempo.
            const auto offset = [&](int64_t c) {
                if(!draws.acts(c)) return 0.0;
                return l.toward ? target(c) - bpm : draws.between(c, 2);
            };
            bpm += l.shape == RandomSteps ? offset(cycle) : smooth(offset(cycle - 1), offset(cycle), offset(cycle + 1), offset(cycle + 2), x);
            continue;
        }
        if(!draws.acts(cycle)) continue;
        const double w = std::max(0.0, (x - l.wait) / (1.0 - l.wait));
        double unit = l.shape == Triangle ? 1.0 - std::abs(2.0 * w - 1.0) : l.shape == Ramp ? w
            : l.shape == SmoothRamp ? w * w * (3.0 - 2.0 * w) : 0.5 - 0.5 * std::cos(w * 6.283185307179586);
        if(l.curve != 1.0f) unit = std::pow(unit, static_cast<double>(l.curve));
        bpm += l.toward ? (target(cycle) - bpm) * unit : l.low + (l.high - l.low) * unit;
    }
    return any ? std::clamp(bpm, static_cast<double>(s.minimum), static_cast<double>(s.maximum)) : written;
}

// What the transport follows: its running beats, folded into the timeline's
// loop, through the written lane and the LFOs.
class TempoLfoCurve : public ofxOceanodeTempoCurve {
public:
    std::vector<ofxOceanodeTimelineCurvePoint> points;
    std::vector<ofxOceanodeTimelineCurveTension> tensions;
    std::string interpolation = "Linear";
    float laneMinimum = 20.0f, laneMaximum = 300.0f;
    Settings settings;
    uint64_t salt = 0;
    // Where the timeline's beats are on the running ones: the same, or, once
    // moved (a loop edited while it played), from here on.
    bool loopEnabled = false;
    Loop loop;
    bool anchored = false;
    double runningAnchor = 0.0, beatAnchor = 0.0;
    uint64_t passAnchor = 0;

    struct Place { double beat = 0.0; uint64_t pass = 0; };
    Place place(double running) const {
        Place p;
        p.beat = anchored ? beatAnchor + running - runningAnchor : running;
        p.pass = anchored ? passAnchor : 0;
        const double length = loopEnabled ? loop.length() : 0.0;
        if(length <= 0.0 || p.beat < loop.start || (anchored && beatAnchor >= loop.end)) return p;
        const double passes = std::floor((p.beat - loop.start) / length);
        p.pass += static_cast<uint64_t>(std::max(0.0, passes));
        p.beat -= passes * length;
        return p;
    }
    double writtenAt(double beat) const {
        return std::clamp(ofxOceanodeTimelineCurve::valueAtBeat(points, tensions, interpolation, std::max(0.0, beat), 120.0f), laneMinimum, laneMaximum);
    }
    double inEffect(double beat, uint64_t pass, uint64_t generation) const {
        return apply(settings, writtenAt(beat), beat, loopEnabled ? loop : Loop{}, pass, generation, salt);
    }
    double bpmAt(double running, uint64_t generation) const override {
        const auto p = place(running);
        return inEffect(p.beat, p.pass, generation);
    }
    bool same(const TempoLfoCurve& o) const {
        auto samePoints = [&] {
            return points.size() == o.points.size() && std::equal(points.begin(), points.end(), o.points.begin(), [](const auto& a, const auto& b) {
                return a.beat == b.beat && a.value == b.value;
            });
        };
        auto sameTensions = [&] {
            return tensions.size() == o.tensions.size() && std::equal(tensions.begin(), tensions.end(), o.tensions.begin(), [](const auto& a, const auto& b) {
                return a.inflection == b.inflection && a.steepness == b.steepness;
            });
        };
        return interpolation == o.interpolation && laneMinimum == o.laneMinimum && laneMaximum == o.laneMaximum && settings == o.settings &&
               salt == o.salt && loopEnabled == o.loopEnabled && loop.start == o.loop.start && loop.end == o.loop.end && samePoints() && sameTensions();
    }
};

// Saved under "tempo" as "live", only while there is an LFO.
inline ofJson toJson(const Settings& s) {
    ofJson json = {{"minimum", s.minimum}, {"maximum", s.maximum}, {"lfos", ofJson::array()}};
    for(const auto& l : s.lfos)
        json["lfos"].push_back({{"on", l.on}, {"shape", shapeNames()[std::clamp(l.shape, 0, static_cast<int>(ShapeCount) - 1)]}, {"every", l.every},
                                {"phase", l.phase}, {"toward", l.toward}, {"low", l.low}, {"high", l.high}, {"wait", l.wait}, {"curve", l.curve},
                                {"chance", l.chance}, {"seed", l.seed}});
    return json;
}
inline Settings fromJson(const ofJson& tempo) {
    Settings s;
    if(!tempo.is_object() || !tempo.contains("live") || !tempo["live"].is_object()) return s;
    const auto& j = tempo["live"];
    s.minimum = j.value("minimum", s.minimum);
    s.maximum = j.value("maximum", s.maximum);
    if(j.contains("lfos") && j["lfos"].is_array())
        for(const auto& item : j["lfos"]) {
            if(!item.is_object() || s.lfos.size() >= 16) continue;
            Lfo l;
            l.on = item.value("on", true);
            const std::string shape = item.value("shape", std::string("Sine"));
            for(int i = 0; i < ShapeCount; ++i) if(shape == shapeNames()[i]) l.shape = i;
            l.every = item.value("every", l.every);
            l.phase = item.value("phase", l.phase);
            l.toward = item.value("toward", l.toward);
            l.low = item.value("low", l.low);
            l.high = item.value("high", l.high);
            l.wait = item.value("wait", l.wait);
            l.curve = item.value("curve", l.curve);
            l.chance = item.value("chance", l.chance);
            l.seed = item.value("seed", l.seed);
            s.lfos.push_back(l);
        }
    clamp(s);
    return s;
}

}  // namespace ofxOceanodeTimelineTempoLfoTools
