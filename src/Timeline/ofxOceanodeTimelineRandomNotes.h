//
//  ofxOceanodeTimelineRandomNotes.h
//  ofxOceanodeTimeline
//
//  The piano roll's Random generator, without its tab
//  (Controls/ofxOceanodeTimelineRandomTab.h draws that): while it is on, the
//  lane's notes are drawn at random, one event after another to the end of
//  the clip's content. What a Phasor, a Chance and a row of Random Generator
//  nodes do in the canvas (a clock that draws its own next length, a pitch
//  and a value per parameter each cycle), as notes of a clip.
//
//  - An event lasts Length / Divide beats, each drawn in its range (a fixed
//    Divide of 1: plain lengths; both ranges: the ratio of two draws, what a
//    Phasor whose Div and Mult are drawn each cycle gives). Grid snaps it.
//  - An event plays Voices notes at once, each on a key drawn in the range
//    (every key, the Harmony track's scale, or a named scale), or rests.
//  - Every note handle of the lane takes a value drawn in its own range,
//    one per event.
//  - Shape: the event's level rises from Low to its velocity over Attack
//    (a fraction of its length) and falls to End, written as slide notes;
//    with Shape chance below 1 some events stay at Low.
//  - Seed above 0: every repeat and render play the same draws. Seed 0:
//    each repeat draws again (the roll shows one take).
//
//  The numbers come from the core's ofxOceanodeDeterministicRandom (a pure
//  function of seed, event and stream), as the transport-locked random
//  nodes' do. The lane keeps it (pianoToolState["Random notes"]); something
//  that only sets values writes {"on": true, "pending": true, "settings":
//  {...}} and the next refresh writes the notes. Pure. Header only.
//

#pragma once

#include "ofxOceanodeTimelineWalk.h"   // (readNumber, the tools' shared support)
#include "ofxOceanodeDeterministicRandom.h"
#include <map>

namespace ofxOceanodeTimelineRandomNotes {

namespace support = ofxOceanodeTimelinePianoToolSupport;
constexpr const char* kKey = "Random notes";

enum ScaleMode : int { ScaleChromatic = 0, ScaleHarmony, ScaleNamed };

struct HandleRange { float lo = 0.0f, hi = 1.0f; };
struct Roll {
    int minPitch = 48, maxPitch = 72;
    int scaleMode = ScaleChromatic;
    std::string scaleName = "major";
    int root = 0;
    int voices = 1;
    float lengthMin = 0.25f, lengthMax = 2.0f;   // beats
    float divideMin = 1.0f, divideMax = 1.0f;
    float grid = 0.0f;                            // beats; 0: free
    float gate = 1.0f;                            // how much of the event its notes sound
    float restChance = 0.0f;
    float minVel = 0.8f, maxVel = 0.8f;
    bool shape = false;
    float shapeChance = 1.0f, low = 0.3f, end = 0.3f, attackMin = 0.3f, attackMax = 0.5f;
    std::map<std::string, HandleRange> handles;  // by binding id, normalized
    int seed = 1;
};
struct State {
    Roll roll;
    bool on = false, pending = false;
    uint64_t rendered = 0, inputs = 0, take = 1;
    double content = 0.0;
    ofJson harmony;   // what sounded under the clip when the notes were written (for a repeat's own draws)
};

inline void clampRoll(Roll& roll) {
    roll.minPitch = std::clamp(roll.minPitch, 0, 127);
    roll.maxPitch = std::clamp(roll.maxPitch, 0, 127);
    if(roll.maxPitch < roll.minPitch) std::swap(roll.minPitch, roll.maxPitch);
    roll.scaleMode = std::clamp(roll.scaleMode, 0, 2);
    roll.root = ((roll.root % 12) + 12) % 12;
    roll.voices = std::clamp(roll.voices, 1, 32);
    auto finite = [](float& v, float fallback) { if(!std::isfinite(v)) v = fallback; };
    finite(roll.lengthMin, 0.25f); finite(roll.lengthMax, 2.0f); finite(roll.divideMin, 1.0f); finite(roll.divideMax, 1.0f); finite(roll.grid, 0.0f);
    roll.lengthMin = std::clamp(roll.lengthMin, 1.0f / 32.0f, 64.0f);
    roll.lengthMax = std::clamp(roll.lengthMax, roll.lengthMin, 64.0f);
    roll.divideMin = std::clamp(roll.divideMin, 1.0f, 64.0f);
    roll.divideMax = std::clamp(roll.divideMax, roll.divideMin, 64.0f);
    roll.grid = std::clamp(roll.grid, 0.0f, 16.0f);
    roll.gate = std::clamp(roll.gate, 0.02f, 1.0f);
    for(float* v : {&roll.restChance, &roll.minVel, &roll.maxVel, &roll.shapeChance, &roll.low, &roll.end, &roll.attackMin, &roll.attackMax}) {
        finite(*v, 0.0f);
        *v = std::clamp(*v, 0.0f, 1.0f);
    }
    if(roll.maxVel < roll.minVel) std::swap(roll.minVel, roll.maxVel);
    if(roll.attackMax < roll.attackMin) std::swap(roll.attackMin, roll.attackMax);
    for(auto& [id, range] : roll.handles) {
        range.lo = std::clamp(std::isfinite(range.lo) ? range.lo : 0.0f, 0.0f, 1.0f);
        range.hi = std::clamp(std::isfinite(range.hi) ? range.hi : 1.0f, 0.0f, 1.0f);
        if(range.hi < range.lo) std::swap(range.lo, range.hi);
    }
    roll.seed = std::clamp(roll.seed, 0, 99999);
    if(ofxOceanodeTimelineHarmonyTheory::findScale(roll.scaleName) == nullptr) roll.scaleName = "major";
}

#define OFX_TIMELINE_RANDOM_FLOATS(X) X(lengthMin) X(lengthMax) X(divideMin) X(divideMax) X(grid) X(gate) X(restChance) X(minVel) X(maxVel) \
    X(shapeChance) X(low) X(end) X(attackMin) X(attackMax)
#define OFX_TIMELINE_RANDOM_INTS(X) X(minPitch) X(maxPitch) X(scaleMode) X(root) X(voices) X(seed)

inline ofJson settingsToJson(const Roll& roll) {
    ofJson json = ofJson::object();
#define OFX_TIMELINE_RANDOM_WRITE(f) json[#f] = roll.f;
    OFX_TIMELINE_RANDOM_FLOATS(OFX_TIMELINE_RANDOM_WRITE) OFX_TIMELINE_RANDOM_INTS(OFX_TIMELINE_RANDOM_WRITE)
#undef OFX_TIMELINE_RANDOM_WRITE
    json["scaleName"] = roll.scaleName;
    json["shape"] = roll.shape;
    ofJson handles = ofJson::object();
    for(const auto& [id, range] : roll.handles) handles[id] = {range.lo, range.hi};
    json["handles"] = handles;
    return json;
}
// The settings from JSON over `roll` (what is missing or unreadable keeps
// its value). `unknown`: the names that are not settings.
inline void settingsFromJson(const ofJson& json, Roll& roll, std::vector<std::string>* unknown = nullptr) {
    if(!json.is_object()) return;
    using ofxOceanodeTimelineWalk::readNumber;
    for(auto it = json.begin(); it != json.end(); ++it) {
        const auto& name = it.key();
        double v = 0.0;
        bool taken = false;
#define OFX_TIMELINE_RANDOM_READ_FLOAT(f) if(!taken && name == #f) { taken = true; if(readNumber(it.value(), v)) roll.f = static_cast<float>(v); }
#define OFX_TIMELINE_RANDOM_READ_INT(f) if(!taken && name == #f) { taken = true; if(readNumber(it.value(), v)) roll.f = static_cast<int>(std::lround(v)); }
        OFX_TIMELINE_RANDOM_FLOATS(OFX_TIMELINE_RANDOM_READ_FLOAT) OFX_TIMELINE_RANDOM_INTS(OFX_TIMELINE_RANDOM_READ_INT)
#undef OFX_TIMELINE_RANDOM_READ_FLOAT
#undef OFX_TIMELINE_RANDOM_READ_INT
        if(taken) continue;
        if(name == "shape") { if(readNumber(it.value(), v)) roll.shape = v != 0.0; }
        else if(name == "scaleName") { if(it.value().is_string()) roll.scaleName = it.value().get<std::string>(); }
        else if(name == "handles") {
            // {binding id: [low, high]} (a number alone: that value every time)
            if(it.value().is_object()) {
                roll.handles.clear();
                for(auto h = it.value().begin(); h != it.value().end(); ++h) {
                    HandleRange range;
                    double lo = 0.0, hi = 1.0;
                    if(h.value().is_array() && h.value().size() >= 2 && readNumber(h.value()[0], lo) && readNumber(h.value()[1], hi)) {
                        range.lo = static_cast<float>(lo); range.hi = static_cast<float>(hi);
                    } else if(readNumber(h.value(), lo)) range.lo = range.hi = static_cast<float>(lo);
                    else continue;
                    roll.handles[h.key()] = range;
                }
            }
        }
        else if(name == "scale") {}   // (below: it wins over scaleMode / scaleName)
        else if(unknown != nullptr) unknown->push_back(name);
    }
    if(const auto it = json.find("scale"); it != json.end() && it->is_string()) {
        // "chromatic", "harmony", or a scale's name ("minor pentatonic")
        const std::string text = it->get<std::string>();
        std::string key;
        for(char c : text) if(std::isalpha(static_cast<unsigned char>(c))) key += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if(key == "chromatic" || key == "all") roll.scaleMode = ScaleChromatic;
        else if(key == "harmony" || key == "harmonytrack") roll.scaleMode = ScaleHarmony;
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

// ---- The draws as notes ----

// Which number of an event a draw is (the stream of ofxOceanodeDeterministicRandom::uniform).
enum Stream : uint64_t { StreamLength = 0, StreamDivide, StreamRest, StreamVelocity, StreamAttack, StreamShape,
                         StreamPitch = 100 /* + voice */, StreamHandle = 1000 /* + handle, in id order */ };

// `harmonyAt`: the scale at a beat of the content (unset, or not found
// there: the named scale). salt: what the draws come from with seed 0 (the
// take, a repeat).
inline std::vector<ofxOceanodeTimelinePianoNote> generate(const Roll& rollIn, double contentBeats,
                                                           const std::function<support::HarmonyAt(double)>& harmonyAt, uint64_t salt) {
    namespace theory = ofxOceanodeTimelineHarmonyTheory;
    namespace dice = ofxOceanodeDeterministicRandom;
    std::vector<ofxOceanodeTimelinePianoNote> notes;
    Roll roll = rollIn;
    clampRoll(roll);
    if(contentBeats <= 0.0) return notes;
    const uint64_t key = roll.seed != 0 ? dice::seedKey(roll.seed, 0) : dice::mix(salt ^ 0x52A4D0ULL);
    const double smallest = 1.0 / 96.0;
    // The keys an event may land on.
    auto keysAt = [&](double beat) {
        std::vector<int> pcs;
        if(roll.scaleMode != ScaleChromatic) {
            support::HarmonyAt at;
            if(roll.scaleMode == ScaleHarmony && harmonyAt) at = harmonyAt(beat);
            if(at.found && !at.scale.empty()) { for(int s : at.scale) pcs.push_back(((at.root + s) % 12 + 12) % 12); }
            else if(const auto* named = theory::findScale(roll.scaleName); named != nullptr) for(int s : named->steps) pcs.push_back((roll.root + s) % 12);
        }
        std::vector<int> keys;
        for(int p = roll.minPitch; p <= roll.maxPitch; ++p)
            if(pcs.empty() || std::find(pcs.begin(), pcs.end(), p % 12) != pcs.end()) keys.push_back(p);
        if(keys.empty()) for(int p = roll.minPitch; p <= roll.maxPitch; ++p) keys.push_back(p);
        return keys;
    };
    double now = 0.0;
    for(int64_t event = 0; event < 20000 && now < contentBeats - 1e-9 && notes.size() < 4096; ++event) {
        auto draw = [&](uint64_t stream) { return static_cast<double>(dice::uniform(key, event, stream)); };
        auto between = [&](double lo, double hi, uint64_t stream) { return lo + (hi - lo) * draw(stream); };
        double length = between(roll.lengthMin, roll.lengthMax, StreamLength) / std::max(1.0, between(roll.divideMin, roll.divideMax, StreamDivide));
        if(roll.grid > 0.0f) length = std::max(1.0, std::round(length / roll.grid)) * roll.grid;
        length = std::max(length, smallest);
        const double until = std::min(now + length, contentBeats);
        const double sounding = std::max(smallest, (until - now) * roll.gate);
        if(draw(StreamRest) >= roll.restChance) {
            const auto keys = keysAt(now);
            const float velocity = static_cast<float>(between(roll.minVel, roll.maxVel, StreamVelocity));
            const bool swell = roll.shape && draw(StreamShape) < roll.shapeChance;
            const double attack = sounding * between(roll.attackMin, roll.attackMax, StreamAttack);
            const bool rises = swell && attack >= smallest;
            std::map<std::string, float> expression;
            uint64_t handle = 0;
            for(const auto& [id, range] : roll.handles) expression[id] = static_cast<float>(between(range.lo, range.hi, StreamHandle + handle++));
            ofxOceanodeTimelinePianoNote note;
            note.startBeat = now;
            note.durationBeats = sounding;
            note.velocity = !roll.shape ? velocity : (swell && !rises) ? velocity : roll.low;
            note.expression = expression;
            int first = 60;
            for(int voice = 0; voice < roll.voices && notes.size() < 4096; ++voice) {
                note.pitch = keys[std::min(keys.size() - 1, static_cast<size_t>(draw(StreamPitch + static_cast<uint64_t>(voice)) * static_cast<double>(keys.size())))];
                if(voice == 0) first = note.pitch;
                notes.push_back(note);
            }
            if(swell) {
                // Slides on one of the event's own keys: its notes keep their pitch.
                ofxOceanodeTimelinePianoNote slide = note;
                slide.pitch = first;
                slide.slide = true;
                if(rises) {
                    slide.startBeat = now; slide.durationBeats = attack; slide.velocity = velocity;
                    notes.push_back(slide);
                }
                if(sounding - (rises ? attack : 0.0) >= smallest) {
                    slide.startBeat = now + (rises ? attack : 0.0);
                    slide.durationBeats = sounding - (rises ? attack : 0.0);
                    slide.velocity = roll.end;
                    notes.push_back(slide);
                }
            }
        }
        now = until > now + 1e-9 ? until : now + smallest;
    }
    return notes;
}

// ---- The tool's hooks ----

inline uint64_t hashInputs(const State& st, const ofxOceanodeTimelinePianoToolContext& context) {
    uint64_t h = support::mix(std::hash<std::string>{}(settingsToJson(st.roll).dump()), st.take);
    h = support::mix(h, static_cast<uint64_t>(std::llround(context.contentBeats * 96000.0)));
    if(st.roll.scaleMode == ScaleHarmony && support::hasHarmony(context.harmony)) h = support::mix(h, support::hashHarmony(context));
    return h;
}
// The handles a lane has now: a new one starts over its whole range, a removed one goes.
inline void syncHandles(Roll& roll, const ofxOceanodeTimelineLane& lane) {
    for(auto it = roll.handles.begin(); it != roll.handles.end();)
        it = std::find(lane.expressionIds.begin(), lane.expressionIds.end(), it->first) == lane.expressionIds.end() ? roll.handles.erase(it) : std::next(it);
    for(const auto& id : lane.expressionIds) roll.handles.try_emplace(id);
}
// With seed 0 every lane draws on its own: clips side by side with the same
// settings do not play the same notes.
inline uint64_t laneSalt(const ofxOceanodeTimelineLane& lane, uint64_t salt) {
    return support::mix(salt, std::hash<std::string>{}(lane.id));
}
// The lane's notes become the draws.
inline void render(State& st, ofxOceanodeTimelinePianoToolContext& context) {
    auto& lane = context.lane;
    syncHandles(st.roll, lane);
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
    State st = load(lane);
    syncHandles(st.roll, lane);
    return hashInputs(st, context) != j.value("inputs", uint64_t(0));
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
// With seed 0 every repeat draws again.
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
    tool.tab = "Random";
    tool.description = "The roll's notes drawn at random: each event its own length, keys, velocity and note handle values, with rests and a level shape.";
    tool.repeatWhole = true;   // (its slides and handle values are part of each draw)
    tool.refresh = [](ofxOceanodeTimelinePianoToolContext& context) { refresh(context); };
    tool.stale = [](ofxOceanodeTimelinePianoToolContext& context) { return stale(context); };
    tool.rerolls = [](const ofxOceanodeTimelineLane& lane) { return rerolls(lane); };
    tool.repeatNotes = [](const ofxOceanodeTimelineLane& lane, uint64_t salt, std::vector<ofxOceanodeTimelinePianoNote>& out) {
        return repeatNotes(lane, salt, out);
    };
    return tool;
}

}  // namespace ofxOceanodeTimelineRandomNotes
