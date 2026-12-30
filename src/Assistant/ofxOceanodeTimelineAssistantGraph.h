//
//  ofxOceanodeTimelineAssistantGraph.h
//  ofxOceanodeTimeline
//
//  The composition assistant's graph tools (phase 3, second part,
//  docs/assistant.md): add_instrument (a new track playing a new instrument
//  into its own mixer strip), add_effect / remove_effect (a track's chain),
//  add_return (an aux return of the mixer), set_mute_track and set_fx_track
//  (the Mute and FX track types, made or updated, with their gaps and blocks),
//  place_audio (a sound file as a clip of a Wave track, a new one with its own
//  node and strip, or one there is).
//
//  Nothing is patched by hand: every node goes through the paths the timeline
//  already has for its "+ Track" menu and track graph (requestChannel,
//  requestInsertEffect, createMuteTrack, createFxTrack...), which build,
//  wire and record their own undo steps. Those run at the root's next update,
//  so these tools finish a frame or more later: they hand the agent loop a
//  poll (Defer) that watches for the result and gives up after a few seconds.
//
//  Header only.
//

#pragma once

#include "ofxOceanodeTimelineAssistantSound.h"
#include "Timeline/ofxOceanodeTimelineAudioConvert.h"
#include <chrono>
#include <memory>

namespace ofxOceanodeTimelineAssistant {

// A result that comes later: asked every frame until it returns true.
using Poll = std::function<bool(std::string& text, bool& isError)>;
using Defer = std::function<void(Poll)>;

inline bool isGraphTool(const std::string& name) {
    return name == "add_instrument" || name == "add_effect" || name == "remove_effect" || name == "add_return" || name == "adopt_as_track" || name == "wrap_track" ||
           name == "set_mute_track" || name == "set_fx_track" || name == "place_audio";
}

inline nlohmann::json graphToolDefinitions() {
    using Json = nlohmann::json;
    auto tool = [](const std::string& name, const std::string& description, Json properties) {
        Json required = Json::array();
        for(auto it = properties.begin(); it != properties.end(); ++it) required.push_back(it.key());
        return Json{{"name", name}, {"description", description}, {"strict", true}, {"eager_input_streaming", true},
                    {"input_schema", {{"type", "object"}, {"properties", properties}, {"required", required}, {"additionalProperties", false}}}};
    };
    auto described = [](Json type, const std::string& description) { type["description"] = description; return type; };
    const Json text = {{"type", "string"}};
    Json tools = Json::array();
    tools.push_back(tool("add_instrument",
        "Add a track that plays a new instrument into its own mixer strip (what \"+ Track > Instrument\" does). Choose the kind "
        "from list_library(\"instruments\", ...). The track comes with an empty clip: write its notes (or drum rows) next, and set "
        "its sound with set_controls. Takes a moment (the instrument is built and wired).",
        {{"kind", described(text, "An instrument as list_library lists it (\"AnalogBox\", \"SampleBox\", \"TB303\")")},
         {"name", described(text, "The track's name (\"Sub\", \"Pad\")")}}));
    tools.push_back(tool("add_effect",
        "Add an effect at the end of a track's chain, before its mixer strip. Choose the kind from list_library(\"effects\", ...). "
        "Set it with set_controls on the node the result names.",
        {{"track", described(text, "Track name, id or 1-based position")},
         {"kind", described(text, "An effect as list_library lists it (\"Filter4Pole\")")}}));
    tools.push_back(tool("remove_effect", "Remove an effect from a track's chain (its neighbours are wired together).",
        {{"track", described(text, "Track name, id or 1-based position")},
         {"node", described(text, "The effect's node as get_node names it (\"SC_Filter4Pole_1\")")}}));
    tools.push_back(tool("add_return",
        "Add an aux return to the mixer: a shared reverb, on and fully wet. Send tracks to it with set_mixer (\"send <name>=-12\") "
        "and shape it with set_mixer on \"return <name>\".",
        {{"name", described(text, "The return's name (\"Hall\")")}}));
    tools.push_back(tool("adopt_as_track",
        "Turn a hand-patched instrument into a timeline track (what \"Add to Timeline as Channel\" does): it gets a track that plays it "
        "and, when its sound reaches no mixer strip yet, a strip of its own. With an empty node: lists the instruments in the patch "
        "that are not tracks yet. Part of converting a hand-patched project to the track conventions.",
        {{"node", described(text, "A node as get_node names it, or \"\" to list the candidates")}}));
    tools.push_back(tool("wrap_track",
        "Give an adopted track the shape of a track made here: its instrument and effects go into a macro of their own (named after the track), "
        "and a pitched instrument gets a Timeline Piano Roll node beside the macro that feeds it through Pitch, Gate and Velocity pins (a kit "
        "keeps playing from its Drum Grid as it is). The track plays as before. The last step of converting a hand-patched sound; needs the "
        "sound on a Mixer Pro strip in the same canvas.",
        {{"track", described(text, "Track name, id or 1-based position")}}));
    tools.push_back(tool("set_mute_track",
        "Make or update a Mute track: gaps of silence on its target tracks, on the grid (returns keep ringing through them). "
        "A track of this name is updated; otherwise it is made. The gaps given replace the ones it had.",
        {{"name", described(text, "The Mute track's name (\"Mute\")")},
         {"targets", described(text, "\"all\", \"all except Solo, Swells\" or \"only Drums, Bass\" (track names)")},
         {"gaps", described(text, "Silences as beat ranges separated by ';': \"7.75-8; 15.5-16; 31-32\". \"\" for none")}}));
    tools.push_back(tool("set_fx_track",
        "Make or update an FX track: its target tracks play through one of its effects during each block, and dry outside them. "
        "A track of this name is updated; otherwise it is made. Effects named here that it lacks are added (kinds from "
        "list_library(\"effects\", ...)); the blocks given replace the ones it had. The user sets each effect's per-block values in the FX track's window.",
        {{"name", described(text, "The FX track's name (\"FX\")")},
         {"targets", described(text, "\"all\", \"all except Kick\" or \"only Drums, Stabs\" (track names)")},
         {"effects", described(text, "Effect kinds separated by ';' (\"BeatRepeat Pro; Filter4Pole\"); \"\" to add none")},
         {"blocks", described(text, "Blocks as beat ranges separated by ';': \"14-16; 30-32\". \"\" for none")}}));
    tools.push_back(tool("place_audio",
        "Put a sound file on the timeline as a clip of a Wave track (audio that plays as recorded: loops, vocals, field recordings, "
        "textures, a render). WAV plays as it is; AIFF, MP3, M4A, FLAC and CAF are converted to WAV first (a moment). With track \"\" a new Wave track is made, with its own mixer strip; otherwise the clip goes on that Wave "
        "track. The clip plays the file once at its own speed, or loops it over length_beats, or fits one pass of the file into "
        "fit_beats (a loop at another tempo: a 4-bar loop fits into 16 beats). One undo step with the request.",
        {{"track", described(text, "A Wave track's name, id or position; \"\" for a new one")},
         {"name", described(text, "The new track's name (\"Rain\", \"Vocal chop\"); \"\" for the file's name. Ignored for a track there is")},
         {"file", described(text, "A file as list_library lists it, or an absolute path (as get_sound returns it)")},
         {"beat", described(Json{{"type", "number"}}, "Where the clip starts, in beats from the song's start (bar n starts at (n-1) x beats per bar)")},
         {"length_beats", described(Json{{"type", "number"}}, "The clip's length in beats, the file repeating to fill it; 0 for one pass")},
         {"fit_beats", described(Json{{"type", "number"}}, "How many beats one pass of the file lasts (it plays faster or slower); 0 for its own speed")},
         {"keep_pitch", described(Json{{"type", "boolean"}}, "With fit_beats: stretch in time and keep the pitch (true), or tape speed, the pitch following (false)")},
         {"gain_db", described(Json{{"type", "number"}}, "The clip's gain in dB (0 as recorded, -6 half as loud)")}}));
    return tools;
}

// "7.75-8; 15.5-16" as regions in a clip's source beats. False with `error`.
inline bool parseRanges(const std::string& text, std::vector<ofxOceanodeTimelineGateRegion>& out, double& last, std::string& error) {
    for(const auto& entry : splitTrimmed(text, ';')) {
        const auto dash = entry.find('-', 1);
        double from = 0.0, to = 0.0;
        if(dash == std::string::npos || !parseNumber(splitTrimmed(entry.substr(0, dash), '\n').front(), from) ||
           splitTrimmed(entry.substr(dash + 1), '\n').empty() || !parseNumber(splitTrimmed(entry.substr(dash + 1), '\n').front(), to) || from < 0.0 || to <= from) {
            error = "Unreadable range \"" + entry + "\": write beats as \"from-to\", e.g. \"15.5-16\".";
            return false;
        }
        ofxOceanodeTimelineGateRegion region;
        region.startBeat = from;
        region.durationBeats = to - from;
        out.push_back(region);
        last = std::max(last, to);
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.startBeat < b.startBeat; });
    return true;
}

// "all" / "all except A, B" / "only A, B" into the rule. False with `error`.
inline bool parseTargets(const ofxOceanodeTimelineSequence& sequence, const std::string& text, bool& all, std::vector<std::string>& ids, std::string& error) {
    std::string t = lowerCopy(text);
    std::string names;
    if(t == "all" || t.empty()) { all = true; return true; }
    if(t.rfind("all except", 0) == 0) { all = true; names = text.substr(10); }
    else if(t.rfind("only", 0) == 0) { all = false; names = text.substr(4); }
    else { error = "Targets are \"all\", \"all except A, B\" or \"only A, B\"."; return false; }
    for(const auto& name : splitTrimmed(names, ',')) {
        const auto* track = findTrack(sequence, name);
        if(track == nullptr) { error = "No track \"" + name + "\" to target."; return false; }
        ids.push_back(track->id);
    }
    return true;
}

// An audio model by its label or registry name; several matches or none: `error` lists candidates.
inline bool findModel(const LiveContext& context, const std::string& kind, bool effect, ofxOceanodeTimelineAudioModel& out, std::string& error) {
    auto* audio = ofxOceanodeTimelineAudioGraph::provider();
    if(audio == nullptr || context.root == nullptr) { error = "No audio engine in this build."; return false; }
    const auto wanted = lowerCopy(kind);
    std::vector<ofxOceanodeTimelineAudioModel> exact, partial;
    for(const auto& model : audio->audioModels(*context.root)) {
        if((model.role == ofxOceanodeTimelineAudioModel::Role::Effect) != effect) continue;
        const auto label = lowerCopy(model.label), name = lowerCopy(model.name);
        if(label == wanted || name == wanted) exact.push_back(model);
        else if(!wanted.empty() && (label.find(wanted) != std::string::npos || name.find(wanted) != std::string::npos)) partial.push_back(model);
    }
    if(exact.size() >= 1) { out = exact.front(); return true; }
    if(partial.size() == 1) { out = partial.front(); return true; }
    error = std::string("No ") + (effect ? "effect" : "instrument") + " \"" + kind + "\".";
    if(!partial.empty()) {
        error += " Did you mean:";
        for(size_t i = 0; i < partial.size() && i < 12; ++i) error += " " + partial[i].label + ";";
    } else error += std::string(" Search with list_library(\"") + (effect ? "effects" : "instruments") + "\", ...).";
    return false;
}

inline std::string chainText(const LiveContext& context, const ofxOceanodeTimelineTrack& track) {
    const auto text = context.trackInstrument(track);
    return text.empty() ? track.channelSource : text;
}

// How long a poll waits (frames at the panel's update rate) before giving up.
constexpr int kGraphWaitFrames = 480;
// The same in seconds: a first SynthDef compile can take that long, and a
// retry after giving up too early would make the track twice.
constexpr double kGraphWaitSeconds = 30.0;

inline std::string runGraphTool(const std::string& name, const nlohmann::json& input, const LiveContext& context, EditSession& edits,
                                SoundSession& sound, const Defer& defer, bool& isError) {
    isError = false;
    auto fail = [&](const std::string& why) { isError = true; return why; };
    auto str = [&](const char* key) { return input.is_object() && input.contains(key) && input[key].is_string() ? input[key].get<std::string>() : std::string(); };
    if(!edits.enabled) return fail("Edits are switched off in the panel (\"Allow edits\"). Describe the change as text instead.");
    if(context.manager == nullptr) return fail("No timeline.");
    if(ofxOceanodeTimelineManager::isEditLocked()) return fail("The timeline is locked (its padlock). Ask the user to unlock it.");
    auto* sequence = context.manager->findTimeline(context.ref);
    if(sequence == nullptr) return fail("No timeline is open. Make one with create_timeline, then go on.");
    if(!edits.scope.wholeSong() && (name == "add_instrument" || name == "adopt_as_track" || name == "add_return" || name == "set_mute_track" || name == "set_fx_track" ||
                                    (name == "place_audio" && str("track").empty())))
        return fail("This adds to the whole song: outside this request's scope (the user has a selection). Tell the user and ask them to clear it.");
    auto* manager = context.manager;
    const auto ref = context.ref;
    auto* audio = ofxOceanodeTimelineAudioGraph::provider();
    if(name == "add_instrument") {
        ofxOceanodeTimelineAudioModel model;
        std::string error;
        if(!findModel(context, str("kind"), false, model, error)) return fail(error);
        const auto trackName = str("name").empty() ? model.label : str("name");
        std::set<std::string> before;
        for(const auto& track : sequence->tracks) before.insert(track.id);
        ofColor color;
        color.setHsb(static_cast<float>((before.size() * 47) % 255), 150, 225);
        manager->requestChannel(ref, model.name, trackName, color, 0.0);
        const auto began = std::chrono::steady_clock::now();
        const LiveContext later = context;
        const std::string label = model.label;
        defer([=, &edits](std::string& text, bool& failed) {
            auto* seq = manager->findTimeline(ref);
            if(seq == nullptr) { failed = true; text = "The timeline is gone."; return true; }
            for(const auto& track : seq->tracks) {
                if(before.count(track.id) || !track.isChannelTrack()) continue;
                // Made: the session follows on from the timeline's own step.
                edits.baseline(*manager, *seq);
                // (The timeline recorded this itself, with its patch part: a step of
                // the request's, into which later edits do not fold.)
                edits.stepRecorded = false;
                ++edits.steps;
                edits.stepSequence = seq;
                ++contentSerial();
                ++edits.changes;
                text = "Added track \"" + track.name + "\" {" + track.id + "} playing " + chainText(later, track) + ".";
                if(!track.clips.empty())
                    text += " Its first clip \"" + track.clips.front().name + "\" is beats " + num(track.clips.front().startBeat) + "-" +
                            num(track.clips.front().startBeat + track.clips.front().durationBeats) + ", empty: write its notes or rows next.";
                text += " A new instrument starts on its default sound: read it with get_node and set it.";
                return true;
            }
            if(std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count() < kGraphWaitSeconds) return false;
            failed = true;
            text = "No new track appeared for " + label + " (the app may show why in a dialog: a missing SynthDef, a first compile still running). Read the state before trying again.";
            return true;
        });
        return "";
    }

    if(name == "add_effect" || name == "remove_effect") {
        if(audio == nullptr) return fail("No audio engine in this build.");
        const auto* track = findTrack(*sequence, str("track"));
        if(track == nullptr) return fail("No track \"" + str("track") + "\".");
        if(!edits.scope.trackIds.empty() && !edits.scope.trackIds.count(track->id))
            return fail("Track \"" + track->name + "\" is outside this request's scope. Tell the user and ask them to select it or clear the selection.");
        auto* node = manager->channelNode(*track);
        if(node == nullptr) return fail("\"" + track->name + "\" is not an instrument track.");
        auto* source = audio->soundSource(*node);
        if(source == nullptr) source = node;
        if(!audio->channelPathPlain(*source)) return fail("\"" + track->name + "\" is patched by hand (its path splits or merges): its chain is not edited from here.");
        const auto chain = audio->channelChain(*source);
        if(chain.empty()) return fail("\"" + track->name + "\" has no chain.");
        const size_t length = chain.size();
        const std::string trackId = track->id;
        std::string what;
        if(name == "add_effect") {
            ofxOceanodeTimelineAudioModel model;
            std::string error;
            if(!findModel(context, str("kind"), true, model, error)) return fail(error);
            manager->requestInsertEffect(*chain.back(), model.name);
            what = model.label;
        } else {
            ofxOceanodeNodeModel* effect = nullptr;
            const auto wanted = lowerCopy(str("node"));
            for(size_t i = 1; i < chain.size(); ++i)
                if(lowerCopy(chain[i]->getParameterGroup().getName()) == wanted || lowerCopy(chain[i]->nodeName()) == wanted) effect = chain[i];
            if(effect == nullptr) {
                std::string names;
                for(size_t i = 1; i < chain.size(); ++i) names += " " + chain[i]->getParameterGroup().getName() + ";";
                return fail("No effect \"" + str("node") + "\" in the chain of \"" + track->name + "\"." + (names.empty() ? " It has no effects." : " Its effects:" + names));
            }
            what = effect->getParameterGroup().getName();
            manager->requestRemoveEffect(*effect);
        }
        const bool adding = name == "add_effect";
        const auto began = std::chrono::steady_clock::now();
        const LiveContext later = context;
        defer([=, &edits](std::string& text, bool& failed) {
            auto* seq = manager->findTimeline(ref);
            const auto* laterTrack = seq != nullptr ? seq->findTrack(trackId) : nullptr;
            auto* provider = ofxOceanodeTimelineAudioGraph::provider();
            auto* laterNode = laterTrack != nullptr ? manager->channelNode(*laterTrack) : nullptr;
            if(laterNode == nullptr || provider == nullptr) { failed = true; text = "The track is gone."; return true; }
            manager->forgetChannelMemo();
            auto* laterSource = provider->soundSource(*laterNode);
            const auto now = provider->channelChain(laterSource != nullptr ? *laterSource : *laterNode);
            if(adding ? now.size() > length : now.size() < length) {
                edits.baseline(*manager, *seq);
                ++edits.changes;
                text = (adding ? "Added " + what + " to \"" : "Removed " + what + " from \"") + laterTrack->name + "\". Its chain: ";
                for(size_t i = 0; i < now.size(); ++i) text += (i ? " -> " : "") + now[i]->getParameterGroup().getName();
                if(adding && !now.empty()) text += ". Set it with set_controls on \"" + now.back()->getParameterGroup().getName() + "\".";
                text += " (Its own undo step: Cmd+Z in the canvas or timeline.)";
                return true;
            }
            if(std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count() < kGraphWaitSeconds) return false;
            failed = true;
            text = std::string("The chain did not change (the app may show why). Read get_node(\"") + laterTrack->name + "\") before trying again.";
            return true;
        });
        return "";
    }

    if(name == "wrap_track") {
        const auto* found = findTrack(*sequence, str("track"));
        if(found == nullptr) return fail("No track \"" + str("track") + "\".");
        const std::string trackId = found->id, trackName = found->name;
        if(!found->isChannelTrack() || manager->channelNode(*found) == nullptr)
            return fail("\"" + trackName + "\" plays no graph of its own (a track with an instrument on a mixer strip does).");
        if(audio == nullptr) return fail("No audio engine in this build.");
        // Whether the timeline plays the instrument directly (its notes' target sits in the track's macro, or there is no macro yet).
        auto* root = context.root;
        auto direct = [manager, root](const ofxOceanodeTimelineSequence& seq, const ofxOceanodeTimelineTrack& track, bool& wrapped) {
            auto* macro = manager->trackMacro(track);
            wrapped = macro != nullptr;
            if(track.noteGroups.empty() || root == nullptr) return false;
            // (The node the notes go to: the instrument itself, or a notes node beside its macro.)
            ofxOceanodeNodeModel* played = nullptr;
            for(const auto& binding : track.bindings)
                if(binding.id == track.noteGroups.front().gateBindingId && !binding.parameterPath.empty())
                    if(auto* gate = root->findTimelineParameter(binding.parameterPath)) played = gate->getNodeModel();
            if(played == nullptr) return false;
            return macro == nullptr ? played == manager->channelNode(track) : played->getHostContainer() == macro->getContainer().get();
        };
        bool wrappedBefore = false;
        const bool directBefore = direct(*sequence, *found, wrappedBefore);
        if(wrappedBefore && !directBefore) return "\"" + trackName + "\" already has that shape: " + chainText(context, *found) + ". Nothing changed.";
        manager->requestWrapTrack(ref, trackId);
        const auto began = std::chrono::steady_clock::now();
        const LiveContext later = context;
        auto frames = std::make_shared<int>(0);
        defer([=, &edits](std::string& text, bool& failed) {
            auto* seq = manager->findTimeline(ref);
            const auto* track = seq == nullptr ? nullptr : seq->findTrack(trackId);
            if(track == nullptr) { failed = true; text = "The track is gone."; return true; }
            std::string error;
            if(manager->consumeChannelError(error)) { failed = true; text = error; return true; }
            if(++*frames < 3) return false;   // (the request is served in the timeline's next update)
            bool wrapped = false;
            const bool stillDirect = direct(*seq, *track, wrapped);
            if(wrapped) {
                edits.baseline(*manager, *seq);
                edits.stepRecorded = false;   // (recorded by the timeline itself, with its patch part)
                ++edits.steps;
                edits.stepSequence = seq;
                ++contentSerial();
                ++edits.changes;
                text = "\"" + track->name + "\" is in a macro of its own now" +
                       (track->noteGroups.empty() ? "" : stillDirect ? " (the timeline still plays its instrument directly: a kit, or an instrument that takes no notes node)"
                                                                     : ", fed by a Timeline Piano Roll node through Pitch, Gate and Velocity pins") +
                       ": " + chainText(later, *track) + ". It plays as before.";
                return true;
            }
            if(std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count() < kGraphWaitSeconds) return false;
            failed = true;
            text = "Its macro did not appear (the app may show why). Read the state before trying again.";
            return true;
        });
        return "";
    }

    if(name == "adopt_as_track") {
        // The instruments of the patch that no track plays yet.
        std::set<const ofxOceanodeNodeModel*> played;
        for(const auto& track : sequence->tracks)
            if(auto* node = manager->channelNode(track)) {
                played.insert(node);
                if(audio != nullptr) played.insert(audio->soundSource(*node));
            }
        struct Candidate { ofxOceanodeNodeModel* node; std::string path; bool reaches; };
        std::vector<Candidate> candidates;
        // (Sounds on a strip that take no notes: they play themselves. Not for a track with clips.)
        std::vector<std::pair<std::string, ofxOceanodeNodeModel*>> selfPlayed;
        context.forEachNode([&](const std::string& path, ofxOceanodeNodeModel& model) {
            if(played.count(&model)) return;
            const bool reaches = manager->canAdoptChannel(model);
            ofxOceanodeTimelineInstrument takesNotes;
            if(!model.getTimelineInstrument(takesNotes)) {
                if(reaches) selfPlayed.push_back({path, &model});
                return;
            }
            if(reaches || manager->canRouteChannel(model)) candidates.push_back({&model, path, reaches});
        });
        const auto wanted = str("node");
        if(wanted.empty()) {
            std::string selfText;
            size_t shown = 0;
            for(const auto& [path, model] : selfPlayed) {
                if(shown++ >= 12) { selfText += "  ... and " + std::to_string(selfPlayed.size() - 12) + " more\n"; break; }
                selfText += "  " + (path.empty() ? std::string() : path + "::") + model->getParameterGroup().getName() + " (" + model->nodeName() + ")\n";
            }
            if(!selfText.empty()) selfText = "ON A MIXER STRIP BUT TAKING NO NOTES (sounds that play themselves, and effects on the way: add_generator_track for a sound, not adopt_as_track):\n" + selfText;
            if(candidates.empty()) return "Every instrument in the patch is already a track (or none can be adopted: an instrument needs a gate or pitch input and an audio output).\n" + selfText;
            std::string out = "INSTRUMENTS THAT ARE NOT TRACKS YET (" + std::to_string(candidates.size()) + "):\n";
            for(const auto& c : candidates)
                out += "  " + (c.path.empty() ? std::string() : c.path + "::") + c.node->getParameterGroup().getName() + " (" + c.node->nodeName() + ")" +
                       (c.reaches ? ": already plays into a mixer strip" : ": reaches no mixer yet, a strip will be made") + "\n";
            return out + selfText;
        }
        std::string canvas, label = wanted;
        const auto sep = wanted.find("::");
        if(sep != std::string::npos) { canvas = wanted.substr(0, sep); label = wanted.substr(sep + 2); }
        const Candidate* chosen = nullptr;
        for(const auto& c : candidates)
            if(lowerCopy(c.node->getParameterGroup().getName()) == lowerCopy(label) && (canvas.empty() || lowerCopy(c.path) == lowerCopy(canvas))) chosen = &c;
        if(chosen == nullptr) {
            // A sound that plays itself (a step sequencer Box, an effect chain's end): the timeline cannot give it notes.
            for(const auto& [path, model] : selfPlayed)
                if(lowerCopy(model->getParameterGroup().getName()) == lowerCopy(label) && (canvas.empty() || lowerCopy(path) == lowerCopy(canvas)))
                    return fail("\"" + wanted + "\" takes no notes from the timeline: it plays itself, so a track with clips cannot play it. "
                                "add_generator_track gives it a track with no notes (mixed, muted and arranged from the timeline, its own sequencer still playing). "
                                "A Rhythm Box's pattern you write directly with set_step_pattern (get_node shows its tracks); other self-playing Boxes keep their own.");
            return fail("\"" + wanted + "\" is not an instrument waiting to become a track. Call adopt_as_track with an empty node to list them.");
        }
        // Cables into its gate or pitch: something in the canvas plays it, and a
        // track's notes would fight that (both write the same inputs).
        {
            ofxOceanodeTimelineInstrument instrument;
            std::string fed;
            if(chosen->node->getTimelineInstrument(instrument))
                for(auto* input : {instrument.gate, instrument.pitch})
                    if(input != nullptr && input->hasInConnection()) fed += (fed.empty() ? "" : " and ") + input->getName();
            if(!fed.empty())
                return fail("Something in the canvas is cabled into its " + fed + " and plays it: a track with notes would fight that. Either keep the generator "
                            "(add_generator_track: a track with no notes), or write the notes into a clip and remove those cables first (remove_cable), then adopt.");
        }
        std::set<std::string> before;
        for(const auto& track : sequence->tracks) before.insert(track.id);
        manager->requestAdoptChannel(ref, *chosen->node, !chosen->reaches);
        const auto began = std::chrono::steady_clock::now();
        const LiveContext later = context;
        defer([=, &edits](std::string& text, bool& failed) {
            auto* seq = manager->findTimeline(ref);
            if(seq == nullptr) { failed = true; text = "The timeline is gone."; return true; }
            for(const auto& track : seq->tracks) {
                if(before.count(track.id) || !track.isChannelTrack()) continue;
                edits.baseline(*manager, *seq);
                // (The timeline recorded this itself, with its patch part: a step of
                // the request's, into which later edits do not fold.)
                edits.stepRecorded = false;
                ++edits.steps;
                edits.stepSequence = seq;
                ++contentSerial();
                ++edits.changes;
                text = "Adopted: track \"" + track.name + "\" {" + track.id + "} now plays " + chainText(later, track) +
                       ". Its clip is empty: what played it before (a sequencer in the canvas) still does; notes are not read from it yet.";
                return true;
            }
            // Why the timeline refused it, when it says.
            std::string why;
            if(manager->consumeChannelError(why)) { failed = true; text = "No track was made: " + why; return true; }
            if(std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count() < kGraphWaitSeconds) return false;
            failed = true;
            text = "No track appeared (the app may show why). Read the state before trying again.";
            return true;
        });
        return "";
    }

    if(name == "add_return") {
        if(audio == nullptr || context.root == nullptr) return fail("No audio engine in this build.");
        // The timeline's own "+ Track > Return": the return on the Song's mixer and the track that shows it, one undo step.
        std::set<std::string> before;
        for(const auto& track : sequence->tracks) before.insert(track.id);
        manager->requestMixerTrack(ref, "return");
        const auto began = std::chrono::steady_clock::now();
        const std::string wantedName = str("name");
        defer([=, &edits](std::string& text, bool& failed) {
            auto* seq = manager->findTimeline(ref);
            if(seq == nullptr) { failed = true; text = "The timeline is gone."; return true; }
            for(auto& track : seq->tracks) {
                if(before.count(track.id) || !track.isMixerTrack()) continue;
                edits.baseline(*manager, *seq);
                edits.stepRecorded = false;
                ++edits.steps;
                edits.stepSequence = seq;
                ++contentSerial();
                ++edits.changes;
                text = "Added return \"" + track.name + "\" {" + track.id + "}: a reverb, on and fully wet, with its own track." +
                       (wantedName.empty() || lowerCopy(wantedName) == lowerCopy(track.name) ? std::string() : " (The app named it; the user can rename the track to \"" + wantedName + "\".)") +
                       " Send to it with set_mixer (\"send " + track.name + "=-12\") and shape it with set_mixer on \"return " + track.name + "\".";
                return true;
            }
            if(std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count() < kGraphWaitSeconds) return false;
            failed = true;
            text = "No return appeared (the mixer may have its maximum, or the app shows why).";
            return true;
        });
        return "";
    }

    if(name == "set_mute_track" || name == "set_fx_track") {
        const bool fx = name == "set_fx_track";
        std::string error;
        bool all = true;
        std::vector<std::string> ids;
        if(!parseTargets(*sequence, str("targets"), all, ids, error)) return fail(error + " Nothing was changed.");
        std::vector<ofxOceanodeTimelineGateRegion> regions;
        double last = 0.0;
        if(!parseRanges(str(fx ? "blocks" : "gaps"), regions, last, error)) return fail(error + " Nothing was changed.");
        std::vector<ofxOceanodeTimelineAudioModel> models;
        if(fx)
            for(const auto& kind : splitTrimmed(str("effects"), ';')) {
                ofxOceanodeTimelineAudioModel model;
                if(!findModel(context, kind, true, model, error)) return fail(error + " Nothing was changed.");
                models.push_back(model);
            }
        const std::string trackName = str("name").empty() ? (fx ? "FX" : "Mute") : str("name");
        // An existing track of that name and kind, or a new one.
        std::string trackId;
        for(const auto& track : sequence->tracks)
            if(lowerCopy(track.name) == lowerCopy(trackName)) {
                if(fx ? !track.isFxTrack : !track.isMuteTrack) return fail("\"" + track.name + "\" is a " + trackKind(track) + ": choose another name. Nothing was changed.");
                trackId = track.id;
            }
        for(const auto& id : ids) {
            const auto* candidate = sequence->findTrack(id);
            const bool ok = candidate != nullptr && (fx ? ofxOceanodeTimelineManager::fxTrackTargetable(*candidate) : ofxOceanodeTimelineManager::muteTrackTargetable(*candidate));
            if(!ok) return fail("\"" + (candidate != nullptr ? candidate->name : id) + "\" cannot be a target (targets are instrument tracks and groups). Nothing was changed.");
        }
        const bool made = trackId.empty();
        const SongInfo info = context.songInfo();
        const double end = std::max(songEnd(*sequence, info), last);
        EditRun run{context, edits, *manager, *sequence, info};
        if(!made && !(error = run.checkUntouched(trackId, "the track \"" + trackName + "\"")).empty()) return fail(error);
        run.apply([&]() {
            if(made) trackId = fx ? manager->createFxTrack(*sequence, trackName) : manager->createMuteTrack(*sequence, trackName);
            if(trackId.empty()) return;
            // The rule: all (except the listed), or only the listed.
            if(fx) manager->setFxTrackAll(*sequence, trackId, true); else manager->setMuteTrackAll(*sequence, trackId, true);
            auto* track = sequence->findTrack(trackId);
            if(track == nullptr) return;
            (fx ? track->fxTracks : track->muteTracks).clear();
            (fx ? track->fxAll : track->muteAll) = all;
            (fx ? track->fxTracks : track->muteTracks) = ids;
            // One clip over the song holding the regions.
            if(track->clips.empty()) manager->createClip(*sequence, trackId, trackName, 0.0, end);
            track = sequence->findTrack(trackId);
            if(track == nullptr || track->clips.empty()) return;
            auto& clip = track->clips.front();
            if(clip.startBeat + clip.durationBeats < end - 1e-6 && std::abs(ofxOceanodeTimelineClipTime::effectiveStretch(clip) - 1.0) < 1e-6) {
                clip.durationBeats = end - clip.startBeat;
                clip.contentDurationBeats = std::max(clip.contentDurationBeats, clip.durationBeats);
            }
            for(auto& lane : clip.lanes) {
                if(lane.type != LaneType::MultiGate) continue;
                lane.multiGateRows.resize(std::max<size_t>(1, lane.multiGateRows.size()));
                auto& row = lane.multiGateRows.front();
                row.clear();
                for(auto region : regions) { region.startBeat -= clip.startBeat; if(region.startBeat >= -1e-9) row.push_back(region); }
                break;
            }
        });
        const auto* track = sequence->findTrack(trackId);
        if(track == nullptr) return fail("The timeline did not make the track.");
        // Effects the FX track lacks: made at the next update.
        std::vector<std::string> wanted;
        if(fx)
            for(const auto& model : models) {
                const bool present = std::any_of(track->fxEffects.begin(), track->fxEffects.end(), [&](const auto& e) { return e.model == model.name; });
                if(present) continue;
                manager->requestFxEffect(*sequence, trackId, model.name, model.label);
                wanted.push_back(model.label);
            }
        std::ostringstream out;
        describeTrack(out, *sequence, *track, info, context.hooks(), 0.0, end, true);
        const std::string head = std::string(made ? "Made" : "Updated") + (fx ? " FX track" : " Mute track") + ":\n";
        if(wanted.empty()) return head + out.str();
        const size_t have = track->fxEffects.size(), need = have + wanted.size();
        const auto began = std::chrono::steady_clock::now();
        const LiveContext later = context;
        defer([=, &edits](std::string& text, bool& failed) {
            auto* seq = manager->findTimeline(ref);
            const auto* laterTrack = seq != nullptr ? seq->findTrack(trackId) : nullptr;
            if(laterTrack == nullptr) { failed = true; text = "The FX track is gone."; return true; }
            if(laterTrack->fxEffects.size() < need && std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count() < kGraphWaitSeconds) return false;
            edits.baseline(*manager, *seq);
            ++contentSerial();
            std::ostringstream now;
            describeTrack(now, *seq, *laterTrack, later.songInfo(), later.hooks(), 0.0, songEnd(*seq, later.songInfo()), true);
            text = head + now.str();
            if(laterTrack->fxEffects.size() < need)
                text += "Not every effect was made (" + std::to_string(laterTrack->fxEffects.size() - have) + " of " + std::to_string(wanted.size()) +
                        "): the app may show why. The mixer may be out of FX outputs.\n";
            else text += "Each effect's per-block values are set by the user in the FX track's window.\n";
            return true;
        });
        return "";
    }
    if(name == "place_audio") {
        auto number = [&](const char* key) { return input.contains(key) && input[key].is_number() ? input[key].get<double>() : 0.0; };
        std::string path = str("file"), error;
        if(path.empty()) return fail("Give a file: as list_library lists it, or the path get_sound returned.");
        if(!resolveSampleFile(context, path, error)) return fail(error);
        if(!ofxOceanodeTimelineAudioConvert::isWav(path)) {
            // Wave tracks read WAV: an AIFF, MP3, FLAC... is made WAV first (cached), then placed.
            if(!ofxOceanodeTimelineAudioConvert::convertible(path))
                return fail("Wave tracks play WAV files, and " + std::filesystem::path(path).filename().string() +
                            " is not one this machine can convert (AIFF, MP3, M4A, FLAC, CAF are). Choose another file.");
            auto job = ofxOceanodeTimelineAudioConvert::start(path);
            auto converted = input;
            const LiveContext later = context;
            const auto began = std::chrono::steady_clock::now();
            auto inner = std::make_shared<Poll>();
            defer([=, &edits, &sound](std::string& text, bool& failed) mutable {
                if(*inner) return (*inner)(text, failed);   // placed: waiting for its strip
                if(!job->done.load(std::memory_order_acquire)) {
                    if(std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count() < 120.0) return false;
                    failed = true;
                    text = "Converting " + std::filesystem::path(path).filename().string() + " to WAV took too long. Nothing was changed.";
                    return true;
                }
                if(!job->error.empty()) { failed = true; text = job->error + " Nothing was changed."; return true; }
                converted["file"] = job->path;
                const Defer chain = [inner](Poll poll) { *inner = std::move(poll); };
                text = runGraphTool("place_audio", converted, later, edits, sound, chain, failed);
                if(!failed) text = "(" + std::filesystem::path(path).filename().string() + " converted to WAV: " + job->path + ")\n" + text;
                if(*inner) return false;
                return true;
            });
            return "";
        }
        const double start = number("beat"), length = number("length_beats"), fit = number("fit_beats"), gainDb = number("gain_db");
        if(start < 0.0) return fail("beat counts from 0 at the song's start.");
        if(length < 0.0 || fit < 0.0) return fail("length_beats and fit_beats are 0 or more.");
        if(gainDb > 24.0) return fail("gain_db above +24 dB is refused: lower it, or raise the strip instead.");
        const bool keepPitch = input.contains("keep_pitch") && input["keep_pitch"].is_boolean() && input["keep_pitch"].get<bool>();
        const SongInfo info = context.songInfo();
        EditRun run{context, edits, *manager, *sequence, info};
        std::string trackId;
        const bool made = str("track").empty();
        if(!made) {
            const auto* track = findTrack(*sequence, str("track"));
            if(track == nullptr) return fail("No track \"" + str("track") + "\".");
            if(!track->isWaveTrack) return fail("\"" + track->name + "\" is a " + trackKind(*track) + ", not a Wave track: give a Wave track, or \"\" for a new one.");
            if(!(error = run.checkTrack(*track)).empty()) return fail(error);
            trackId = track->id;
            if(!(error = run.checkUntouched(trackId, "the track \"" + track->name + "\"")).empty()) return fail(error);
        }
        const std::string fileName = std::filesystem::path(path).stem().string();
        const std::string trackName = made ? (str("name").empty() ? fileName : str("name")) : std::string();
        std::string clipId, why;
        double placedLength = 0.0;
        run.apply([&]() {
            if(made) trackId = manager->createWaveTrack(*sequence, trackName);
            if(trackId.empty()) { why = "The timeline did not make the track."; return; }
            clipId = manager->createClip(*sequence, trackId, fileName, start, 1.0);
            auto* clip = clipId.empty() ? nullptr : manager->getClip(*sequence, trackId, clipId);
            if(clip != nullptr) {
                clip->waveFilePath = path;
                clip->waveGain = static_cast<float>(std::pow(10.0, gainDb / 20.0));
                clip->waveNormalizeGain = 1.0f;
            }
            if(clip == nullptr || !manager->reloadWaveform(*sequence, trackId, clipId) || !(clip = manager->getClip(*sequence, trackId, clipId)) ||
               clip->waveFileDurationMs <= 0.0) {
                why = "The file could not be read as audio: " + path;
                if(made) manager->removeTrack(*sequence, trackId); else if(!clipId.empty()) manager->removeClip(*sequence, trackId, clipId);
                trackId.clear();
                return;
            }
            // In beats at the song's tempo now (as a file dropped on the timeline).
            const double sourceBeats = std::max(1.0 / 960.0, clip->waveFileDurationMs * std::max(1.0, info.bpm) / 60000.0);
            const double pass = fit > 0.0 ? fit : sourceBeats;
            clip->contentDurationBeats = sourceBeats;
            clip->waveFileDurationBeats = sourceBeats;
            clip->waveSourceStartBeat = 0.0;
            clip->waveReverse = false;
            clip->contentStretch = pass / sourceBeats;
            clip->durationBeats = length > 0.0 ? length : pass;
            // One pass exactly: the clip is its file; longer loops it, shorter cuts it.
            clip->repeatContent = std::abs(clip->durationBeats - pass) > 1e-6;
            clip->waveTimestretch = fit > 0.0 && keepPitch;
            placedLength = clip->durationBeats;
        });
        if(trackId.empty()) return fail((why.empty() ? std::string("Nothing was placed.") : why) + " Nothing was changed.");
        const auto* track = sequence->findTrack(trackId);
        if(track == nullptr) return fail("The track is gone.");
        if(!(error = run.checkRange(start, start + placedLength)).empty()) {
            // (Outside the scope after all: the length came from the file.)
            run.apply([&]() { if(made) manager->removeTrack(*sequence, trackId); else manager->removeClip(*sequence, trackId, clipId); });
            return fail(error + " Nothing was kept.");
        }
        std::ostringstream out;
        out << (made ? "Made Wave track \"" + track->name + "\" {" + track->id + "}" : "On Wave track \"" + track->name + "\"") << ": \"" << fileName
            << "\" at beat " << num(start) << ", " << num(placedLength) << " beats";
        for(const auto& clip : track->clips)
            if(clip.id == clipId) {
                const double pass = clip.contentDurationBeats * clip.contentStretch;
                out << " (the file is " << num(clip.waveFileDurationMs / 1000.0, 2) << " s = " << num(clip.contentDurationBeats, 2) << " beats at "
                    << num(info.bpm) << " BPM" << (std::abs(clip.contentStretch - 1.0) > 1e-6 ? ", fitted into " + num(pass, 2) + " beats" +
                                                     (clip.waveTimestretch ? ", pitch kept" : ", tape speed: the pitch moves") : std::string())
                    << (clip.repeatContent && clip.durationBeats > pass + 1e-6 ? ", looping" : clip.repeatContent ? ", cut short" : std::string()) << ")";
            }
        out << ".";
        if(!made || audio == nullptr) return out.str() + (made ? " (No audio engine: the track has no mixer strip.)" : "");
        // Its own node and mixer strip: made at the root's next update.
        manager->requestWaveChannel(ref, trackId);
        const auto began = std::chrono::steady_clock::now();
        const std::string head = out.str();
        defer([=, &edits](std::string& text, bool& failed) {
            auto* seq = manager->findTimeline(ref);
            const auto* later = seq != nullptr ? seq->findTrack(trackId) : nullptr;
            if(later == nullptr) { failed = true; text = "The Wave track is gone."; return true; }
            if(!later->isChannelTrack()) {
                if(std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count() < kGraphWaitSeconds) return false;
                text = head + " Its mixer strip was not made yet (the app may show why): tell the user, it may not sound until it has one.";
                return true;
            }
            // (The timeline recorded the strip itself, with its patch part: a step of the request's.)
            edits.baseline(*manager, *seq);
            edits.stepRecorded = false;
            ++edits.steps;
            edits.stepSequence = seq;
            ++contentSerial();
            text = head + " It plays into its own mixer strip \"" + later->name + "\" (set_mixer).";
            return true;
        });
        return "";
    }
    return fail("Unknown tool " + name + ".");
}

}  // namespace ofxOceanodeTimelineAssistant
