//
//  ofxOceanodeTimelineWalk.h
//  ofxOceanodeTimeline
//
//  The piano roll's Walk generator, without its tab
//  (Controls/ofxOceanodeTimelineWalkTab.h draws that): while it is on, the
//  lane's notes are a Jazz Walk, on the Jazz Walk's own engine
//  (ofxOceanodeJazzWalk.h, core, shared with the Jazz Walk node). What the
//  node does on a clock of its own, as notes of a clip.
//
//  - The walk starts with the clip's content and runs to its end. Its scale
//    and chord are the Harmony track's where each note falls (the chord's
//    scale and its tones), or a named scale and its 1-3-5 from Root.
//  - What the node writes to its Pitch and VelGate outputs becomes notes: a
//    level above 0 starts a note, 0 ends it; a trill is its alternating
//    notes. A tremolo (the node's gate level wobbling under one note) is not
//    written: its note plays plain.
//  - Seed above 0: every repeat and render play the same walk. Seed 0: each
//    repeat walks again (the roll shows one take), with as many notes as it
//    happens to play.
//
//  The lane keeps it (ofxOceanodeTimelineLane::pianoToolState["Walk"]).
//  Something that only sets values (the composition assistant) writes
//  {"on": true, "pending": true, "settings": {...}}: the next refresh writes
//  the notes. Pure (model, harmony, the engine). Header only.
//

#pragma once

#include "ofxOceanodeTimelinePianoToolSupport.h"
#include "ofxOceanodeJazzWalk.h"
#include <cctype>
#include <cstdlib>
#include <sstream>

namespace ofxOceanodeTimelineWalk {

namespace support = ofxOceanodeTimelinePianoToolSupport;
constexpr const char* kKey = "Walk";

enum ScaleMode : int { ScaleHarmony = 0, ScaleNamed };

struct Roll {
    ofxOceanodeJazzWalk::Settings walk;   // (its scale and chord are set per note, from the harmony or the named scale)
    int scaleMode = ScaleHarmony;
    std::string scaleName = "major";
    int root = 0;                         // the named scale's root, a pitch class
    bool trills = true;
    int seed = 1;
};
struct State {
    Roll roll;
    bool on = false, pending = false;
    uint64_t rendered = 0, inputs = 0, take = 1;
    double content = 0.0;
    ofJson harmony;   // what sounded under the clip when the notes were written (for a repeat's own walk)
};

inline void clampRoll(Roll& roll) {
    auto& w = roll.walk;
    w.chordStrength = std::clamp(w.chordStrength, 0.0f, 1.0f);
    w.minPitch = std::clamp(w.minPitch, 0, 127);
    w.maxPitch = std::clamp(w.maxPitch, 0, 127);
    w.transpose = std::clamp(w.transpose, -48.0f, 48.0f);
    w.chance = std::clamp(w.chance, 0.0f, 1.0f);
    w.maxStep = std::clamp(w.maxStep, 1, 12);
    for(auto& d : w.durations) d = std::clamp(std::isfinite(d) ? d : 0.5f, 1.0f / 32.0f, 16.0f);
    if(w.durations.empty()) w.durations = {0.5f};
    if(w.durations.size() > 16) w.durations.resize(16);
    w.durBias = std::clamp(w.durBias, -1.0f, 1.0f);
    for(float* v : {&w.runProb, &w.activity, &w.silenceChance, &w.minVel, &w.maxVel, &w.expression, &w.repeatChance, &w.motifMutation,
                    &w.trillChance, &w.tremoloChance, &w.tremoloDepth}) *v = std::clamp(*v, 0.0f, 1.0f);
    w.trillInterval = std::clamp(w.trillInterval, 0, 4);
    w.trillSpeed = std::clamp(w.trillSpeed, 0, 2);
    w.tremoloSpeed = std::clamp(w.tremoloSpeed, 0, 3);
    roll.scaleMode = std::clamp(roll.scaleMode, 0, 1);
    roll.root = ((roll.root % 12) + 12) % 12;
    roll.seed = std::clamp(roll.seed, 0, 99999);
    if(ofxOceanodeTimelineHarmonyTheory::findScale(roll.scaleName) == nullptr) roll.scaleName = "major";
}

#define OFX_TIMELINE_WALK_FLOATS(X) X(chordStrength) X(transpose) X(chance) X(durBias) X(runProb) X(activity) X(silenceChance) X(minVel) X(maxVel) \
    X(expression) X(repeatChance) X(motifMutation) X(trillChance) X(tremoloChance) X(tremoloDepth)
#define OFX_TIMELINE_WALK_INTS(X) X(minPitch) X(maxPitch) X(maxStep) X(trillInterval) X(trillSpeed) X(tremoloSpeed)

inline ofJson settingsToJson(const Roll& roll) {
    ofJson json = ofJson::object();
    const auto& w = roll.walk;
#define OFX_TIMELINE_WALK_WRITE(f) json[#f] = w.f;
    OFX_TIMELINE_WALK_FLOATS(OFX_TIMELINE_WALK_WRITE) OFX_TIMELINE_WALK_INTS(OFX_TIMELINE_WALK_WRITE)
#undef OFX_TIMELINE_WALK_WRITE
    json["durations"] = w.durations;
    json["scaleMode"] = roll.scaleMode;
    json["scaleName"] = roll.scaleName;
    json["root"] = roll.root;
    json["trills"] = roll.trills;
    json["seed"] = roll.seed;
    return json;
}
inline bool readNumber(const ofJson& v, double& out) {
    if(v.is_boolean()) { out = v.get<bool>() ? 1.0 : 0.0; return true; }
    if(v.is_number()) { out = v.get<double>(); return true; }
    if(!v.is_string()) return false;
    const auto text = v.get<std::string>();
    if(text == "on" || text == "true" || text == "yes") { out = 1.0; return true; }
    if(text == "off" || text == "false" || text == "no") { out = 0.0; return true; }
    char* end = nullptr;
    out = std::strtod(text.c_str(), &end);
    return !text.empty() && end != nullptr && *end == '\0';
}
// The settings from JSON over `roll` (what is missing or unreadable keeps
// its value). `unknown`: the names that are not settings.
inline void settingsFromJson(const ofJson& json, Roll& roll, std::vector<std::string>* unknown = nullptr) {
    if(!json.is_object()) return;
    auto& w = roll.walk;
    for(auto it = json.begin(); it != json.end(); ++it) {
        const auto& name = it.key();
        double v = 0.0;
        bool taken = false;
#define OFX_TIMELINE_WALK_READ_FLOAT(f) if(!taken && name == #f) { taken = true; if(readNumber(it.value(), v)) w.f = static_cast<float>(v); }
#define OFX_TIMELINE_WALK_READ_INT(f) if(!taken && name == #f) { taken = true; if(readNumber(it.value(), v)) w.f = static_cast<int>(std::lround(v)); }
        OFX_TIMELINE_WALK_FLOATS(OFX_TIMELINE_WALK_READ_FLOAT) OFX_TIMELINE_WALK_INTS(OFX_TIMELINE_WALK_READ_INT)
#undef OFX_TIMELINE_WALK_READ_FLOAT
#undef OFX_TIMELINE_WALK_READ_INT
        if(taken) continue;
        if(name == "durations") {
            // A list, or "0.25, 0.5, 1" as text.
            std::vector<float> durations;
            if(it.value().is_array()) { for(const auto& d : it.value()) if(readNumber(d, v)) durations.push_back(static_cast<float>(v)); }
            else if(it.value().is_string()) {
                std::string text = it.value().get<std::string>();
                for(auto& c : text) if(c == ',' || c == '[' || c == ']') c = ' ';
                std::istringstream in(text);
                for(float d; in >> d;) durations.push_back(d);
            } else if(readNumber(it.value(), v)) durations.push_back(static_cast<float>(v));
            if(!durations.empty()) w.durations = durations;
        }
        else if(name == "seed") { if(readNumber(it.value(), v)) roll.seed = static_cast<int>(std::lround(v)); }
        else if(name == "root") { if(readNumber(it.value(), v)) roll.root = static_cast<int>(std::lround(v)); }
        else if(name == "trills") { if(readNumber(it.value(), v)) roll.trills = v != 0.0; }
        else if(name == "scaleMode") { if(readNumber(it.value(), v)) roll.scaleMode = static_cast<int>(std::lround(v)); }
        else if(name == "scaleName") { if(it.value().is_string()) roll.scaleName = it.value().get<std::string>(); }
        else if(name == "scale") {}   // (below: it wins over scaleMode / scaleName)
        else if(unknown != nullptr) unknown->push_back(name);
    }
    if(const auto it = json.find("scale"); it != json.end() && it->is_string()) {
        // "harmony", or a scale's name ("minor pentatonic")
        const std::string text = it->get<std::string>();
        std::string key;
        for(char c : text) if(std::isalpha(static_cast<unsigned char>(c))) key += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if(key == "harmony" || key == "harmonytrack") roll.scaleMode = ScaleHarmony;
        else if(ofxOceanodeTimelineHarmonyTheory::findScale(text) != nullptr) { roll.scaleMode = ScaleNamed; roll.scaleName = text; }
        else if(unknown != nullptr) unknown->push_back("scale \"" + text + "\"");
    }
    clampRoll(roll);
}

inline bool present(const ofxOceanodeTimelineLane& lane) {
    return lane.pianoToolState.is_object() && lane.pianoToolState.contains(kKey) && lane.pianoToolState[kKey].is_object();
}
inline bool isOn(const ofxOceanodeTimelineLane& lane) { return present(lane) && lane.pianoToolState[kKey].value("on", false); }
inline State load(const ofxOceanodeTimelineLane& lane, std::vector<std::string>* unknown = nullptr) {
    State st;
    if(!present(lane)) return st;
    const auto& j = lane.pianoToolState[kKey];
    st.on = j.value("on", false);
    st.pending = j.value("pending", false);
    st.rendered = j.value("rendered", uint64_t(0));
    st.inputs = j.value("inputs", uint64_t(0));
    st.take = j.value("take", uint64_t(1));
    st.content = j.value("content", 0.0);
    if(j.contains("harmony")) st.harmony = j["harmony"];
    if(j.contains("settings")) settingsFromJson(j["settings"], st.roll, unknown);
    return st;
}
inline void store(ofxOceanodeTimelineLane& lane, const State& st, const std::vector<std::string>& unknown = {}) {
    if(!lane.pianoToolState.is_object()) lane.pianoToolState = ofJson::object();
    lane.pianoToolState[kKey] = {{"on", st.on}, {"rendered", st.rendered}, {"inputs", st.inputs}, {"take", st.take}, {"content", st.content},
                                 {"settings", settingsToJson(st.roll)}};
    if(st.harmony.is_array() && !st.harmony.empty()) lane.pianoToolState[kKey]["harmony"] = st.harmony;
    if(!unknown.empty()) lane.pianoToolState[kKey]["unknown"] = unknown;
}
inline void forget(ofxOceanodeTimelineLane& lane) {
    if(lane.pianoToolState.is_object()) lane.pianoToolState.erase(kKey);
    if(lane.pianoToolState.is_object() && lane.pianoToolState.empty()) lane.pianoToolState = ofJson();
}

// ---- The walk as notes ----

// `harmonyAt`: the scale and chord at a beat of the content (unset, or not
// found there: the named scale). salt: what the walk's random numbers come
// from besides the seed (the take, a repeat).
inline std::vector<ofxOceanodeTimelinePianoNote> generate(const Roll& rollIn, double contentBeats,
                                                           const std::function<support::HarmonyAt(double)>& harmonyAt, uint64_t salt) {
    namespace theory = ofxOceanodeTimelineHarmonyTheory;
    std::vector<ofxOceanodeTimelinePianoNote> notes;
    Roll roll = rollIn;
    clampRoll(roll);
    if(contentBeats <= 0.0) return notes;
    ofxOceanodeJazzWalk::Walker walker;
    walker.s = roll.walk;
    if(!roll.trills) walker.s.trillChance = 0.0f;
    // One stream of numbers for the walk, another for its velocity contour.
    uint64_t stream = support::mix(roll.seed != 0 ? static_cast<uint64_t>(roll.seed) : salt, 0x3A1CULL) | 1ULL;
    const uint64_t contour = support::mix(stream, 0xC0470ULL);
    walker.random = [&stream](float lo, float hi) {
        stream ^= stream << 13; stream ^= stream >> 7; stream ^= stream << 17;
        return lo + (hi - lo) * (static_cast<float>((stream >> 11) & 0xFFFFFFULL) / 16777216.0f);
    };
    walker.noise = [contour](float x) {
        // Smooth value noise in 0..1 along x.
        const float cell = std::floor(x);
        auto corner = [contour](float c) { return static_cast<float>(support::mix(contour, static_cast<uint64_t>(static_cast<int64_t>(c) + 1000000)) >> 40) / 16777216.0f; };
        const float t = x - cell, smooth = t * t * (3.0f - 2.0f * t);
        return corner(cell) + (corner(cell + 1.0f) - corner(cell)) * smooth;
    };
    // The scale and chord under a beat, as the walk takes them (pitch classes).
    std::vector<int> scaleNow, chordNow;
    auto tune = [&](double beat) {
        std::vector<int> scale, chord;
        support::HarmonyAt at;
        if(roll.scaleMode == ScaleHarmony && harmonyAt) at = harmonyAt(beat);
        if(at.found && !at.scale.empty()) {
            for(int s : at.scale) scale.push_back(((at.root + s) % 12 + 12) % 12);
            for(int s : at.chord) chord.push_back(((at.root + s) % 12 + 12) % 12);
        } else {
            static const std::vector<int> major = {0, 2, 4, 5, 7, 9, 11};
            const auto* named = theory::findScale(roll.scaleName);
            const auto& steps = named != nullptr && !named->steps.empty() ? named->steps : major;
            for(int s : steps) scale.push_back((roll.root + s) % 12);
            for(size_t i = 0; i < steps.size() && chord.size() < 3; i += 2) chord.push_back((roll.root + steps[i]) % 12);
        }
        if(scale == scaleNow && chord == chordNow) return false;
        scaleNow = scale; chordNow = chord;
        walker.s.scale = scale;
        walker.s.chord = chord;
        return true;
    };
    // What the walk writes during one fire: the last pitch and level stand.
    int pitch = 60, firedPitch = 60;
    float level = 0.0f;
    bool wrote = false;
    walker.onPitch = [&](int p) { firedPitch = p; };
    walker.onVelGate = [&](float l) { level = l; wrote = true; };
    long long open = -1;   // the note sounding
    auto close = [&](double at) {
        if(open < 0) return;
        notes[static_cast<size_t>(open)].durationBeats = std::max(1.0 / 96.0, at - notes[static_cast<size_t>(open)].startBeat);
        open = -1;
    };
    tune(0.0);
    walker.start(0.0);
    if(walker.empty()) return notes;
    double now = 0.0;
    for(int guard = 0; guard < 20000 && now < contentBeats - 1e-9 && static_cast<int>(notes.size()) < 4096; ++guard) {
        if(tune(now)) walker.expandScales();
        if(walker.empty()) break;
        wrote = false;
        firedPitch = pitch;
        walker.fire(now);
        // A tremolo's steps wobble the level of the note sounding: not notes.
        if(wrote && !walker.inTremolo()) {
            if(level > 0.0f) {
                close(now);
                pitch = firedPitch;
                ofxOceanodeTimelinePianoNote note;
                note.startBeat = now;
                note.pitch = std::clamp(pitch, 0, 127);
                note.velocity = std::clamp(level, 0.0f, 1.0f);
                notes.push_back(note);
                open = static_cast<long long>(notes.size()) - 1;
            } else close(now);
        }
        const double next = walker.nextTime();
        now = next > now + 1e-6 ? next : now + 1.0 / 96.0;
    }
    close(std::min(now, contentBeats));
    for(auto& note : notes) note.durationBeats = std::max(1.0 / 96.0, std::min(note.durationBeats, contentBeats - note.startBeat));
    // No note shorter than a saved note can be (1/24 beat: a shorter one
    // would load longer, and the lane would read as edited by hand). The
    // stub the content's end cuts off a trill goes; any other is that long.
    const double shortest = 1.0 / 24.0;
    while(!notes.empty() && notes.back().durationBeats < shortest - 1e-9) {
        const double end = notes.back().startBeat + notes.back().durationBeats;
        notes.pop_back();
        if(!notes.empty() && notes.back().startBeat + notes.back().durationBeats >= end - shortest)
            notes.back().durationBeats = end - notes.back().startBeat;
    }
    for(auto& note : notes) note.durationBeats = std::max(shortest, note.durationBeats);
    return notes;
}

// ---- The tool's hooks ----

inline uint64_t hashInputs(const State& st, const ofxOceanodeTimelinePianoToolContext& context) {
    uint64_t h = support::mix(std::hash<std::string>{}(settingsToJson(st.roll).dump()), st.take);
    h = support::mix(h, static_cast<uint64_t>(std::llround(context.contentBeats * 96000.0)));
    if(st.roll.scaleMode == ScaleHarmony && support::hasHarmony(context.harmony)) h = support::mix(h, support::hashHarmony(context));
    return h;
}
// With seed 0 every lane walks on its own: clips side by side with the same
// settings do not play the same phrase.
inline uint64_t laneSalt(const ofxOceanodeTimelineLane& lane, uint64_t salt) {
    return support::mix(salt, std::hash<std::string>{}(lane.id));
}
// The lane's notes become the walk.
inline void render(State& st, ofxOceanodeTimelinePianoToolContext& context) {
    auto& lane = context.lane;
    clampRoll(st.roll);
    const bool follow = st.roll.scaleMode == ScaleHarmony && support::hasHarmony(context.harmony);
    lane.pianoNotes = generate(st.roll, context.contentBeats, !follow ? std::function<support::HarmonyAt(double)>() : [&](double beat) {
        return support::harmonyAt(*context.harmony, context.toTimeline ? context.toTimeline(beat) : beat);
    }, laneSalt(lane, st.take));
    for(const auto& note : lane.pianoNotes) {
        lane.pianoLowPitch = std::min(lane.pianoLowPitch, note.pitch);
        lane.pianoHighPitch = std::max(lane.pianoHighPitch, note.pitch);
    }
    context.selection.clear();
    st.pending = false;
    st.content = context.contentBeats;
    st.harmony = follow ? support::harmonySnapshot(context.contentBeats, 0.25, context.harmony, context.toTimeline) : ofJson();
    st.rendered = support::hashNotes(lane.pianoNotes);
    st.inputs = hashInputs(st, context);
}
// Whether refresh would write now: settings written from outside, or its
// notes untouched by hand and what they come from changed.
inline bool stale(ofxOceanodeTimelinePianoToolContext& context) {
    const auto& lane = context.lane;
    if(!isOn(lane)) return false;
    const auto& j = lane.pianoToolState[kKey];
    if(j.value("pending", false)) return true;
    if(support::hashNotes(lane.pianoNotes) != j.value("rendered", uint64_t(0))) return false;
    return hashInputs(load(lane), context) != j.value("inputs", uint64_t(0));
}
inline void refresh(ofxOceanodeTimelinePianoToolContext& context) {
    if(!stale(context)) return;
    std::vector<std::string> unknown;
    State st = load(context.lane, &unknown);
    if(!st.pending) unknown.clear();
    st.on = true;
    render(st, context);
    store(context.lane, st, unknown);
}
// With seed 0 every repeat walks again.
inline bool rerolls(const ofxOceanodeTimelineLane& lane) {
    if(!isOn(lane)) return false;
    const auto& j = lane.pianoToolState[kKey];
    const auto settings = j.find("settings");
    return settings != j.end() && settings->is_object() && settings->value("seed", 1) == 0;
}
inline bool repeatNotes(const ofxOceanodeTimelineLane& lane, uint64_t salt, std::vector<ofxOceanodeTimelinePianoNote>& out) {
    if(!rerolls(lane)) return false;
    const State st = load(lane);
    if(support::hashNotes(lane.pianoNotes) != st.rendered || st.content <= 0.0) return false;   // edited by hand: as written
    const bool follow = st.roll.scaleMode == ScaleHarmony && st.harmony.is_array() && !st.harmony.empty();
    out = generate(st.roll, st.content, !follow ? std::function<support::HarmonyAt(double)>() : [&](double beat) {
        return support::snapshotAt(st.harmony, beat);
    }, laneSalt(lane, salt));
    return true;
}
// The hooks without the tab.
inline ofxOceanodeTimelinePianoTool hooks() {
    ofxOceanodeTimelinePianoTool tool;
    tool.name = kKey;
    tool.tab = "Walk";
    tool.inRandomTab = true;
    tool.description = "The roll's notes as a Jazz Walk: a melodic random walk over the scale, pulled to chord tones, with phrases, motifs and trills.";
    tool.refresh = [](ofxOceanodeTimelinePianoToolContext& context) { refresh(context); };
    tool.stale = [](ofxOceanodeTimelinePianoToolContext& context) { return stale(context); };
    tool.rerolls = [](const ofxOceanodeTimelineLane& lane) { return rerolls(lane); };
    tool.repeatNotes = [](const ofxOceanodeTimelineLane& lane, uint64_t salt, std::vector<ofxOceanodeTimelinePianoNote>& out) {
        return repeatNotes(lane, salt, out);
    };
    return tool;
}

}  // namespace ofxOceanodeTimelineWalk
