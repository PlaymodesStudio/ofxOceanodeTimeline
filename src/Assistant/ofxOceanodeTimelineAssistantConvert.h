//
//  ofxOceanodeTimelineAssistantConvert.h
//  ofxOceanodeTimeline
//
//  The composition assistant's tools for converting a hand-patched project to
//  the timeline's track conventions (docs/assistant.md): every sound a track
//  with its own Mixer Pro strip, notes in clips where they can be, the
//  Harmony track carrying the harmony. Primitives the model plans with, one
//  step at a time, with the user's approval; not one "convert" button.
//
//  - survey_patch: the patch as ofxOceanodeTimelineAssistantSurvey.h reads it
//    from the live nodes and cables.
//  - add_generator_track: a track for a sound that something in the canvas
//    plays (a sequencer Box, a random walk): mixed, muted and arranged from
//    the timeline, with no notes of its own, so the generator keeps playing.
//    (adopt_as_track gives a track whose clips play the instrument: for a
//    sound nothing else plays, or once its notes are written.)
//  - remove_cable: the cables into one input of a node, so the timeline can
//    play what a generator played.
//  - set_lane_follow: how a Piano Roll clip follows the Harmony track.
//  - tidy_canvas: the app's own Auto Layout.
//
//  Header only.
//

#pragma once

#include "ofxOceanodeTimelineAssistantGraph.h"
#include "ofxOceanodeTimelineAssistantSurvey.h"
#include "ofxOceanodeTimelineAssistantSound.h"
#include "ofxOceanodeTimelineAssistantHear.h"
#include "ofxOceanodeTimelineAssistantSources.h"
#include "ofxOceanodeConnection.h"
#include "ofxOceanodeCanvas.h"
#include "ofxOceanodeShared.h"

namespace ofxOceanodeTimelineAssistant {

inline bool isConvertTool(const std::string& name) {
    return name == "survey_patch" || name == "add_generator_track" || name == "remove_cable" || name == "set_lane_follow" || name == "tidy_canvas" || name == "set_generator" || name == "create_timeline";
}

inline nlohmann::json convertToolDefinitions() {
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
    tools.push_back(tool("survey_patch",
        "Read the patch itself, not the timeline: every sound source, what plays it (the nodes behind its gate and pitch inputs, "
        "with their seeds and patterns, through portals and macros), where its audio goes (effects, mixer, strip) and whether it "
        "is a track. The first thing to call when asked to convert, tidy or understand a hand-patched project.",
        {{"detail", described(Json{{"type", "string"}, {"enum", {"sources"}}}, "\"sources\"")}}));
    tools.push_back(tool("add_generator_track",
        "Give a sound that something in the canvas already plays (a sequencer Box, a random or mutating generator) a timeline "
        "track of its own: its mixer strip follows the track (name, mute, solo, Mute and FX tracks), and the generator keeps "
        "playing it. The track has no notes. A sound that reaches no mixer (or only the output) gets a Mixer Pro strip of its own; "
        "one that plays into another kind of mixer is refused with the steps to move it.",
        {{"node", described(text, "The sound source as survey_patch names it (\"SC_analogBox_2\", or \"Macro_2::SC_SinOs*_1\")")},
         {"name", described(text, "The track's name (\"Guitar\"); \"\" to take the strip's name")}}));
    tools.push_back(tool("remove_cable",
        "Remove the cables into one input of a node (undoing the request puts them back). Used when the timeline "
        "takes over what a generator played: after the notes are in a clip, the generator's cables into Gate and Pitch go.",
        {{"node", described(text, "The node as survey_patch names it")},
         {"input", described(text, "The input's name (\"Gate\", \"Pitch\")")}}));
    tools.push_back(tool("set_lane_follow",
        "How a Piano Roll clip follows the Harmony track: \"off\" (notes stay as written), \"chord\" (chord tones: pads, keys), "
        "\"scale\" (the chord's scale: melodies), \"bass\" (root-relative: bass lines). A following lane's notes move when a chord changes.",
        {{"track", described(text, "Track name, id or 1-based position")},
         {"clip", described(text, "Clip name or 1-based position; \"\" for every clip of the track")},
         {"follow", Json{{"type", "string"}, {"enum", {"off", "chord", "scale", "bass"}}}}}));
    tools.push_back(tool("create_timeline",
        "Make the project's timeline when it has none (a hand-patched project, or a new one) and open it. Every other tool that writes "
        "needs a timeline: when the context says none is open, call this first. With one already open it changes nothing.",
        {{"name", described(text, "The timeline's name; \"\" for \"Timeline 1\"")}}));
    tools.push_back(tool("set_generator",
        "Make a clip's notes or drum rows a live generated pattern, or freeze it. \"euclid\" (a Piano Roll clip; the roll's Euclid tab): one "
        "EuclideanBox track as notes, written again whenever a setting, the clip's length or the harmony under it changes. \"metro\" (a "
        "Drum Grid clip; the grid's Metro tab): one row as a MetroBox lane, a rhythm that goes on changing from repeat to repeat (the grid "
        "shows the first). \"walk\" (a Piano Roll clip; the roll's Walk tab): a Jazz Walk, a melody that wanders over the scale, pulled to "
        "chord tones, with phrases, rests, motifs and trills. \"arp\" (a Piano Roll clip; the roll's Arp tab): the clip's notes are taken as "
        "chords and become their arpeggio (write the chords first with set_notes: notes sounding together are a chord; with fromHarmony each "
        "note only marks where and from which pitch up, and the chords come from the Harmony track). They are how a canvas EuclideanBox, MetroBox or Jazz Walk comes onto the timeline "
        "or ArpeggiatorBox comes onto the timeline with the same rules (read its values with get_node), and how to write such a part when composing. Settings not given keep what they had (or their defaults). \"off\": "
        "what is there stays as ordinary notes or hits.",
        {{"track", described(text, "Track name, id or 1-based position")},
         {"clip", described(text, "Clip name or 1-based position; \"\" for every clip of the track")},
         {"kind", Json{{"type", "string"}, {"enum", {"euclid", "walk", "arp", "metro", "off"}}}},
         {"row", described(text, "metro: the Drum Grid row (its name or 1-based number; one of the first eight). off: a row, or \"\" for everything. euclid: \"\"")},
         {"settings", described(text,
            "name=value pairs separated by ';' (\"\" for none).\n"
            "euclid: hits, steps, rotate, division (1 bar, 1/2, 1/4, 1/8, 1/8 T, 1/16, 1/16 T, 1/32: the Box's Step 0..7), swing (0..0.9 of a step), "
            "chance (0..1); accents, accLen, accRotate, accByHit, level, accLevel (velocities 0..1); gate and longGate (in steps), longHits, longLen, "
            "longRotate, longByHit; scale (harmony | chord tones | a scale name such as minor pentatonic), root (MIDI note; following the harmony only "
            "its octave counts), pitchAdvance (off, step, hit, accent), interval and range (degrees), bounce, octave, pitchReset (never, period, cycle); "
            "randomize every period: every, unit (cycles, bars, beats, steps), rndChance, rndHits with hitsMin/hitsMax, rndSteps with stepsMin/stepsMax, "
            "rndRotate, rndAccents with accMin/accMax, rndAccRotate, rndLong with longMin/longMax, rndLongRotate, restart; seed (above 0: every repeat "
            "plays the same; 0: new draws in every repeat).\n"
            "walk: the Jazz Walk node's settings. scale (harmony | a scale name) with root (0..11, C = 0) for a named scale; chordStrength; minPitch, "
            "maxPitch (MIDI), transpose, chance (to move), maxStep (scale steps); durations (the note lengths in beats it draws from, e.g. "
            "0.25, 0.5, 0.5, 1, 2), durBias (-1 short .. 1 long), runProb, activity (0..1: how much it plays between phrase rests), silenceChance; "
            "minVel, maxVel, expression; repeatChance, motifMutation; trills (on/off), trillChance, trillInterval (0..4), trillSpeed (0 1/8, 1 1/16, "
            "2 1/32); seed (above 0: the same walk every repeat; 0: it walks again each repeat).\n"
            "arp: rate (0 the lane's grid, 1 quarter, 2 quarter T, 3 8th, 4 8th D, 5 8th T, 6 16th, 7 16th D, 8 16th T, 9 32nd, 10 32nd T, 11 64th), "
            "fromHarmony (on: chords from the Harmony track); pulseHits, pulseLen, pulseRotate (euclidean pulses; hits = len: every step), stepChance, "
            "swing; order (0 up, 1 down, 2 up-down, 3 down-up, 4 random, 5 as played), octaves, restart, cycle; polyphony, interval, noteChance, strum, "
            "octaveChance, octaveRange; gate and gateRandom (steps), velocity, velocityRandom, accentHits, accentLen, accentRotate, accentStrength, "
            "humanize; bass (on/off), bassEvery, bassOctave, bassVelocity; seed.\n"
            "metro: a MetroBox lane's own names, as the Box saves them. Times are ticks, 48 to a beat (12 = a 16th, 24 = an 8th, 6 = a 32nd). "
            "division (one hit every so many ticks), shift (offset), density (chance 0..1), durTicks (gate length), accent, change (0 fixed .. 1 always "
            "new), smart; pattern (0 steps, 1 euclidean, 2 free), cycleBeats, eucSteps, eucHits, eucRotation, complexity, triplets; swing, swingUnit "
            "(0 16ths, 1 8ths), humanize, push, drag, ghost, flam, ratchet, ratchetUnit; longOnStrong, accentSource (0 strong beats, 1 every Nth hit, "
            "2 random), accentHits, ampMin, level; phraseLen (cycles), fill, buildUp; relMode (0 none, 1 follow, 2 avoid, 3 answer) with relLane "
            "(another row's number), relAmount, respDelay; chokeLane, dynMode (0 none, 1 duck, 2 boost), dynLane, dynAmount; seed (this row's own "
            "material: another number, another rhythm), ops and keepPhrase (the lane's mutations and kept phrase, as get_node prints them: pass them "
            "unchanged to keep its exact rhythm), id (rows on different tracks with the same id, values and globalSeed play the same hits); globalSeed (all rows: above 0 a render repeats; 0 new material each time the clip starts).")}}));
    tools.push_back(tool("tidy_canvas",
        "Lay the root canvas out with the app's Auto Layout, after nodes were added or moved (never place nodes by hand). Undoing the request does not move nodes back.",
        {{"reason", described(text, "One line, shown to the user")}}));
    return tools;
}

// Every tool of a conversation, as the request lists them. audio: with the
// audio addon's (sound, graph, render, and its sound sources). The API limits strict tools (a strict
// tool's input is guaranteed to fit its schema): 20 at most, and their
// schemas together must compile to a grammar it accepts (20 of these did
// not). So only the edit tools are strict (their notation is the most
// exacting); the others are read as leniently as every tool reads its input
// anyway (a missing or misspelt field is answered with what was expected).
inline nlohmann::json allToolDefinitions(bool audio) {
    nlohmann::json tools = toolDefinitions();
    for(const auto& tool : editToolDefinitions()) tools.push_back(tool);
    if(audio) {
        for(const auto& tool : soundToolDefinitions()) tools.push_back(tool);
        for(const auto& tool : graphToolDefinitions()) tools.push_back(tool);
    }
    for(const auto& tool : hearToolDefinitions(audio)) tools.push_back(tool);
    // Splice and Freesound, when the audio addon can reach them.
    if(auto* provider = ofxOceanodeTimelineAssistantProviders::provider(); audio && provider != nullptr)
        for(const auto& tool : sourceToolDefinitions(provider->soundSources())) tools.push_back(tool);
    for(const auto& tool : convertToolDefinitions()) tools.push_back(tool);
    for(auto& tool : tools)
        if(!isEditTool(tool.value("name", std::string()))) tool.erase("strict");
    return tools;
}

// ---- The live patch as a survey graph ----

inline std::string parameterText(ofAbstractParameter& parameter) {
    std::string text = parameter.toString();
    return text.size() > 90 ? text.substr(0, 87) + "..." : text;
}

struct LiveGraph {
    survey::Graph graph;
    std::map<const ofxOceanodeNodeModel*, std::pair<std::string, std::string>> where;   // canvas key, name
    std::map<std::string, ofxOceanodeNodeModel*> byKey;                                    // canvas + "::" + name
};

inline LiveGraph surveyLive(const LiveContext& context) {
    LiveGraph live;
    if(context.root == nullptr) return live;
    live.graph.preset = ofxOceanodeShared::getCurrentPresetName();
    std::function<void(ofxOceanodeContainer&, const std::string&)> walk = [&](ofxOceanodeContainer& container, const std::string& canvas) {
        for(auto* node : container.getAllModules()) {
            auto& model = node->getNodeModel();
            survey::Node entry;
            entry.canvas = canvas;
            entry.name = model.getParameterGroup().getEscapedName();
            ofxOceanodeTimelineInstrument instrument;
            entry.instrument = model.getTimelineInstrument(instrument);
            for(const auto& parameter : model.getParameterGroup()) {
                const std::string name = parameter->getEscapedName();
                for(const char* key : {"Name", "Seed", "MelSeed", "MutSeed", "CSV_Input", "Density", "Mutation", "Probabilistic", "Chance", "Scale", "Transpose"})
                    if(name == key) {
                        const auto text = parameterText(*parameter);
                        if(!text.empty()) entry.info[key] = text;
                    }
            }
            live.where[&model] = {canvas, entry.name};
            live.byKey[canvas + "::" + entry.name] = &model;
            live.graph.nodes.push_back(std::move(entry));
            if(auto* macro = dynamic_cast<ofxOceanodeNodeMacro*>(&model))
                if(auto inner = macro->getContainer())
                    walk(*inner, canvas.empty() ? model.getParameterGroup().getEscapedName() : canvas + "/" + model.getParameterGroup().getEscapedName());
        }
    };
    walk(*context.root, "");
    // Cables: every parameter's outgoing connections, where both ends are nodes of one canvas.
    for(const auto& [model, place] : live.where)
        for(const auto& parameter : const_cast<ofxOceanodeNodeModel*>(model)->getParameterGroup()) {
            auto* oceanode = dynamic_cast<ofxOceanodeAbstractParameter*>(parameter.get());
            if(oceanode == nullptr) continue;
            for(auto* connection : oceanode->getOutConnections()) {
                auto* sinkModel = connection->getSinkParameter().getNodeModel();
                const auto sink = live.where.find(sinkModel);
                if(sink == live.where.end()) continue;
                live.graph.cables.push_back({sink->second.first, place.second, parameter->getName(),
                                             sink->second.second, connection->getSinkParameter().getName()});
            }
        }
    // Tracks.
    if(const auto* sequence = context.sequence(); sequence != nullptr && context.manager != nullptr) {
        live.graph.timelineTracks = static_cast<int>(sequence->tracks.size());
        auto* audio = ofxOceanodeTimelineAudioGraph::provider();
        for(const auto& track : sequence->tracks) {
            auto* node = context.manager->channelNode(track);
            if(node == nullptr) continue;
            for(auto* played : {node, audio != nullptr ? audio->soundSource(*node) : node}) {
                const auto place = live.where.find(played);
                if(place != live.where.end()) live.graph.tracks[place->second.first + "::" + place->second.second] = track.name;
            }
        }
    }
    return live;
}

// A node as the survey names it: "name", or "Macro_1/Macro_2::name".
inline ofxOceanodeNodeModel* surveyNode(const LiveGraph& live, const std::string& query, std::string& error) {
    std::string canvas, name = query;
    const auto sep = query.find("::");
    if(sep != std::string::npos) { canvas = query.substr(0, sep); name = query.substr(sep + 2); }
    ofxOceanodeNodeModel* found = nullptr;
    int matches = 0;
    for(const auto& [key, model] : live.byKey) {
        const auto at = key.find("::");
        const std::string keyCanvas = key.substr(0, at), keyName = key.substr(at + 2);
        if(lowerCopy(keyName) != lowerCopy(name)) continue;
        if(sep != std::string::npos && lowerCopy(keyCanvas) != lowerCopy(canvas)) continue;
        ++matches;
        found = model;
    }
    if(matches == 1) return found;
    error = matches == 0 ? "No node \"" + query + "\" in the patch (name it as survey_patch does)."
                         : "Several nodes are called \"" + name + "\": name its canvas too (\"Macro_1::" + name + "\").";
    return nullptr;
}

inline std::string runConvertTool(const std::string& name, const nlohmann::json& input, const LiveContext& context, EditSession& edits, SoundSession& sound, bool& isError) {
    isError = false;
    auto fail = [&](const std::string& why) { isError = true; return why; };
    auto str = [&](const char* key) { return input.is_object() && input.contains(key) && input[key].is_string() ? input[key].get<std::string>() : std::string(); };

    if(name == "survey_patch") {
        if(context.root == nullptr) return fail("No patch.");
        return survey::describe(surveyLive(context).graph);
    }
    if(!edits.enabled) return fail("Edits are switched off in the panel (\"Allow edits\"). Describe the change as text instead.");
    if(context.manager == nullptr) return fail("No timeline.");
    auto* manager = context.manager;
    auto* sequence = manager->findTimeline(context.ref);
    if(name == "create_timeline") {
        if(sequence != nullptr) return "A timeline is already open: nothing made. Go on with it.";
        if(ofxOceanodeTimelineManager::isEditLocked()) return fail("The timeline is locked (its padlock). Ask the user to unlock it.");
        // (On the root canvas, as "+ Timeline" makes one, and in a window of its own.)
        const auto made = manager->addTimeline("", str("name").empty() ? manager->suggestTimelineName("") : str("name"));
        auto* fresh = made.timeline.empty() ? nullptr : manager->findTimeline(made);
        if(fresh == nullptr) return fail("The timeline could not be made.");
        manager->setEditTarget(made);
        manager->openTimelineWindow(made);
        // The request goes on in it: what it looks like now is what later edits are checked against.
        edits.beginRequest(manager, fresh, edits.scope);
        ++edits.changes;
        return "The project has a timeline now (empty, open in its own window). Tracks, clips and everything else go into it: go on.";
    }
    if(sequence == nullptr) return fail("No timeline is open. Make one with create_timeline, then go on.");
    if(ofxOceanodeTimelineManager::isEditLocked()) return fail("The timeline is locked (its padlock). Ask the user to unlock it.");

    if(name == "add_generator_track") {
        if(!edits.scope.wholeSong()) return fail("This adds a track to the song: outside this request's scope (the user has a selection). Ask them to clear it.");
        auto* audio = ofxOceanodeTimelineAudioGraph::provider();
        if(audio == nullptr) return fail("No audio engine in this build.");
        const auto live = surveyLive(context);
        std::string error;
        auto* node = surveyNode(live, str("node"), error);
        if(node == nullptr) return fail(error);
        const auto place = live.where.at(node);
        if(live.graph.tracks.count(place.first + "::" + place.second))
            return fail("\"" + place.second + "\" is already the track \"" + live.graph.tracks.at(place.first + "::" + place.second) + "\".");
        auto* source = audio->soundSource(*node);
        if(source == nullptr) source = node;
        manager->forgetChannelMemo();
        auto* mixer = manager->channelMixerOf(*source);
        int strip = manager->channelStripOf(*source);
        auto* host = source->getHostContainer();
        if(host == nullptr) return fail("The node has no canvas.");
        std::string trackName = str("name");
        bool routed = false;
        if(mixer == nullptr || strip < 0) {
            // No Mixer Pro strip yet. Through another mixer: that cable goes first (or the sound would play twice).
            // Free, or straight to the output: a strip of its own, as "Add to Timeline as Channel" makes one.
            const auto path = survey::downstream(live.graph, place.first, place.second);
            if(const auto input = path.rfind(" input \""); input != std::string::npos) {
                const auto arrow = path.rfind(" -> ", input);
                const std::string other = path.substr(arrow == std::string::npos ? 0 : arrow + 4, input - (arrow == std::string::npos ? 0 : arrow + 4));
                const std::string port = path.substr(input + 8, path.rfind('"') - input - 8);
                return fail("\"" + place.second + "\" plays into " + other + " (input \"" + port + "\"), which is not a Mixer Pro: a track needs a Mixer Pro strip. "
                            "To move it: read that input's level and pan with get_node(\"" + other + "\"), remove_cable(\"" + other + "\", \"" + port +
                            "\"), then call add_generator_track again: it gets a Mixer Pro strip of its own, which you then set with set_mixer to what the old input had. "
                            "(Its audio goes: " + path + ".)");
            }
            if(!place.first.empty())
                return fail("\"" + place.second + "\" is inside " + place.first + " and its audio reaches no mixer from there (" + path +
                            "). Name the node in the canvas where the mixer should be instead: the macro itself, or the last effect after it.");
            std::string routeError;
            if(!audio->routeToMixer(*source, trackName.empty() ? source->getParameterGroup().getName() : trackName, ofColor(160), manager->getProjectChannels(), routeError))
                return fail("\"" + place.second + "\" could not be given a Mixer Pro strip: " + (routeError.empty() ? std::string("no reason given.") : routeError));
            manager->forgetChannelMemo();
            mixer = manager->channelMixerOf(*source);
            strip = manager->channelStripOf(*source);
            if(mixer == nullptr || strip < 0) return fail("\"" + place.second + "\" was routed, but no Mixer Pro strip is found behind it. Call survey_patch to see what was made.");
            if(trackName.empty()) trackName = source->getParameterGroup().getName();
            routed = true;
            ++edits.changes;
        }
        if(trackName.empty()) {
            // The strip's own name, as the survey reads it from the mixer's input.
            const auto path = survey::downstream(live.graph, place.first, place.second);
            const auto open = path.rfind("input \""), close = path.rfind('"');
            trackName = open != std::string::npos && close > open + 7 ? path.substr(open + 7, close - open - 7) : source->getParameterGroup().getName();
        }
        const std::string sourceName = source->getParameterGroup().getEscapedName(), canvasId = host->getCanvasID();
        std::string trackId;
        const SongInfo info = context.songInfo();
        EditRun run{context, edits, *manager, *sequence, info};
        run.apply([&]() {
            trackId = manager->createTrack(*sequence, trackName);
            auto* track = sequence->findTrack(trackId);
            if(track == nullptr) return;
            // A channel track with no notes: the canvas plays it, the timeline mixes and arranges it.
            track->channelSource = sourceName;
            track->channelCanvas = canvasId;
            manager->syncChannelStrip(*track);
        });
        const auto* track = sequence->findTrack(trackId);
        if(track == nullptr) return fail("The timeline did not make the track.");
        return "Track \"" + track->name + "\" {" + track->id + "} now stands for " + place.second + " on mixer strip " + std::to_string(strip + 1) +
               ". It has no notes: what plays it in the canvas keeps playing it. It can be muted, soloed and targeted by Mute and FX tracks." +
               (routed ? " The strip is new (made for it, at the mixer's default level): undoing the request takes the track back but not the strip and its cable (Cmd+Z in the canvas does)." : "");
    }

    if(name == "remove_cable") {
        const auto live = surveyLive(context);
        std::string error;
        auto* node = surveyNode(live, str("node"), error);
        if(node == nullptr) return fail(error);
        const auto wanted = lowerCopy(str("input"));
        ofxOceanodeAbstractParameter* target = nullptr;
        std::string inputs;
        for(const auto& parameter : node->getParameterGroup()) {
            auto* oceanode = dynamic_cast<ofxOceanodeAbstractParameter*>(parameter.get());
            if(oceanode == nullptr) continue;
            if(oceanode->hasInConnection()) inputs += " " + parameter->getName() + ";";
            if(lowerCopy(parameter->getName()) == wanted || lowerCopy(parameter->getEscapedName()) == wanted) target = oceanode;
        }
        if(target == nullptr) return fail("\"" + str("node") + "\" has no input \"" + str("input") + "\"." + (inputs.empty() ? " None of its inputs has a cable." : " Its cabled inputs:" + inputs));
        if(!target->hasInConnection()) return fail("Nothing is cabled into " + str("input") + "." + (inputs.empty() ? "" : " Its cabled inputs:" + inputs));
        auto* host = node->getHostContainer();
        if(host == nullptr) return fail("The node has no canvas.");
        std::string removed;
        // What the request's undo puts back: each cable by the names of its ends.
        struct End { std::string node, parameter; };
        std::vector<End> sources;
        const std::string sinkKey = live.where.at(node).first + "::" + live.where.at(node).second, sinkParameter = target->getName();
        const auto connections = target->getInConnections();   // a copy: deleting changes the list
        host->beginCanvasEdit();
        for(auto* connection : connections) {
            auto& from = connection->getSourceParameter();
            removed += (removed.empty() ? "" : ", ") + (from.getNodeModel() != nullptr ? from.getNodeModel()->getParameterGroup().getEscapedName() + "." : std::string()) + from.getName();
            const auto place = live.where.find(from.getNodeModel());
            if(place != live.where.end()) sources.push_back({place->second.first + "::" + place->second.second, from.getName()});
            connection->deleteSelf();
        }
        host->endCanvasEdit();
        if(!sources.empty()) sound.undo.push_back([sources, sinkKey, sinkParameter](const LiveContext& later) {
            const auto now = surveyLive(later);
            auto parameterOf = [&](const std::string& key, const std::string& name) -> ofxOceanodeAbstractParameter* {
                const auto found = now.byKey.find(key);
                if(found == now.byKey.end()) return nullptr;
                for(const auto& parameter : found->second->getParameterGroup())
                    if(parameter->getName() == name) return dynamic_cast<ofxOceanodeAbstractParameter*>(parameter.get());
                return nullptr;
            };
            auto* sink = parameterOf(sinkKey, sinkParameter);
            auto* host = sink != nullptr && sink->getNodeModel() != nullptr ? sink->getNodeModel()->getHostContainer() : nullptr;
            if(host == nullptr) return;
            host->beginCanvasEdit();
            for(const auto& end : sources)
                if(auto* source = parameterOf(end.node, end.parameter)) host->createConnection(*source, *sink);
            host->endCanvasEdit();
        });
        ++edits.changes;
        return "Removed the cable" + std::string(connections.size() == 1 ? "" : "s") + " into " + str("node") + "." + target->getName() + " (from " + removed +
               "). Undoing this request puts " + (connections.size() == 1 ? "it" : "them") + " back, and so does Cmd+Z in the canvas.";
    }

    if(name == "set_lane_follow") {
        const auto* found = findTrack(*sequence, str("track"));
        if(found == nullptr) return fail("No track \"" + str("track") + "\".");
        auto* track = sequence->findTrack(found->id);
        const SongInfo info = context.songInfo();
        EditRun run{context, edits, *manager, *sequence, info};
        std::string error;
        if(!(error = run.checkTrack(*track)).empty()) return fail(error);
        if(!(error = run.checkUntouched(track->id, "track \"" + track->name + "\"")).empty()) return fail(error);
        const auto follow = str("follow");
        const int mode = follow == "off" ? 0 : 3, as = follow == "scale" ? 1 : follow == "bass" ? 2 : 0;
        if(follow != "off" && follow != "chord" && follow != "scale" && follow != "bass") return fail("follow is off, chord, scale or bass.");
        std::vector<ofxOceanodeTimelineLane*> lanes;
        const auto clipQuery = str("clip");
        for(auto& clip : track->clips) {
            double index = 0.0;
            const bool wanted = clipQuery.empty() || lowerCopy(clip.name) == lowerCopy(clipQuery) ||
                                (parseNumber(clipQuery, index) && &clip == &track->clips[std::min(track->clips.size() - 1, static_cast<size_t>(std::max(1.0, index)) - 1)]);
            if(!wanted) continue;
            for(auto& lane : clip.lanes) if(lane.type == LaneType::PianoRoll) lanes.push_back(&lane);
        }
        if(lanes.empty()) return fail("No Piano Roll clip" + (clipQuery.empty() ? std::string() : " \"" + clipQuery + "\"") + " on \"" + track->name + "\".");
        if(mode == 3 && sequence->harmony.chords.empty() && sequence->harmony.keys.empty())
            return fail("The Harmony track is empty: write its key and chords first (set_key, set_harmony), then set the lanes to follow.");
        run.apply([&]() {
            for(auto* lane : lanes) {
                // (Following again, or differently: the notes are placed anew, as they sound now.)
                if(mode == 3 && (lane->pianoHarmony != 3 || lane->pianoFollowAs != as)) for(auto& note : lane->pianoNotes) note.harmonyRelative = false;
                lane->pianoHarmony = mode;
                lane->pianoFollowAs = as;
            }
        }, mode == 3);
        return "\"" + track->name + "\": " + std::to_string(lanes.size()) + " Piano Roll lane" + (lanes.size() == 1 ? "" : "s") +
               (mode == 3 ? " now follow the harmony (" + follow + "): their notes keep their place in it and move when a chord changes." : " no longer follow the harmony.");
    }

    if(name == "set_generator") {
        const auto* found = findTrack(*sequence, str("track"));
        if(found == nullptr) return fail("No track \"" + str("track") + "\".");
        auto* track = sequence->findTrack(found->id);
        const SongInfo info = context.songInfo();
        EditRun run{context, edits, *manager, *sequence, info};
        std::string error;
        if(!(error = run.checkTrack(*track)).empty()) return fail(error);
        if(!(error = run.checkUntouched(track->id, "track \"" + track->name + "\"")).empty()) return fail(error);
        const auto kind = str("kind");
        if(kind != "euclid" && kind != "walk" && kind != "arp" && kind != "metro" && kind != "off") return fail("kind is euclid, walk, arp, metro or off.");
        // (The generators are lane tools another addon registers: by name here.)
        const bool drums = kind == "metro" || (kind == "off" && std::any_of(track->clips.begin(), track->clips.end(), [](const auto& clip) {
            return std::any_of(clip.lanes.begin(), clip.lanes.end(), [](const auto& lane) { return lane.type == LaneType::DrumGrid; }); }));
        const std::string key = drums ? "MetroBox" : kind == "walk" ? "Walk" : kind == "arp" ? "Arpeggiator" : "Euclidean";
        const LaneType laneType = drums ? LaneType::DrumGrid : LaneType::PianoRoll;
        const std::string laneName = drums ? "Drum Grid" : "Piano Roll";
        bool registered = false;
        for(const auto& tool : ofxOceanodeTimelinePianoTools()) registered |= !drums && tool.name == key && tool.refresh;
        for(const auto& tool : ofxOceanodeTimelineDrumTools()) registered |= drums && tool.name == key && tool.refresh;
        if(kind != "off" && !registered)
            return fail("This build has no " + key + " generator (it comes with the audio addon). Write the " + (drums ? "hits with set_drum_row" : "notes with set_notes") + " instead.");
        const auto rowName = str("row");
        if(kind == "metro" && rowName.empty()) return fail("metro generates one row: name it in \"row\" (its name or number).");
        std::vector<ofxOceanodeTimelineLane*> lanes;
        const auto clipQuery = str("clip");
        for(auto& clip : track->clips) {
            double index = 0.0;
            const bool wanted = clipQuery.empty() || lowerCopy(clip.name) == lowerCopy(clipQuery) ||
                                (parseNumber(clipQuery, index) && &clip == &track->clips[std::min(track->clips.size() - 1, static_cast<size_t>(std::max(1.0, index)) - 1)]);
            if(!wanted) continue;
            for(auto& lane : clip.lanes) if(lane.type == laneType) lanes.push_back(&lane);
        }
        if(lanes.empty()) return fail("No " + laneName + " clip" + (clipQuery.empty() ? std::string() : " \"" + clipQuery + "\"") + " on \"" + track->name +
                                      "\" (" + kind + " writes a " + laneName + ": add the clip first).");
        if(kind == "off") {
            int frozen = 0;
            run.apply([&]() {
                for(auto* lane : lanes) {
                    // (A Piano Roll: whichever of the generators set here is on.)
                    if(!drums && lane->pianoToolState.is_object()) {
                        bool any = false;
                        for(const char* name : {"Euclidean", "Walk", "Arpeggiator"}) if(lane->pianoToolState.contains(name)) { lane->pianoToolState.erase(name); any = true; }
                        lane->pianoSourceNotes.clear();   // (an arpeggio's chords: the notes stay, as its Bake leaves them)
                        if(lane->pianoToolState.empty()) lane->pianoToolState = ofJson();
                        if(any) ++frozen;
                        continue;
                    }
                    if(!lane->pianoToolState.is_object() || !lane->pianoToolState.contains(key)) continue;
                    if(drums && !rowName.empty()) {   // one row: the tool lets go of it
                        auto& state = lane->pianoToolState[key];
                        if(!state.contains("requests") || !state["requests"].is_array()) state["requests"] = ofJson::array();
                        state["requests"].push_back({{"row", rowName}, {"on", false}});
                        state["pending"] = true;
                    } else {
                        lane->pianoToolState.erase(key);
                        if(lane->pianoToolState.empty()) lane->pianoToolState = ofJson();
                    }
                    ++frozen;
                }
                if(drums && !rowName.empty()) manager->refreshPianoTools(*sequence);
            });
            return frozen == 0 ? "No generator was on there: nothing changed." : "\"" + track->name + "\": the generated " + (drums ? "hits are ordinary hits" : "notes are ordinary notes") + " now (" + std::to_string(frozen) + " clip" + (frozen == 1 ? "" : "s") + ").";
        }
        for(auto* lane : lanes)
            if(lane->pianoToolState.is_object())
                for(const auto& [name, state] : lane->pianoToolState.items())
                    if(name != key && state.is_object() && state.value("on", false))
                        return fail("A clip's notes there are written by its " + name + " generator: switch that off first (set_generator kind off).");
        ofJson given = ofJson::object();
        for(const auto& entry : splitTrimmed(str("settings"), ';')) {
            const auto equals = entry.find('=');
            if(equals == std::string::npos) return fail("Unreadable setting \"" + entry + "\": write name=value pairs separated by ';'.");
            const auto pair = splitTrimmed(entry.substr(0, equals), '\n');
            const auto value = splitTrimmed(entry.substr(equals + 1), '\n');
            if(pair.empty() || value.empty()) return fail("Unreadable setting \"" + entry + "\".");
            double number = 0.0;
            if(parseNumber(value.front(), number)) given[pair.front()] = number; else given[pair.front()] = value.front();
        }
        run.apply([&]() {
            for(auto* lane : lanes) {
                if(!lane->pianoToolState.is_object()) lane->pianoToolState = ofJson::object();
                auto& state = lane->pianoToolState[key];
                if(!state.is_object()) state = ofJson::object();
                if(drums) {
                    // (A row's lane: the tool finds the row and merges the values at its refresh.)
                    ofJson request = {{"row", rowName}, {"on", true}, {"settings", given}};
                    if(given.contains("globalSeed")) { request["seed"] = given["globalSeed"]; request["settings"].erase("globalSeed"); }
                    if(!state.contains("requests") || !state["requests"].is_array()) state["requests"] = ofJson::array();
                    state["requests"].push_back(std::move(request));
                } else {
                    if(!state.contains("settings") || !state["settings"].is_object()) state["settings"] = ofJson::object();
                    for(auto it = given.begin(); it != given.end(); ++it) state["settings"][it.key()] = it.value();
                }
                state["on"] = true;
                state["pending"] = true;   // (the tool writes the notes at its next refresh: now)
            }
            manager->refreshPianoTools(*sequence);
        });
        // What the generator made of it.
        std::string unknown, settings;
        size_t notes = 0;
        for(auto* lane : lanes) {
            notes += lane->pianoNotes.size();
            if(drums) {
                for(const auto& row : lane->drumRows) {
                    std::string a = lowerCopy(row.name), b = lowerCopy(rowName);
                    if(a == b) notes += row.steps.size();
                }
                double number = 0.0;
                if(parseNumber(rowName, number) && number >= 1.0 && number <= static_cast<double>(lane->drumRows.size())) notes += lane->drumRows[static_cast<size_t>(number) - 1].steps.size();
            }
            if(!lane->pianoToolState.is_object() || !lane->pianoToolState.contains(key)) continue;
            const auto& state = lane->pianoToolState[key];
            if(state.contains("unknown") && state["unknown"].is_array())
                for(const auto& name : state["unknown"]) if(name.is_string() && unknown.find(name.get<std::string>()) == std::string::npos) unknown += " " + name.get<std::string>() + ";";
            if(settings.empty() && state.contains("settings")) { settings = state["settings"].dump(); settings.erase(std::remove(settings.begin(), settings.end(), '"'), settings.end()); }
        }
        if(drums)
            return "\"" + track->name + "\": row \"" + rowName + "\" is now a " + key + " lane in " + std::to_string(lanes.size()) + " clip" + (lanes.size() == 1 ? "" : "s") + " (" +
                   std::to_string(notes) + " hits in the first repeat; the next repeats go on changing). set_generator again to change it, \"off\" to keep the hits." +
                   (unknown.empty() ? "" : " Not understood (ignored):" + unknown);
        return "\"" + track->name + "\": " + std::to_string(lanes.size()) + " clip" + (lanes.size() == 1 ? " is" : "s are") + " now a " + key + " pattern (" +
               std::to_string(notes) + " notes in all). It stays live: set_generator again to change it, \"off\" to keep the notes as they are." +
               (unknown.empty() ? "" : " Not settings (ignored):" + unknown) + "\nSettings: " + settings;
    }

    if(name == "tidy_canvas") {
        auto* canvas = ofxOceanodeShared::getRootCanvas();
        if(canvas == nullptr) return fail("No canvas.");
        canvas->requestAutoLayoutCanvas(false);
        return "The root canvas is laid out again by the app's Auto Layout.";
    }
    return fail("Unknown tool " + name + ".");
}

}  // namespace ofxOceanodeTimelineAssistant
