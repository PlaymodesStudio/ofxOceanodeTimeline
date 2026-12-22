//
//  ofxOceanodeTimelinePianoToolSupport.h
//  ofxOceanodeTimeline
//
//  What the piano roll's note generators (ofxOceanodeTimelinePianoTool: the
//  Walk tab here, the Euclid tab in ofxOceanodeSuperCollider) share: telling
//  whether the lane's notes are still the ones a tool wrote, whether the
//  harmony under the clip changed, whether another tool has the lane, and a
//  record of the harmony under the clip for the hooks that see the lane
//  alone. Pure (model and harmony). Header only.
//

#pragma once

#include "ofxOceanodeTimelineModel.h"
#include "ofxOceanodeTimelineHarmony.h"
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace ofxOceanodeTimelinePianoToolSupport {

inline uint64_t mix(uint64_t h, uint64_t v) {
    h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    h *= 0xbf58476d1ce4e5b9ULL;
    return h ^ (h >> 29);
}
// The notes as a tool wrote them: start, length, pitch, velocity and chance.
inline uint64_t hashNotes(const std::vector<ofxOceanodeTimelinePianoNote>& notes) {
    uint64_t h = 1469598103934665603ULL;
    auto add = [&h](uint64_t v) { h ^= v; h *= 1099511628211ULL; };
    for(const auto& n : notes) {
        add(static_cast<uint64_t>(std::llround(n.startBeat * 96000.0)));
        add(static_cast<uint64_t>(std::llround(n.durationBeats * 96000.0)));
        add(static_cast<uint64_t>(n.pitch));
        add(static_cast<uint64_t>(std::llround(n.velocity * 10000.0f)));
        add(static_cast<uint64_t>(std::llround(n.probability * 10000.0f)));
    }
    return h;
}
inline bool hasHarmony(const ofxOceanodeTimelineHarmony* harmony) {
    return harmony != nullptr && (!harmony->chords.empty() || !harmony->keys.empty());
}
// The harmony a tool reads through `context`, and where the clip sits on it.
inline uint64_t hashHarmony(const ofxOceanodeTimelinePianoToolContext& context) {
    if(context.harmony == nullptr) return 0;
    uint64_t h = 0x5ca1eULL;
    for(const auto& chord : context.harmony->chords) {
        h = mix(h, static_cast<uint64_t>(std::llround(chord.beat * 96000.0)));
        h = mix(h, static_cast<uint64_t>(std::llround(chord.length * 96000.0)));
        h = mix(h, static_cast<uint64_t>(chord.root * 31 + chord.bass + 7));
        for(int v : chord.intervals) h = mix(h, static_cast<uint64_t>(v + 101));
        if(chord.scale) h = mix(h, 0x5ca1e5ULL);
    }
    for(const auto& key : context.harmony->keys) {
        h = mix(h, static_cast<uint64_t>(std::llround(key.beat * 96000.0)));
        h = mix(h, static_cast<uint64_t>(key.tonic * 13 + key.mode + 3));
    }
    if(context.toTimeline) {   // (where the clip sits, and its stretch)
        h = mix(h, static_cast<uint64_t>(std::llround(context.toTimeline(0.0) * 96000.0)));
        h = mix(h, static_cast<uint64_t>(std::llround(context.toTimeline(1.0) * 96000.0)));
    }
    return h;
}
// Another tool (by its key in the lane's tool state) writes this lane's notes: two would undo each other.
inline std::string otherToolOn(const ofxOceanodeTimelineLane& lane, const std::string& key) {
    if(!lane.pianoToolState.is_object()) return {};
    for(const auto& [name, state] : lane.pianoToolState.items())
        if(name != key && state.is_object() && state.value("on", false)) return name;
    return {};
}

// What sounds on the Harmony track under each stretch of a clip's content,
// read every `stepBeats`: [[beat, root, scale steps..., -1, chord steps...], ...].
// (For the hooks that roll a repeat with the lane alone.)
inline ofJson harmonySnapshot(double contentBeats, double stepBeats, const ofxOceanodeTimelineHarmony* harmony,
                              const std::function<double(double)>& toTimeline) {
    namespace theory = ofxOceanodeTimelineHarmonyTheory;
    ofJson out = ofJson::array();
    if(!hasHarmony(harmony)) return out;
    ofJson last;
    for(double beat = 0.0; beat < contentBeats - 1e-9 && out.size() < 4096; beat += std::max(1.0 / 32.0, stepBeats)) {
        int root = 0, chordRoot = 0;
        const double at = toTimeline ? toTimeline(beat) : beat;
        const auto scale = theory::followSteps(*harmony, at, 1, root);
        const auto chord = theory::followSteps(*harmony, at, 0, chordRoot);
        ofJson body = ofJson::array({root});
        for(int s : scale) body.push_back(s);
        body.push_back(-1);
        for(int s : chord) body.push_back(s + chordRoot - root);
        if(body == last) continue;
        ofJson region = ofJson::array({beat});
        for(const auto& v : body) region.push_back(v);
        out.push_back(std::move(region));
        last = std::move(body);
    }
    return out;
}
struct HarmonyAt { bool found = false; int root = 0; std::vector<int> scale, chord; };   // steps above root (chord's may pass 11)
inline HarmonyAt snapshotAt(const ofJson& snapshot, double beat) {
    HarmonyAt out;
    const ofJson* region = nullptr;
    if(snapshot.is_array())
        for(const auto& r : snapshot) {
            if(!r.is_array() || r.size() < 3) continue;
            if(region != nullptr && r[0].get<double>() > beat + 1e-9) break;
            region = &r;
        }
    if(region == nullptr) return out;
    out.found = true;
    out.root = (*region)[1].get<int>();
    bool chord = false;
    for(size_t i = 2; i < region->size(); ++i) {
        const int v = (*region)[i].get<int>();
        if(v == -1 && !chord) { chord = true; continue; }
        (chord ? out.chord : out.scale).push_back(v);
    }
    return out;
}
// The same, from the harmony itself.
inline HarmonyAt harmonyAt(const ofxOceanodeTimelineHarmony& harmony, double timelineBeat) {
    namespace theory = ofxOceanodeTimelineHarmonyTheory;
    HarmonyAt out;
    out.found = true;
    int chordRoot = 0;
    out.scale = theory::followSteps(harmony, timelineBeat, 1, out.root);
    for(int s : theory::followSteps(harmony, timelineBeat, 0, chordRoot)) out.chord.push_back(s + chordRoot - out.root);
    return out;
}

}  // namespace ofxOceanodeTimelinePianoToolSupport
