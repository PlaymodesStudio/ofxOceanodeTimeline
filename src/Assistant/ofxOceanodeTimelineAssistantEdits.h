//
//  ofxOceanodeTimelineAssistantEdits.h
//  ofxOceanodeTimeline
//
//  The composition assistant's edit tools (phase 2, docs/assistant.md): notes,
//  drum rows, swing, harmony and key, clips, loop, tempo, track mute. They
//  change the live timeline model, the same data the editors write, so a
//  change plays at once and needs no reload.
//
//  Rules every tool follows:
//  - Validated whole before anything changes: a call applies entirely or
//    not at all, and a refusal says why in words the model can act on.
//  - Musical units in and out: timeline beats (0 = the song's start), MIDI
//    note names, bars from 1. The result echoes what now plays there, in the
//    notation get_track uses.
//  - One undo step per request: the first change of a request records a step
//    in the timeline's history; later ones fold into it (EditSession). The
//    editor's Cmd+Z reaches it (recordedSteps).
//  - Your edits win: a part the user changed since the request began is
//    refused, and a user edit elsewhere ends the assistant's step so undo
//    never takes the user's work with it.
//  - Scope: a request's selection (tracks, bars) bounds what may change.
//  - Nothing changes while the timeline is edit-locked or edits are off.
//
//  Header only; used by the panel and the regression test.
//

#pragma once

#include "ofxOceanodeTimelineAssistantTools.h"
#include <functional>

namespace ofxOceanodeTimelineAssistant {

// ---- The request's scope and the session's bookkeeping ----

struct EditScope {
    std::set<std::string> trackIds;   // empty: every track
    bool hasRange = false;            // false: the whole song
    double from = 0.0, to = 0.0;      // timeline beats
    bool wholeSong() const { return trackIds.empty() && !hasRange; }
};

class EditSession {
public:
    bool enabled = true;      // the panel's switch
    EditScope scope;
    int changes = 0;          // successful edit calls this request

    // A request begins: what every part looks like now, so a part the user
    // edits while the assistant works is noticed.
    void beginRequest(ofxOceanodeTimelineManager* manager, const ofxOceanodeTimelineSequence* sequence, const EditScope& requestScope) {
        scope = requestScope;
        changes = 0;
        stepRecorded = false;
        steps = 0;
        stepSequence = sequence;
        settle = false;
        if(manager != nullptr && sequence != nullptr) baseline(*manager, *sequence);
    }
    // Whether the timeline is as the assistant's last write left it (its step is the latest).
    bool unchangedSinceLastWrite(ofxOceanodeTimelineManager& manager, const ofxOceanodeTimelineSequence& sequence) const {
        EditSession now;
        now.baseline(manager, sequence);
        return now.whole == whole || settle;
    }
    // Once per frame (the panel's update): lets what an edit implies settle
    // (followers re-voiced after a harmony change) before the next check.
    void tick() { ++frame; }

    // Bookkeeping (the tools' own).
    bool stepRecorded = false;   // the latest step is the assistant's and plain: later edits fold into it
    // The undo steps this request left on top of the timeline's history (its
    // own edits fold into one; a new track is the timeline's own step): what
    // "Undo request" steps back. Back to 0 when the user edits in between.
    int steps = 0;
    const ofxOceanodeTimelineSequence* stepSequence = nullptr;
    std::map<std::string, size_t> parts;   // track id / "harmony" / "play" -> hash
    size_t whole = 0;
    bool settle = false;
    uint64_t frame = 0, settleFrame = 0;

    // Hashes of the sequence's parts as saved, without the places notes keep
    // in the harmony (the engine rewrites those itself).
    static void strip(nlohmann::json& json) {
        if(json.is_object()) {
            // (What a user toggles to listen or look, not content: a solo or a
            // fold while the assistant works is no conflict.)
            for(const char* view : {"muted", "solo", "mute", "collapsed", "color", "trackHeight", "unfoldedRowHeight", "rowHeight",
                                    "waveTrackHeight", "foldedPads", "padControls"})
                json.erase(view);
            for(auto it = json.begin(); it != json.end(); ++it) {
                if(it.key() == "pianoNotes" && it.value().is_array())
                    for(auto& note : it.value()) if(note.is_object()) note.erase("harmony");
                strip(it.value());
            }
        } else if(json.is_array()) {
            for(auto& item : json) strip(item);
        }
    }
    void baseline(ofxOceanodeTimelineManager& manager, const ofxOceanodeTimelineSequence& sequence) {
        auto json = manager.sequenceToJson(sequence);
        strip(json);
        parts.clear();
        const std::hash<std::string> hash;
        if(json.contains("tracks") && json["tracks"].is_array())
            for(const auto& track : json["tracks"]) parts[track.value("id", std::string())] = hash(track.dump());
        // (The harmony is hashed from the model: saved only when there is one.)
        std::string harmony;
        for(const auto& key : sequence.harmony.keys) harmony += "k" + num(key.beat, 4) + "," + std::to_string(key.tonic) + "," + std::to_string(key.mode);
        for(const auto& chord : sequence.harmony.chords) {
            harmony += "c" + num(chord.beat, 4) + "," + num(chord.length, 4) + "," + std::to_string(chord.root) + "," + std::to_string(chord.bass) + chord.quality;
            for(int v : chord.intervals) harmony += "." + std::to_string(v);
            if(chord.isMarkov()) harmony += "m" + markovHeader(chord.markov.front()) + markovStepsText(chord.markov.front(), "");
        }
        parts["harmony"] = hash(harmony);
        parts["play"] = hash(json.contains("play") ? json["play"].dump() : std::string());
        whole = hash(json.dump() + harmony);
    }
};

// ---- Parsing what the model writes ----

inline std::vector<std::string> splitTrimmed(const std::string& text, char separator) {
    std::vector<std::string> out;
    std::string item;
    auto push = [&]() {
        const auto first = item.find_first_not_of(" \t\r\n");
        if(first != std::string::npos) out.push_back(item.substr(first, item.find_last_not_of(" \t\r\n") - first + 1));
        item.clear();
    };
    for(char c : text) { if(c == separator) push(); else item += c; }
    push();
    return out;
}
inline bool parseNumber(const std::string& text, double& value) {
    if(text.empty()) return false;
    char* end = nullptr;
    value = std::strtod(text.c_str(), &end);
    return end != nullptr && *end == '\0' && std::isfinite(value);
}
// "F#2", "Bb3", "C-1", or a MIDI number.
inline bool parsePitch(const std::string& text, int& midi) {
    double number = 0.0;
    if(parseNumber(text, number)) { midi = static_cast<int>(std::lround(number)); return midi >= 0 && midi <= 127; }
    if(text.empty()) return false;
    static const int base[7] = {9, 11, 0, 2, 4, 5, 7};   // A B C D E F G
    const char letter = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
    if(letter < 'A' || letter > 'G') return false;
    int pc = base[letter - 'A'];
    size_t at = 1;
    while(at < text.size() && (text[at] == '#' || text[at] == 'b')) { pc += text[at] == '#' ? 1 : -1; ++at; }
    double octave = 0.0;
    if(!parseNumber(text.substr(at), octave)) return false;
    midi = pc + 12 * (static_cast<int>(octave) + 1);
    return midi >= 0 && midi <= 127;
}

struct ParsedNote { double beat = 0.0, length = 0.25; std::vector<int> pitches; float velocity = -1.0f, probability = 1.0f; bool slide = false; };
// "2.75 F#2 .3 v.9; 3.5 F#2+A2 .22 p.5 slide": beat, pitch(es), length, then
// optional v<velocity> p<probability> slide.
inline bool parseNotes(const std::string& text, std::vector<ParsedNote>& out, std::string& error) {
    for(const auto& entry : splitTrimmed(text, ';')) {
        const auto tokens = splitTrimmed(entry, ' ');
        ParsedNote note;
        if(tokens.size() < 3 || !parseNumber(tokens[0], note.beat) || !parseNumber(tokens[2], note.length)) {
            error = "Unreadable note \"" + entry + "\": write \"beat pitch length\", e.g. \"2.75 F#2 .3 v.9\".";
            return false;
        }
        for(const auto& name : splitTrimmed(tokens[1], '+')) {
            int midi = 0;
            if(!parsePitch(name, midi)) { error = "Unreadable pitch \"" + name + "\" in \"" + entry + "\" (use names like F#2, C4 = 60)."; return false; }
            note.pitches.push_back(midi);
        }
        if(note.pitches.empty() || note.length <= 0.0 || note.length > 256.0) { error = "Bad pitch or length in \"" + entry + "\"."; return false; }
        for(size_t i = 3; i < tokens.size(); ++i) {
            double value = 0.0;
            if(tokens[i] == "slide") note.slide = true;
            else if(tokens[i].size() > 1 && tokens[i][0] == 'v' && parseNumber(tokens[i].substr(1), value) && value >= 0.0 && value <= 1.0) note.velocity = static_cast<float>(value);
            else if(tokens[i].size() > 1 && tokens[i][0] == 'p' && parseNumber(tokens[i].substr(1), value) && value >= 0.0 && value <= 1.0) note.probability = static_cast<float>(value);
            else { error = "Unreadable \"" + tokens[i] + "\" in \"" + entry + "\" (v0..1 velocity, p0..1 probability, slide)."; return false; }
        }
        out.push_back(std::move(note));
    }
    return true;
}

// "31 v1; 26.6 v.6 p.5 r2 +2st d2 f-.3": beat, then optional velocity,
// probability, ratchet, pitch in semitones, decay multiplier, filter, chance
// group (hits of one group roll together).
inline bool parseHits(const std::string& text, std::vector<std::pair<double, ofxOceanodeTimelineDrumStep>>& out, std::string& error) {
    for(const auto& entry : splitTrimmed(text, ';')) {
        const auto tokens = splitTrimmed(entry, ' ');
        double beat = 0.0;
        if(tokens.empty() || !parseNumber(tokens[0], beat)) { error = "Unreadable hit \"" + entry + "\": start with its beat, e.g. \"26.5 v.6 p.5\"."; return false; }
        ofxOceanodeTimelineDrumStep hit;
        for(size_t i = 1; i < tokens.size(); ++i) {
            const auto& token = tokens[i];
            double value = 0.0;
            if(token.size() > 2 && token.compare(token.size() - 2, 2, "st") == 0 && parseNumber(token.substr(token[0] == '+' ? 1 : 0, token.size() - 2 - (token[0] == '+' ? 1 : 0)), value) && std::abs(value) <= 24)
                hit.pitch = static_cast<int>(std::lround(value));
            else if(token.size() > 1 && token[0] == 'v' && parseNumber(token.substr(1), value) && value >= 0.0 && value <= 1.0) hit.velocity = static_cast<float>(value);
            else if(token.size() > 1 && token[0] == 'p' && parseNumber(token.substr(1), value) && value >= 0.0 && value <= 1.0) hit.probability = static_cast<float>(value);
            else if(token.size() > 1 && token[0] == 'r' && parseNumber(token.substr(1), value) && value >= 1.0 && value <= 8.0) hit.ratchet = static_cast<int>(std::lround(value));
            else if(token.size() > 1 && token[0] == 'd' && parseNumber(token.substr(1), value) && value >= 0.1 && value <= 24.0) hit.duration = static_cast<float>(value);
            else if(token.size() > 1 && token[0] == 'f' && parseNumber(token.substr(1), value) && value >= -1.0 && value <= 1.0) hit.filter = static_cast<float>(value);
            else if(token.size() > 1 && token[0] == 'g' && parseNumber(token.substr(1), value) && value >= 1.0 && value <= 16.0) hit.chanceGroup = static_cast<int>(std::lround(value));
            else { error = "Unreadable \"" + token + "\" in hit \"" + entry + "\" (v velocity 0..1, p probability 0..1, r ratchet 1..8, +Nst pitch, d decay x0.1..24, f filter -1..1, g chance group 1..16)."; return false; }
        }
        out.push_back({beat, hit});
    }
    return true;
}

// ---- The tools' definitions ----

inline bool isEditTool(const std::string& name) {
    static const std::set<std::string> names = {"set_notes", "set_drum_row", "set_swing", "set_harmony", "set_key", "add_clip",
                                                "set_clip", "remove_clip", "set_loop", "set_tempo", "set_track_muted", "undo_last_change"};
    return names.count(name) > 0;
}

inline nlohmann::json editToolDefinitions() {
    using Json = nlohmann::json;
    auto tool = [](const std::string& name, const std::string& description, Json properties) {
        Json required = Json::array();
        for(auto it = properties.begin(); it != properties.end(); ++it) required.push_back(it.key());
        return Json{{"name", name}, {"description", description}, {"strict", true}, {"eager_input_streaming", true},
                    {"input_schema", {{"type", "object"}, {"properties", properties}, {"required", required}, {"additionalProperties", false}}}};
    };
    const Json text = {{"type", "string"}};
    const Json number = {{"type", "number"}};
    const Json integer = {{"type", "integer"}};
    const Json boolean = {{"type", "boolean"}};
    auto described = [](Json type, const std::string& description) { type["description"] = description; return type; };
    const Json track = described(text, "Track name (any case), id, or 1-based position");
    const Json clip = described(text, "Clip name or 1-based position on its track; \"\" for the clip that covers the beats (or the track's only clip)");
    Json tools = Json::array();
    tools.push_back(tool("set_notes",
        "Write the notes of a Piano Roll clip between two beats: the notes that START in [from_beat, to_beat) are replaced by "
        "the ones given (give none to clear the range). Beats are timeline beats (0 = the song's start; bar n starts at "
        "(n-1) x beats per bar). In a clip whose content repeats, write inside its first pass: every repeat plays it. "
        "The result shows what now plays there.",
        {{"track", track}, {"clip", clip},
         {"from_beat", number}, {"to_beat", number},
         {"notes", described(text, "Notes separated by ';', each \"beat pitch length\" then optional v<0..1> velocity (omitted: the velocity "
                                   "of the note it replaces, or of its neighbour), p<0..1> probability, slide. Chords with '+'. Example: \"2.75 F#2 .3 v.9; 3.5 F#2 .22; 4 F#3+A3+C#4 .5\". \"\" clears the range.")}}));
    tools.push_back(tool("set_drum_row",
        "Write one row (kit piece) of a Drum Grid clip over a range of bars: its hits in those bars are replaced. Give `steps` "
        "(one bar of step characters on the lane's step grid, or several bars separated by '|', repeated over the range: "
        "X accent, x hit, o ghost, r ratchet of 2, . rest; spaces are ignored) and/or `hits` for anything the steps cannot "
        "say (off-grid, exact velocity, probability, pitch). A row that plays the same in every bar keeps a short pattern "
        "by itself. To add a row for a pad that has none, set new_pad to the pad number.",
        {{"track", track}, {"clip", clip},
         {"row", described(text, "Row name (\"Snare\") or \"pad 3\"")},
         {"from_bar", integer}, {"to_bar", described(integer, "Last bar written, inclusive")},
         {"steps", described(text, "e.g. \".... X... .... X...\" or \"X... .... ..x. ....|X... ...x ..x. ....\"; \"\" for none")},
         {"hits", described(text, "Extra hits separated by ';', each \"beat\" (timeline beat) then optional v<0..1> p<0..1> r<1..8> +Nst d<decay x> f<-1..1> g<chance group 1..16: hits of a group play together or not at all>; \"\" for none")},
         {"new_pad", described(integer, "0 to edit an existing row; a pad number (1..) to create the row on that pad")}}));
    tools.push_back(tool("set_swing",
        "Swing of a Drum Grid clip: every other step of the swing grid is delayed by amount x grid. 0 is straight; about 0.28 on 0.25 is a garage shuffle.",
        {{"track", track}, {"clip", clip}, {"amount", described(number, "0 .. 0.75")}, {"grid_beats", described(number, "The swing grid in beats, usually 0.25 (16ths) or 0.5")}}));
    tools.push_back(tool("set_harmony",
        "Write chords on the Harmony track: each chord replaces what it covers. Followers (lanes that follow the harmony) "
        "re-voice by themselves a moment later. A Markov region (MARKOV in the state) is refused unless the same call first removes it whole.",
        {{"chords", described(text, "Chords separated by ';', each \"beat symbol length\" in beats: \"0 F#m7 8; 8 F#m 8; 16 Em7 8; 24 Gmaj7 8\". "
                                    "Symbols as written in the state (F#m7, Gmaj7, Em7/B) or Roman numerals in the key (i7, bVII); \"-\" as the symbol removes the chords there.")}}));
    tools.push_back(tool("set_key", "Set the key from a beat on (0 for the whole song).",
        {{"beat", number}, {"key", described(text, "Tonic and mode: \"F# minor\", \"C major\", \"D dorian\"")}}));
    tools.push_back(tool("add_clip",
        "Add a clip to a track that already has one: empty, or a copy of another of its clips. It may not overlap the track's other clips.",
        {{"track", track}, {"start_beat", number}, {"length_beats", number},
         {"copy_from", described(text, "\"\" for an empty clip, or the name / 1-based position of the clip to copy with its content")},
         {"name", described(text, "The new clip's name; \"\" to let the timeline name it")}}));
    tools.push_back(tool("set_clip",
        "Move, resize, mute or set the chance of a clip. Resizing changes how much of its content plays (a repeating clip shows more or fewer repeats).",
        {{"track", track}, {"clip", described(text, "Clip name or 1-based position on its track")},
         {"start_beat", number}, {"length_beats", number}, {"muted", boolean}, {"chance", described(number, "0..1; 1 always plays")}}));
    tools.push_back(tool("remove_clip", "Remove a clip from its track.",
        {{"track", track}, {"clip", described(text, "Clip name or 1-based position on its track")}}));
    tools.push_back(tool("set_loop", "The timeline's loop.", {{"enabled", boolean}, {"from_beat", number}, {"to_beat", number}}));
    tools.push_back(tool("set_tempo", "The song's tempo. (A separate undo step: tempo belongs to the transport.)", {{"bpm", described(number, "20 .. 300")}}));
    tools.push_back(tool("set_track_muted", "Mute or unmute a track.", {{"track", track}, {"muted", boolean}}));
    tools.push_back(tool("undo_last_change",
        "Undo everything you changed in this request so far (one step). Refused if the user has edited the timeline since.",
        {{"reason", described(text, "One line, shown to the user")}}));
    return tools;
}

// ---- Running them ----

struct EditRun {
    const LiveContext& context;
    EditSession& session;
    ofxOceanodeTimelineManager& manager;
    ofxOceanodeTimelineSequence& sequence;
    SongInfo info;
    // The timeline as it is now, hashed once per call (it is the costly part).
    EditSession nowState;
    bool haveNow = false;
    const EditSession& current() {
        if(!haveNow) { nowState.baseline(manager, sequence); haveNow = true; }
        return nowState;
    }

    // What an edit tool may touch.
    std::string checkTrack(const ofxOceanodeTimelineTrack& track) const {
        if(!session.scope.trackIds.empty() && !session.scope.trackIds.count(track.id)) {
            std::string names;
            for(const auto& id : session.scope.trackIds)
                if(const auto* t = sequence.findTrack(id)) names += (names.empty() ? "" : ", ") + t->name;
            return "Track \"" + track.name + "\" is outside this request's scope (the user selected: " + names +
                   "). Tell the user and ask them to select it or clear the selection.";
        }
        return "";
    }
    std::string checkRange(double from, double to) const {
        if(session.scope.hasRange && (from < session.scope.from - 1e-6 || to > session.scope.to + 1e-6))
            return "Beats " + num(from) + "-" + num(to) + " are outside this request's scope (beats " + num(session.scope.from) + "-" +
                   num(session.scope.to) + "). Tell the user and ask them to widen it.";
        return "";
    }
    // A part the user changed since the request began (or since the assistant last wrote it).
    std::string checkUntouched(const std::string& part, const std::string& what) {
        settleIfDue();
        const auto& now = current();
        const auto before = session.parts.find(part);
        const auto current = now.parts.find(part);
        if(before != session.parts.end() && current != now.parts.end() && before->second != current->second)
            return "The user changed " + what + " while you were working. Stop: tell them what you were about to do there and ask whether to go on.";
        return "";
    }
    void settleIfDue() {
        // What the engine did after a harmony change (followers re-voiced) is not a user edit.
        if(session.settle && session.frame > session.settleFrame) {
            session.baseline(manager, sequence);
            session.settle = false;
            haveNow = false;
        }
    }

    // Applies one validated change as part of the request's undo step.
    void apply(const std::function<void()>& change, bool harmonyChanged = false) {
        settleIfDue();
        const bool userEditedSince = current().whole != session.whole;
        manager.beginTimelineEdit(sequence);
        change();
        manager.invalidateSchedule();
        if(session.stepRecorded && session.stepSequence == &sequence && !userEditedSince) {
            manager.foldTimelineEdit(sequence);
        } else if(manager.endTimelineEdit(sequence)) {
            if(userEditedSince) session.steps = 0;   // what came before is under the user's step now
            ++session.steps;
            session.stepRecorded = true;
            session.stepSequence = &sequence;
            recordedSteps().push_back(&sequence);
            if(recordedSteps().size() > 32) recordedSteps().erase(recordedSteps().begin());
        }
        ++contentSerial();
        ++session.changes;
        session.baseline(manager, sequence);
        haveNow = false;
        if(harmonyChanged) { session.settle = true; session.settleFrame = session.frame; }
    }

    // A clip of `track` by name, 1-based position, or (empty) the one covering [from, to).
    ofxOceanodeTimelineClip* findClip(ofxOceanodeTimelineTrack& track, const std::string& query, double from, double to, std::string& error) const {
        if(track.clips.empty()) { error = "Track \"" + track.name + "\" has no clip."; return nullptr; }
        if(query.empty()) {
            if(track.clips.size() == 1) return &track.clips.front();
            for(auto& clip : track.clips)
                if(from >= clip.startBeat - 1e-6 && to <= clip.startBeat + clip.durationBeats + 1e-6) return &clip;
        } else {
            for(auto& clip : track.clips) if(lowerCopy(clip.name) == lowerCopy(query)) return &clip;
            double index = 0.0;
            if(parseNumber(query, index) && index >= 1 && index <= track.clips.size()) return &track.clips[static_cast<size_t>(index) - 1];
        }
        error = "No clip " + (query.empty() ? "covers beats " + num(from) + "-" + num(to) : "\"" + query + "\"") + " on \"" + track.name + "\". Its clips:";
        for(const auto& clip : track.clips) error += " \"" + clip.name + "\" (beats " + num(clip.startBeat) + "-" + num(clip.startBeat + clip.durationBeats) + ")";
        return nullptr;
    }
    // Writes address a clip's content directly: only where content and timeline agree.
    std::string checkPlain(const ofxOceanodeTimelineClip& clip) const {
        if(clip.reversed) return "Clip \"" + clip.name + "\" plays reversed: its content can't be written from here. Suggest the edit to the user instead.";
        if(std::abs(ofxOceanodeTimelineClipTime::effectiveStretch(clip) - 1.0) > 1e-6)
            return "Clip \"" + clip.name + "\" is stretched: its content can't be written from here. Suggest the edit to the user instead.";
        if(std::abs(ofxOceanodeTimelineClipTime::playedOffset(clip)) > 1e-6)
            return "Clip \"" + clip.name + "\" starts its content at an offset: it can't be written from here. Suggest the edit to the user instead.";
        return "";
    }
    // [from, to) of the timeline inside the clip's first pass of its content, as source beats.
    std::string sourceRange(const ofxOceanodeTimelineClip& clip, double from, double to, double& sourceFrom, double& sourceTo) const {
        const double content = ofxOceanodeTimelineClipTime::sourceDuration(clip);
        const double passEnd = clip.startBeat + std::min(content, clip.durationBeats);
        if(to <= from) return "to must be after from.";
        if(from < clip.startBeat - 1e-6 || to > passEnd + 1e-6) {
            std::string why = "Beats " + num(from) + "-" + num(to) + " are outside what can be written in clip \"" + clip.name + "\": beats " +
                              num(clip.startBeat) + "-" + num(passEnd);
            if(content < clip.durationBeats - 1e-6)
                why += " (its content is " + num(content) + " beats, repeated until beat " + num(clip.startBeat + clip.durationBeats) +
                       ": write the first pass and every repeat plays it)";
            return why + ".";
        }
        sourceFrom = from - clip.startBeat;
        sourceTo = to - clip.startBeat;
        return "";
    }
};

inline std::string runEditTool(const std::string& name, const nlohmann::json& input, const LiveContext& context, EditSession& session, bool& isError) {
    namespace theory = ofxOceanodeTimelineHarmonyTheory;
    isError = false;
    auto fail = [&](const std::string& why) { isError = true; return why; };
    auto str = [&](const char* key) { return input.is_object() && input.contains(key) && input[key].is_string() ? input[key].get<std::string>() : std::string(); };
    auto numberOf = [&](const char* key, double fallback = 0.0) { return input.is_object() && input.contains(key) && input[key].is_number() ? input[key].get<double>() : fallback; };
    auto flagOf = [&](const char* key) { return input.is_object() && input.contains(key) && input[key].is_boolean() && input[key].get<bool>(); };
    auto has = [&](const char* key) { return input.is_object() && input.contains(key); };

    if(!session.enabled) return fail("Edits are switched off in the panel (\"Allow edits\"). Describe the change as text instead.");
    if(context.manager == nullptr) return fail("No timeline.");
    if(ofxOceanodeTimelineManager::isEditLocked()) return fail("The timeline is locked (its padlock). Ask the user to unlock it.");
    auto* sequencePointer = context.manager->findTimeline(context.ref);
    if(sequencePointer == nullptr) return fail("No timeline is open. Make one with create_timeline, then go on.");
    EditRun run{context, session, *context.manager, *sequencePointer, context.songInfo()};
    auto& sequence = *sequencePointer;
    const auto& info = run.info;
    const double bpb = info.beatsPerBar();

    auto trackOf = [&](std::string& error) -> ofxOceanodeTimelineTrack* {
        const auto* found = findTrack(sequence, str("track"));
        if(found == nullptr) {
            error = "No track \"" + str("track") + "\". Tracks:";
            for(const auto& t : sequence.tracks) error += " " + t.name + ";";
            return nullptr;
        }
        auto* track = sequence.findTrack(found->id);
        error = run.checkTrack(*track);
        if(error.empty()) error = run.checkUntouched(track->id, "track \"" + track->name + "\"");
        return error.empty() ? track : nullptr;
    };

    if(name == "set_notes") {
        std::string error;
        auto* track = trackOf(error);
        if(track == nullptr) return fail(error);
        const double from = numberOf("from_beat"), to = numberOf("to_beat");
        if(!(error = run.checkRange(from, to)).empty()) return fail(error);
        auto* clip = run.findClip(*track, str("clip"), from, to, error);
        if(clip == nullptr) return fail(error);
        ofxOceanodeTimelineLane* lane = nullptr;
        for(auto& l : clip->lanes) if(l.type == LaneType::PianoRoll) { lane = &l; break; }
        if(lane == nullptr) return fail("Clip \"" + clip->name + "\" has no Piano Roll lane (a Drum Grid? use set_drum_row).");
        if(!(error = run.checkPlain(*clip)).empty()) return fail(error);
        double sourceFrom = 0.0, sourceTo = 0.0;
        if(!(error = run.sourceRange(*clip, from, to, sourceFrom, sourceTo)).empty()) return fail(error);
        std::vector<ParsedNote> parsed;
        if(!parseNotes(str("notes"), parsed, error)) return fail(error);
        const double content = ofxOceanodeTimelineClipTime::sourceDuration(*clip);
        std::vector<ofxOceanodeTimelinePianoNote> written;
        std::string notes;
        for(const auto& p : parsed) {
            if(p.beat < from - 1e-6 || p.beat >= to - 1e-6)
                return fail("The note at beat " + num(p.beat) + " starts outside [" + num(from) + ", " + num(to) + "). Nothing was changed: widen the range or move the note.");
            for(int pitch : p.pitches) {
                ofxOceanodeTimelinePianoNote note;
                note.startBeat = std::max(0.0, p.beat - clip->startBeat);
                note.durationBeats = p.length;
                if(note.startBeat + note.durationBeats > content + 1e-6) {
                    note.durationBeats = std::max(1.0 / 96.0, content - note.startBeat);
                    notes = " Notes running past the clip's content were shortened to end with it.";
                }
                note.pitch = pitch;
                note.velocity = p.velocity < 0.0f ? lane->pianoDefaultVelocity : p.velocity;
                note.probability = p.probability;
                note.slide = p.slide;
                written.push_back(note);
            }
        }
        if(lane->pianoNotes.size() + written.size() > 20000) return fail("Too many notes.");
        // What a rewritten note keeps: a note at the same place and pitch as
        // one it replaces keeps that note's handle values, mutation and (when
        // no v is given) velocity; any other new note takes the handle values
        // of the nearest note the lane had (a per-note cutoff, say).
        {
            const auto old = lane->pianoNotes;
            size_t next = 0;
            for(const auto& p : parsed)
                for(size_t k = 0; k < p.pitches.size(); ++k, ++next) {
                    auto& note = written[next];
                    const ofxOceanodeTimelinePianoNote* same = nullptr;
                    const ofxOceanodeTimelinePianoNote* nearest = nullptr;
                    for(const auto& o : old) {
                        if(std::abs(o.startBeat - note.startBeat) < 1e-4 && o.pitch == note.pitch) same = &o;
                        if(nearest == nullptr || std::abs(o.startBeat - note.startBeat) < std::abs(nearest->startBeat - note.startBeat)) nearest = &o;
                    }
                    if(same != nullptr) {
                        note.expression = same->expression;
                        note.mutation = same->mutation;
                        note.mutationGroup = same->mutationGroup;
                        if(p.velocity < 0.0f) note.velocity = same->velocity;
                    } else if(nearest != nullptr) {
                        note.expression = nearest->expression;
                        if(p.velocity < 0.0f) note.velocity = nearest->velocity;
                    }
                }
        }
        size_t removed = 0;
        run.apply([&]() {
            auto& all = lane->pianoNotes;
            const auto before = all.size();
            all.erase(std::remove_if(all.begin(), all.end(), [&](const ofxOceanodeTimelinePianoNote& n) {
                return n.startBeat >= sourceFrom - 1e-6 && n.startBeat < sourceTo - 1e-6;
            }), all.end());
            removed = before - all.size();
            for(const auto& note : written) {
                all.push_back(note);
                lane->pianoLowPitch = std::min(lane->pianoLowPitch, note.pitch);
                lane->pianoHighPitch = std::max(lane->pianoHighPitch, note.pitch);
            }
            std::stable_sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.startBeat < b.startBeat; });
        });
        std::ostringstream out;
        out << "Wrote " << written.size() << " note" << (written.size() == 1 ? "" : "s") << " (replacing " << removed << ") in \"" << track->name
            << "\" / \"" << clip->name << "\", beats " << num(from) << "-" << num(to) << "." << notes;
        if(content < clip->durationBeats - 1e-6) out << " The content repeats every " << num(content) << " beats: every repeat plays this.";
        if(lane->pianoMonophonic && std::any_of(parsed.begin(), parsed.end(), [](const ParsedNote& p) { return p.pitches.size() > 1; }))
            out << " This lane is mono: of notes that sound together only one plays.";
        if(lane->pianoHarmony == 3) out << " This lane follows the harmony: the notes keep their place in it, so a later chord change moves them.";
        out << "\nNow there (positions inside each bar):\n";
        describePianoLane(out, *clip, *lane, info, from, to, true, "  ");
        return out.str();
    }

    if(name == "set_drum_row") {
        std::string error;
        auto* track = trackOf(error);
        if(track == nullptr) return fail(error);
        const int fromBar = static_cast<int>(numberOf("from_bar")), toBar = static_cast<int>(numberOf("to_bar"));
        if(fromBar < 1 || toBar < fromBar) return fail("Bars count from 1, and to_bar is the last bar written (inclusive).");
        const double from = (fromBar - 1) * bpb, to = toBar * bpb;
        if(!(error = run.checkRange(from, to)).empty()) return fail(error);
        auto* clip = run.findClip(*track, str("clip"), from, to, error);
        if(clip == nullptr) return fail(error);
        ofxOceanodeTimelineLane* lane = nullptr;
        for(auto& l : clip->lanes) if(l.type == LaneType::DrumGrid) { lane = &l; break; }
        if(lane == nullptr) return fail("Clip \"" + clip->name + "\" has no Drum Grid lane (a Piano Roll? use set_notes).");
        if(!(error = run.checkPlain(*clip)).empty()) return fail(error);
        double sourceFrom = 0.0, sourceTo = 0.0;
        if(!(error = run.sourceRange(*clip, from, to, sourceFrom, sourceTo)).empty()) return fail(error);
        const double content = ofxOceanodeTimelineClipTime::sourceDuration(*clip);
        if(content > ofxOceanodeTimelineDrumGrid::kMaxLength + 1e-6)
            return fail("This clip's content is longer than a drum row can be (" + num(ofxOceanodeTimelineDrumGrid::kMaxLength) + " beats). Suggest the edit to the user instead.");
        // The row.
        const auto rowQuery = lowerCopy(str("row"));
        const int newPad = static_cast<int>(numberOf("new_pad"));
        int rowIndex = -1;
        for(size_t i = 0; i < lane->drumRows.size(); ++i) {
            const auto& row = lane->drumRows[i];
            if(lowerCopy(row.name) == rowQuery || rowQuery == "pad " + std::to_string(row.slot + 1) || rowQuery == "pad" + std::to_string(row.slot + 1)) { rowIndex = static_cast<int>(i); break; }
        }
        if(rowIndex < 0 && newPad <= 0) {
            error = "No row \"" + str("row") + "\" in \"" + clip->name + "\". Rows:";
            for(const auto& row : lane->drumRows) error += " " + row.name + " (pad " + std::to_string(row.slot + 1) + ");";
            return fail(error + " To add a row, set new_pad to its pad number.");
        }
        if(rowIndex < 0) {
            if(newPad > 64) return fail("new_pad is a pad number, 1..64.");
            for(const auto& row : lane->drumRows)
                if(row.slot == newPad - 1) return fail("Pad " + std::to_string(newPad) + " already has the row \"" + row.name + "\": write that row.");
            if(static_cast<int>(lane->drumRows.size()) >= ofxOceanodeTimelineDrumGrid::kMaxRows) return fail("The grid has its maximum of rows.");
        }
        // The new hits, in source beats.
        const double step = ofxOceanodeTimelineDrumGrid::effectiveStepBeats(*lane, info.gridBeats);
        const int cellsPerBar = std::max(1, static_cast<int>(std::lround(bpb / step)));
        std::vector<ofxOceanodeTimelineDrumStep> fresh;
        const float rowGate = rowIndex >= 0 ? lane->drumRows[static_cast<size_t>(rowIndex)].gate : 0.5f;
        const auto bars = splitTrimmed(str("steps"), '|');
        std::vector<std::string> cells;
        for(const auto& bar : bars) {
            std::string compact;
            for(char c : bar) if(!std::isspace(static_cast<unsigned char>(c))) compact += c;
            if(static_cast<int>(compact.size()) != cellsPerBar)
                return fail("A bar of steps must have " + std::to_string(cellsPerBar) + " characters here (steps of " + shortNum(step) + " beat); \"" + bar + "\" has " +
                            std::to_string(compact.size()) + ". Nothing was changed.");
            for(char c : compact)
                if(std::string("Xxor.-").find(c) == std::string::npos)
                    return fail(std::string("Unknown step character '") + c + "' (X accent, x hit, o ghost, r ratchet, . rest; use hits for probability). Nothing was changed.");
            cells.push_back(compact);
        }
        if(!cells.empty())
            for(int bar = fromBar; bar <= toBar; ++bar) {
                const auto& pattern = cells[static_cast<size_t>(bar - fromBar) % cells.size()];
                for(int i = 0; i < cellsPerBar; ++i) {
                    const char c = pattern[static_cast<size_t>(i)];
                    if(c == '.' || c == '-') continue;
                    ofxOceanodeTimelineDrumStep hit;
                    hit.beat = (bar - 1) * bpb + i * step - clip->startBeat;
                    hit.length = step;
                    hit.gate = rowGate;
                    hit.velocity = c == 'X' ? 1.0f : c == 'o' ? 0.4f : 0.8f;
                    if(c == 'r') hit.ratchet = 2;
                    fresh.push_back(hit);
                }
            }
        std::vector<std::pair<double, ofxOceanodeTimelineDrumStep>> extra;
        if(!parseHits(str("hits"), extra, error)) return fail(error + " Nothing was changed.");
        for(auto& [beat, hit] : extra) {
            if(beat < from - 1e-6 || beat >= to - 1e-6)
                return fail("The hit at beat " + num(beat) + " is outside bars " + std::to_string(fromBar) + "-" + std::to_string(toBar) + " (beats " + num(from) + "-" + num(to) + "). Nothing was changed.");
            hit.beat = beat - clip->startBeat;
            hit.length = step;
            hit.gate = rowGate;
            // (An explicit hit replaces a step at the same place.)
            fresh.erase(std::remove_if(fresh.begin(), fresh.end(), [&](const auto& s) { return std::abs(s.beat - hit.beat) < 1e-4; }), fresh.end());
            fresh.push_back(hit);
        }
        // The row unrolled over the clip's content, the range replaced, then folded back to its shortest pattern.
        ofxOceanodeTimelineDrumRow result;
        if(rowIndex >= 0) result = lane->drumRows[static_cast<size_t>(rowIndex)];
        else { result.slot = newPad - 1; result.name = str("row"); result.length = bpb; }
        std::vector<ofxOceanodeTimelineDrumStep> unrolled;
        for(double base = 0.0; base < content - 1e-9; base += result.length)
            for(const auto& hit : result.steps) {
                if(ofxOceanodeTimelineDrumGrid::stepHidden(result, hit) || hit.beat < 0.0) continue;
                if(base + hit.beat >= content - 1e-9) continue;
                auto copy = hit;
                copy.beat = base + hit.beat;
                if(copy.beat >= sourceFrom - 1e-6 && copy.beat < sourceTo - 1e-6) continue;   // replaced
                unrolled.push_back(copy);
            }
        unrolled.insert(unrolled.end(), fresh.begin(), fresh.end());
        std::sort(unrolled.begin(), unrolled.end(), [](const auto& a, const auto& b) { return a.beat < b.beat; });
        auto same = [](const ofxOceanodeTimelineDrumStep& a, const ofxOceanodeTimelineDrumStep& b, double shift) {
            return std::abs(a.beat + shift - b.beat) < 1e-4 && std::abs(a.velocity - b.velocity) < 1e-4 && a.pitch == b.pitch &&
                   std::abs(a.probability - b.probability) < 1e-4 && a.ratchet == b.ratchet && std::abs(a.duration - b.duration) < 1e-4 &&
                   std::abs(a.filter - b.filter) < 1e-4 && std::abs(a.stutter - b.stutter) < 1e-4 && std::abs(a.gate - b.gate) < 1e-4 &&
                   std::abs(a.length - b.length) < 1e-4 && a.chanceGroup == b.chanceGroup;
        };
        auto periodic = [&](double period) {
            if(std::abs(std::round(content / period) * period - content) > 1e-6) return false;
            std::vector<ofxOceanodeTimelineDrumStep> first;
            for(const auto& hit : unrolled) if(hit.beat < period - 1e-6) first.push_back(hit);
            size_t matched = 0;
            for(double base = 0.0; base < content - 1e-9; base += period)
                for(const auto& hit : first) {
                    const auto found = std::find_if(unrolled.begin(), unrolled.end(), [&](const auto& other) { return same(hit, other, base); });
                    if(found == unrolled.end()) return false;
                    ++matched;
                }
            return matched == unrolled.size();
        };
        double length = content;
        std::vector<double> candidates;
        if(rowIndex >= 0) candidates.push_back(result.length);
        for(double period = bpb; period < content - 1e-9; period *= 2.0) candidates.push_back(period);
        std::sort(candidates.begin(), candidates.end());
        for(double period : candidates) if(period < content - 1e-9 && periodic(period)) { length = period; break; }
        result.length = length;
        result.steps.clear();
        for(const auto& hit : unrolled) if(hit.beat < length - 1e-6) result.steps.push_back(hit);
        if(result.steps.size() > static_cast<size_t>(ofxOceanodeTimelineDrumGrid::kMaxHitsPerRow)) return fail("Too many hits for one row.");
        ofxOceanodeTimelineDrumGrid::normalizeRow(result);
        run.apply([&]() {
            if(rowIndex >= 0) lane->drumRows[static_cast<size_t>(rowIndex)] = result;
            else { lane->drumRows.push_back(result); rowIndex = static_cast<int>(lane->drumRows.size()) - 1; }
        });
        const auto& row = lane->drumRows[static_cast<size_t>(rowIndex)];
        std::ostringstream out;
        out << "Wrote row \"" << row.name << "\" (pad " << row.slot + 1 << ") of \"" << track->name << "\", "
            << (fromBar == toBar ? "bar " + std::to_string(fromBar) : "bars " + std::to_string(fromBar) + "-" + std::to_string(toBar)) << ": " << fresh.size() << " hit" << (fresh.size() == 1 ? "" : "s") << " there. Its pattern is now " << num(row.length) << " beats long.\n"
            << "The row over the whole clip: " << drumBars(drumPlays(*clip, row, clip->startBeat, clip->startBeat + clip->durationBeats), step, info,
                                                         clip->startBeat, clip->startBeat + clip->durationBeats) << "\n";
        if(content < clip->durationBeats - 1e-6) out << "The clip's content repeats every " << num(content) << " beats.\n";
        return out.str();
    }

    if(name == "set_swing") {
        std::string error;
        auto* track = trackOf(error);
        if(track == nullptr) return fail(error);
        auto* clip = run.findClip(*track, str("clip"), 0.0, 0.0, error);
        if(clip == nullptr && str("clip").empty() && !track->clips.empty()) clip = &track->clips.front();
        if(clip == nullptr) return fail(error);
        const double amount = numberOf("amount"), grid = numberOf("grid_beats", 0.25);
        if(amount < 0.0 || amount > 0.75) return fail("Swing is 0 .. 0.75.");
        if(grid < 1.0 / 96.0 || grid > 4.0) return fail("The swing grid is 1/96 .. 4 beats (usually 0.25).");
        if(!(error = run.checkRange(clip->startBeat, clip->startBeat + clip->durationBeats)).empty()) return fail(error);
        int lanes = 0;
        for(const auto& l : clip->lanes) if(l.type == LaneType::DrumGrid) ++lanes;
        if(lanes == 0) return fail("Clip \"" + clip->name + "\" has no Drum Grid lane: swing belongs to Drum Grids. (Piano Roll notes are placed by hand: write them late.)");
        run.apply([&]() {
            for(auto& l : clip->lanes) if(l.type == LaneType::DrumGrid) { l.drumSwing = static_cast<float>(amount); l.drumSwingBeats = grid; }
        });
        return "Swing of \"" + track->name + "\" / \"" + clip->name + "\" is " + shortNum(amount, 2) + " on " + shortNum(grid) + " beat.";
    }

    if(name == "set_harmony") {
        std::string error;
        if(!session.scope.trackIds.empty())
            return fail("The harmony moves every track that follows it: outside this request's scope (the user selected tracks). Tell the user and ask them to clear the selection.");
        if(!(error = run.checkUntouched("harmony", "the Harmony track")).empty()) return fail(error);
        struct Entry { double beat, length; bool remove; theory::ChordData chord; };
        std::vector<Entry> entries;
        for(const auto& text : splitTrimmed(str("chords"), ';')) {
            const auto tokens = splitTrimmed(text, ' ');
            Entry entry{0.0, 0.0, false, {}};
            if(tokens.size() < 3 || !parseNumber(tokens.front(), entry.beat) || !parseNumber(tokens.back(), entry.length) || entry.beat < 0.0 || entry.length <= 0.0)
                return fail("Unreadable chord \"" + text + "\": write \"beat symbol length\", e.g. \"16 Em7 8\". Nothing was changed.");
            std::string symbol;
            for(size_t i = 1; i + 1 < tokens.size(); ++i) symbol += (symbol.empty() ? "" : " ") + tokens[i];
            if(!(error = run.checkRange(entry.beat, entry.beat + entry.length)).empty()) return fail(error);
            entry.remove = symbol == "-";
            if(!entry.remove && !theory::parseRegion(symbol, theory::keyAt(sequence.harmony, entry.beat), entry.beat, entry.length, entry.chord))
                return fail("Unknown chord \"" + symbol + "\" (write symbols like F#m7, Gmaj7, Em7/B, or numerals in the key). Nothing was changed.");
            entries.push_back(entry);
        }
        if(entries.empty()) return fail("No chords given.");
        // A Markov region is the user's generator of chords: written over only
        // once an earlier "-" of this call removes it whole (beat and length).
        {
            std::vector<const ofxOceanodeTimelineHarmonyChord*> removed;
            for(const auto& entry : entries) {
                for(const auto& c : sequence.harmony.chords) {
                    if(!c.isMarkov() || c.beat + c.length <= entry.beat + 1e-6 || c.beat >= entry.beat + entry.length - 1e-6) continue;
                    const bool whole = std::abs(c.beat - entry.beat) < 1e-6 && std::abs(c.length - entry.length) < 1e-6;
                    if(entry.remove && whole) { removed.push_back(&c); continue; }
                    if(std::find(removed.begin(), removed.end(), &c) != removed.end()) continue;
                    return fail("Beats " + num(c.beat) + "-" + num(c.beat + c.length) + " are a Markov region (chords drawn as it plays): "
                                "writing there would replace it. Only if the user asked to replace it, remove it whole first in the same call: \"" +
                                num(c.beat) + " - " + num(c.length) + "; ...\". Nothing was changed.");
                }
            }
        }
        run.apply([&]() {
            auto& h = sequence.harmony;
            h.shown = true;
            for(const auto& entry : entries) {
                theory::ChordData placed = entry.chord;
                placed.beat = entry.beat;
                placed.length = entry.length;
                theory::putChord(h, placed);
                if(entry.remove)
                    h.chords.erase(std::remove_if(h.chords.begin(), h.chords.end(), [&](const auto& c) {
                        return std::abs(c.beat - entry.beat) < 1e-6 && std::abs(c.length - entry.length) < 1e-6;
                    }), h.chords.end());
            }
        }, true);
        return "Harmony written (lanes that follow it re-voice a moment later: read the state again before judging their notes).\n" + harmonyText(sequence, info);
    }

    if(name == "set_key") {
        std::string error;
        if(!(error = run.checkUntouched("harmony", "the Harmony track")).empty()) return fail(error);
        if(!session.scope.wholeSong()) return fail("The key is song-wide: outside this request's scope. Ask the user to clear the selection.");
        const double beat = numberOf("beat");
        const auto tokens = splitTrimmed(str("key"), ' ');
        int tonic = 0;
        if(tokens.empty() || !parsePitch(tokens[0] + "0", tonic) || beat < 0.0) return fail("Write the key as tonic and mode: \"F# minor\".");
        std::string modeText;
        for(size_t i = 1; i < tokens.size(); ++i) modeText += (modeText.empty() ? "" : " ") + lowerCopy(tokens[i]);
        int mode = modeText.empty() ? 0 : -1;
        const auto& modes = harmonybox::modeNames();
        for(size_t i = 0; i < modes.size(); ++i) if(lowerCopy(modes[i]) == modeText) mode = static_cast<int>(i);
        if(modeText == "aeolian" || modeText == "natural minor") mode = harmonybox::MODE_MINOR;
        if(modeText == "ionian") mode = harmonybox::MODE_MAJOR;
        if(mode < 0) {
            error = "Unknown mode \"" + modeText + "\". Modes:";
            for(const auto& m : modes) error += " " + m + ";";
            return fail(error);
        }
        run.apply([&]() { sequence.harmony.shown = true; theory::putKey(sequence.harmony, beat, tonic % 12, mode); }, true);
        return "Key set.\n" + harmonyText(sequence, info);
    }

    if(name == "add_clip" || name == "set_clip" || name == "remove_clip") {
        std::string error;
        auto* track = trackOf(error);
        if(track == nullptr) return fail(error);
        if(track->isMarkerTrack || track->isFolder || track->isMorphTrack || track->isGlobalTrack || track->isMacroTrack() || track->isWaveTrack)
            return fail("\"" + track->name + "\" is a " + trackKind(*track) + ": its clips are not edited from here. Suggest the change to the user instead.");
        auto overlaps = [&](double start, double length, const std::string& exceptId) {
            for(const auto& other : track->clips)
                if(other.id != exceptId && start < other.startBeat + other.durationBeats - 1e-6 && start + length > other.startBeat + 1e-6) return &other;
            return static_cast<const ofxOceanodeTimelineClip*>(nullptr);
        };
        if(name == "add_clip") {
            const double start = numberOf("start_beat"), length = numberOf("length_beats");
            if(start < 0.0 || length < 1.0 / 24.0 || length > 4096.0) return fail("A clip needs a start of 0 or more and a positive length.");
            if(!(error = run.checkRange(start, start + length)).empty()) return fail(error);
            if(track->clips.empty()) return fail("Track \"" + track->name + "\" has no clip to model a new one on. Ask the user to make its first clip.");
            const auto* source = &track->clips.front();
            const bool copy = !str("copy_from").empty();
            if(copy) {
                source = run.findClip(*track, str("copy_from"), 0.0, 0.0, error);
                if(source == nullptr) return fail(error);
            }
            if(const auto* other = overlaps(start, length, ""))
                return fail("It would overlap clip \"" + other->name + "\" (beats " + num(other->startBeat) + "-" + num(other->startBeat + other->durationBeats) + "). Nothing was changed.");
            const std::string sourceId = source->id, trackId = track->id;
            std::string newId;
            run.apply([&]() {
                newId = run.manager.duplicateClip(sequence, trackId, sourceId, trackId, start);
                auto* made = sequence.findClip(trackId, newId);
                if(made == nullptr) return;
                if(!str("name").empty()) made->name = ofxOceanodeTimelineSequence::makeUniqueClipName(*sequence.findTrack(trackId), str("name"));
                if(!copy) {
                    made->contentDurationBeats = length;
                    made->contentStretch = 1.0;
                    made->contentOffsetBeats = 0.0;
                    made->reversed = false;
                    made->repeatContent = true;
                    made->durationBeats = length;
                    for(auto& lane : made->lanes) {
                        lane.pianoNotes.clear();
                        for(auto& row : lane.drumRows) row.steps.clear();
                        for(auto& row : lane.multiGateRows) row.clear();
                        for(auto& row : lane.multiValueRows) row.clear();
                    }
                } else if(std::abs(made->durationBeats - length) > 1e-6) {
                    run.manager.setClipTiming(sequence, trackId, newId, start, length);
                }
            });
            track = sequence.findTrack(trackId);
            const auto* made = sequence.findClip(trackId, newId);
            if(made == nullptr) return fail("The timeline did not make the clip.");
            return "Added clip \"" + made->name + "\" on \"" + track->name + "\", beats " + num(made->startBeat) + "-" + num(made->startBeat + made->durationBeats) +
                   (copy ? " (a copy of \"" + str("copy_from") + "\")." : " (empty: write its notes or rows next).");
        }
        auto* clip = run.findClip(*track, str("clip"), 0.0, 0.0, error);
        if(clip == nullptr) return fail(error.empty() ? "Name the clip." : error);
        const std::string trackId = track->id, clipId = clip->id, clipName = clip->name;
        if(name == "remove_clip") {
            if(!(error = run.checkRange(clip->startBeat, clip->startBeat + clip->durationBeats)).empty()) return fail(error);
            run.apply([&]() { run.manager.removeClip(sequence, trackId, clipId); });
            return "Removed clip \"" + clipName + "\" from \"" + sequence.findTrack(trackId)->name + "\".";
        }
        const double start = numberOf("start_beat", clip->startBeat), length = numberOf("length_beats", clip->durationBeats);
        const double chance = numberOf("chance", clip->chance);
        if(start < 0.0 || length < 1.0 / 24.0 || chance < 0.0 || chance > 1.0) return fail("start_beat >= 0, length_beats > 0, chance 0..1.");
        if(!(error = run.checkRange(std::min(start, clip->startBeat), std::max(start + length, clip->startBeat + clip->durationBeats))).empty()) return fail(error);
        if(const auto* other = overlaps(start, length, clipId))
            return fail("It would overlap clip \"" + other->name + "\" (beats " + num(other->startBeat) + "-" + num(other->startBeat + other->durationBeats) + "). Nothing was changed.");
        const bool muted = has("muted") ? flagOf("muted") : clip->muted;
        run.apply([&]() {
            run.manager.setClipTiming(sequence, trackId, clipId, start, length);
            run.manager.setClipMuted(sequence, trackId, clipId, muted);
            run.manager.setClipChance(sequence, trackId, clipId, static_cast<float>(chance));
        });
        const auto* now = sequence.findClip(trackId, clipId);
        if(now == nullptr) return fail("The clip is gone.");
        return "Clip \"" + now->name + "\": beats " + num(now->startBeat) + "-" + num(now->startBeat + now->durationBeats) +
               (now->muted ? ", muted" : "") + ", chance " + shortNum(now->chance, 2) + ".";
    }

    if(name == "set_track_muted") {
        std::string error;
        auto* track = trackOf(error);
        if(track == nullptr) return fail(error);
        const std::string trackId = track->id;
        const bool muted = flagOf("muted");
        run.apply([&]() { run.manager.setTrackMuted(sequence, trackId, muted); });
        return "Track \"" + sequence.findTrack(trackId)->name + "\" is " + (muted ? "muted." : "not muted.");
    }

    if(name == "set_loop") {
        std::string error;
        if(!session.scope.wholeSong()) return fail("The loop is song-wide: outside this request's scope. Ask the user to clear the selection.");
        if(!(error = run.checkUntouched("play", "the loop or the play settings")).empty()) return fail(error);
        const double from = numberOf("from_beat"), to = numberOf("to_beat");
        if(from < 0.0 || to <= from) return fail("The loop needs from_beat >= 0 and to_beat after it.");
        const auto* current = run.manager.playSettings(context.ref);
        if(current == nullptr) return fail("No play settings.");
        auto settings = *current;
        settings.loopEnabled = flagOf("enabled");
        settings.loopStartBeat = from;
        settings.loopEndBeat = to;
        run.apply([&]() { run.manager.setPlaySettings(context.ref, settings); });
        return std::string("Loop ") + (settings.loopEnabled ? "on" : "off") + ", beats " + num(from) + "-" + num(to) + ".";
    }

    if(name == "set_tempo") {
        if(!session.scope.wholeSong()) return fail("The tempo is song-wide: outside this request's scope. Ask the user to clear the selection.");
        const double bpm = numberOf("bpm");
        if(bpm < 20.0 || bpm > 300.0) return fail("Tempo is 20 .. 300 BPM.");
        if(context.root == nullptr) return fail("No transport.");
        if(run.manager.isBpmAutomationEnabled()) return fail("The tempo is automated by the tempo lane: it is not set from here. Suggest the change to the user.");
        if(sequence.play.free) {
            auto settings = sequence.play;
            settings.bpm = static_cast<float>(bpm);
            run.apply([&]() { run.manager.setPlaySettings(context.ref, settings); });
            return "Tempo of this timeline (it runs free of the transport) is " + num(bpm, 2) + " BPM.";
        }
        // The transport's tempo: the global history (its own undo step).
        run.manager.beginGlobalEdit();
        context.root->setBpm(static_cast<float>(bpm));
        if(run.manager.endGlobalEdit()) recordedSteps().push_back(nullptr);
        ++session.changes;
        return "Tempo is " + num(bpm, 2) + " BPM (its own undo step).";
    }

    if(name == "undo_last_change") {
        if(session.steps <= 0 || session.stepSequence != &sequence) return fail("Nothing of this request to undo.");
        run.settleIfDue();
        EditSession now;
        now.baseline(run.manager, sequence);
        if(now.whole != session.whole && !session.settle) return fail("The user has edited the timeline since your last change: undoing now would take their edit too. Tell them; they can press Cmd+Z.");
        int undone = 0;
        for(int i = 0; i < session.steps; ++i) if(run.manager.undoTimelineEdit(sequence)) ++undone;
        if(undone == 0) return fail("The timeline had nothing to undo.");
        session.steps = 0;
        run.manager.invalidateSchedule();
        ++contentSerial();
        session.stepRecorded = false;
        session.baseline(run.manager, sequence);
        return "Undone: the timeline is as it was before this request's changes. (" + str("reason") + ")";
    }
    return fail("Unknown tool " + name + ".");
}

}  // namespace ofxOceanodeTimelineAssistant
