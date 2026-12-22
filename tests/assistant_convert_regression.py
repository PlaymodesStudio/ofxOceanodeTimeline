#!/usr/bin/env python3
"""The composition assistant's conversion tools (src/Assistant/ofxOceanodeTimelineAssistantConvert.h).

Real core nodes, cables and container, and the real timeline with
OceanAudio's preset 68 (skipped when it is absent):

- survey_patch on the live patch: an instrument, the node cabled into its
  gate, that nothing is a track of it.
- remove_cable: the cables into one input removed in a canvas edit; a wrong
  input lists the cabled ones.
- set_lane_follow: a Piano Roll lane's follow mode set and cleared in the
  request's undo step, the notes placed anew; refused with an empty Harmony
  track.
- add_generator_track and tidy_canvas refuse plainly without an audio engine
  or a canvas (with them they run only in the app).

The survey itself is tested on real hand-patched presets by
tests/assistant_survey_test.py.
"""
import json
import os
import sys
from pathlib import Path

import attachment_regression as native

PRESET = Path(os.environ.get(
    'OCEANODE_ASSISTANT_PRESET',
    native.ADDON.parents[1] / 'apps/Playmodes/OceanAudio/bin/data/Presets/DEBUG/68--FUTURE_GARAGE_revfix'))

CASES = r'''
#include "ofxOceanodeTimeline.h"
#include "Assistant/ofxOceanodeTimelineAssistantConvert.h"
#include <fstream>
#include <set>

static int failures = 0;
static void check(bool condition, const std::string& message) {
    if(!condition) { std::cerr << "FAIL: " << message << "\n"; ++failures; }
}
static bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }
namespace assistant = ofxOceanodeTimelineAssistant;
using Json = nlohmann::json;

class FakeSynth : public ofxOceanodeNodeModel {
public:
    FakeSynth() : ofxOceanodeNodeModel("Fake Synth") {}
    ofParameter<std::vector<float>> gate, pitch;
    ofParameter<std::vector<float>> out;
    std::shared_ptr<ofxOceanodeParameter<std::vector<float>>> gateIn, pitchIn, audioOut;
    void setup() override {
        gateIn = addParameter(gate.set("Gate", {0.0f}, {0.0f}, {1.0f}));
        pitchIn = addParameter(pitch.set("Pitch", {60.0f}, {0.0f}, {127.0f}));
        audioOut = addOutputParameter(out.set("Out", {0.0f}, {0.0f}, {1.0f}));
    }
    bool getTimelineInstrument(ofxOceanodeTimelineInstrument& out) override {
        out.gate = gateIn.get(); out.pitch = pitchIn.get(); out.voices = 1;
        return true;
    }
};
// An older mixer (its name says mixer, it is no Mixer Pro), and the Mixer Pro the stand-in engine answers with.
class OldMixer : public ofxOceanodeNodeModel {
public:
    OldMixer() : ofxOceanodeNodeModel("Old Mixer") {}
    ofParameter<std::vector<float>> in;
    std::shared_ptr<ofxOceanodeParameter<std::vector<float>>> input;
    void setup() override { input = addParameter(in.set("In 3", {0.0f}, {0.0f}, {1.0f})); }
};
struct StandInEngine : ofxOceanodeTimelineAudioGraphProvider {
    ofxOceanodeNodeModel* mixer = nullptr;
    std::map<ofxOceanodeNodeModel*, int> strips;
    int routedCalls = 0;
    std::vector<ofxOceanodeTimelineAudioModel> audioModels(ofxOceanodeContainer&) override { return {}; }
    ofxOceanodeNodeModel* createChannel(ofxOceanodeContainer&, const std::string&, const std::string&, const ofColor&, int, std::string&) override { return nullptr; }
    bool setChannelStrip(ofxOceanodeNodeModel& source, const std::string&, const ofColor&) override { return strips.count(&source) > 0; }
    ofxOceanodeNodeModel* channelMixer(ofxOceanodeNodeModel& source) override { return strips.count(&source) ? mixer : nullptr; }
    int channelStrip(ofxOceanodeNodeModel& source) override { return strips.count(&source) ? strips[&source] : -1; }
    bool routeToMixer(ofxOceanodeNodeModel& source, const std::string&, const ofColor&, int, std::string&) override {
        ++routedCalls; strips[&source] = static_cast<int>(strips.size()); return true;
    }
};
class FakeSequencer : public ofxOceanodeNodeModel {
public:
    FakeSequencer() : ofxOceanodeNodeModel("Fake Sequencer") {}
    ofParameter<std::vector<float>> gates;
    ofParameter<int> seed;
    std::shared_ptr<ofxOceanodeParameter<std::vector<float>>> gatesOut;
    void setup() override {
        addParameter(seed.set("Seed", 7, 0, 100));
        gatesOut = addOutputParameter(gates.set("Gates", {0.0f}, {0.0f}, {1.0f}));
    }
};

int main(int, char**) {
    ofDisableDataPath(); ofSeedRandom();
    auto window = std::make_shared<ofAppNoWindow>(); ofGetMainLoop()->setCurrentWindow(window);
    auto registry = std::make_shared<ofxOceanodeNodeRegistry>();
    registry->registerModel<FakeSynth>("Test");
    registry->registerModel<FakeSequencer>("Test");
    registry->registerModel<OldMixer>("Test");
    auto types = std::make_shared<ofxOceanodeTypesRegistry>();
    types->registerType<std::vector<float>>("v_f");   // (as the app registers it: a cable made by its ends' types)
    auto owner = std::make_shared<ofxOceanodeContainer>(registry, types); owner->setCanvasID("Canvas");
    auto& model = ofxOceanodeTimeline::attach(*owner);
    model.setSchedulingEnabled(false);
    { std::ifstream file(PRESET_TIMELINE); model.fromJson(ofJson::parse(file)); }
    const auto ref = model.allTimelines().front();
    auto* sequence = model.findTimeline(ref);
    if(sequence == nullptr) { std::cerr << "FAIL: no timeline\n"; return 1; }
    auto& synth = static_cast<FakeSynth&>(owner->createNode(std::make_unique<FakeSynth>(), 1).getNodeModel());
    auto& sequencer = static_cast<FakeSequencer&>(owner->createNode(std::make_unique<FakeSequencer>(), 1).getNodeModel());
    auto* cable = owner->connectConnection(*sequencer.gatesOut, *synth.gateIn);
    check(cable != nullptr && synth.gateIn->hasInConnection(), "A real cable from the sequencer into the synth's Gate");
    const std::string synthName = synth.getParameterGroup().getEscapedName(), sequencerName = sequencer.getParameterGroup().getEscapedName();

    assistant::LiveContext context;
    context.manager = &model; context.root = owner.get(); context.ref = ref;
    assistant::EditSession edits;
    assistant::SoundSession sound;
    edits.beginRequest(&model, sequence, {});
    auto run = [&](const std::string& name, const Json& input, bool expectError = false) {
        bool isError = false;
        const auto text = assistant::runConvertTool(name, input, context, edits, sound, isError);
        if(isError != expectError) { std::cerr << "FAIL: " << name << (expectError ? " should have been refused: " : " was refused: ") << text << "\n"; ++failures; }
        std::cout << "--- " << name << (isError ? " [refused]" : "") << "\n" << text << "\n";
        return text;
    };
    for(const auto& tool : assistant::convertToolDefinitions())
        check(tool.value("strict", false) && tool["input_schema"]["required"].size() == tool["input_schema"]["properties"].size() &&
              assistant::isConvertTool(tool["name"].get<std::string>()), "Strict tool: " + tool.value("name", std::string()));
    check(assistant::convertToolDefinitions().size() == 7, "Seven conversion tools");
    // Every tool of a conversation: the API limits strict tools (only the edit tools are), and every name once.
    for(bool audio : {true, false}) {
        const auto all = assistant::allToolDefinitions(audio);
        size_t strict = 0;
        std::set<std::string> names;
        bool editsStrict = true;
        for(const auto& tool : all) {
            const auto name = tool.value("name", std::string());
            names.insert(name);
            if(tool.value("strict", false)) ++strict;
            else if(assistant::isEditTool(name)) editsStrict = false;
            check(tool.contains("input_schema") && tool["input_schema"].value("additionalProperties", true) == false, "A closed schema: " + name);
        }
        check(strict == 12 && names.size() == all.size() && editsStrict,
              std::string(audio ? "With" : "Without") + " the audio addon: " + std::to_string(all.size()) + " tools, " + std::to_string(strict) + " strict (the twelve edit tools: the API's limit)");
    }

    // ---- The live patch surveyed.
    auto text = run("survey_patch", {{"detail", "sources"}});
    check(has(text, "- " + synthName + "  [not a track]") && has(text, "Gate <- " + sequencerName + " (Seed 7)") && has(text, "the timeline has 11 tracks"),
          "The instrument, what plays it with its seed, and that it is no track: " + text);
    check(!has(text, "\n- " + sequencerName), "The sequencer is not a sound source");

    // ---- remove_cable.
    text = run("remove_cable", {{"node", synthName}, {"input", "Pitch"}}, true);
    check(has(text, "Its cabled inputs: Gate;"), "Nothing into Pitch: the cabled inputs are listed");
    run("remove_cable", {{"node", "Nope"}, {"input", "Gate"}}, true);
    text = run("remove_cable", {{"node", synthName}, {"input", "gate"}});
    check(!synth.gateIn->hasInConnection() && has(text, sequencerName + ".Gates"), "The cable into Gate is gone, and named: " + text);
    check(!has(run("survey_patch", {{"detail", "sources"}}), "Gate <- "), "The survey no longer shows it");
    check(sound.undo.size() == 1 && sound.undoAll(context) && synth.gateIn->hasInConnection() &&
          has(run("survey_patch", {{"detail", "sources"}}), "Gate <- " + sequencerName), "Undoing the request puts the cable back");
    run("remove_cable", {{"node", synthName}, {"input", "Gate"}});
    sound.beginRequest();

    // ---- set_lane_follow: in the request's undo step.
    auto stabs = [&]() -> ofxOceanodeTimelineLane& { return sequence->findTrack("timeline_track_5")->clips.front().lanes.front(); };
    const std::string original = model.sequenceToJson(*sequence).dump();
    check(stabs().pianoHarmony == 3 && stabs().pianoFollowAs == 0, "Stabs follow the chords in the preset");
    text = run("set_lane_follow", {{"track", "Stabs"}, {"clip", ""}, {"follow", "off"}});
    bool allOff = true;
    for(const auto& clip : sequence->findTrack("timeline_track_5")->clips) allOff &= clip.lanes.front().pianoHarmony == 0;
    check(allOff && has(text, "4 Piano Roll lanes no longer follow"), "Every clip of the track stops following: " + text);
    edits.tick();
    text = run("set_lane_follow", {{"track", "Stabs"}, {"clip", "1"}, {"follow", "scale"}});
    check(stabs().pianoHarmony == 3 && stabs().pianoFollowAs == 1 && !stabs().pianoNotes.front().harmonyRelative &&
          sequence->findTrack("timeline_track_5")->clips[1].lanes.front().pianoHarmony == 0, "One clip follows the scale, its notes to be placed anew; the others untouched");
    run("set_lane_follow", {{"track", "Drums"}, {"clip", ""}, {"follow", "chord"}}, true);   // a Drum Grid has no notes to follow
    run("set_lane_follow", {{"track", "Stabs"}, {"clip", ""}, {"follow", "sideways"}}, true);
    check(model.undoTimelineEdit(*sequence) && model.sequenceToJson(*sequence).dump() == original, "Both changes are one undo step");
    {
        // With no harmony written, following is refused.
        auto saved = sequence->harmony;
        sequence->harmony.chords.clear(); sequence->harmony.keys.clear();
        edits.beginRequest(&model, sequence, {});
        check(has(run("set_lane_follow", {{"track", "Stabs"}, {"clip", ""}, {"follow", "chord"}}, true), "Harmony track is empty"), "An empty Harmony track: write it first");
        sequence->harmony = saved;
        edits.beginRequest(&model, sequence, {});
    }

    // ---- create_timeline: a project with none gets one, and the request goes on in it.
    check(has(run("create_timeline", {{"name", ""}}), "already open") && model.allTimelines().size() == 1, "With a timeline open, nothing is made");
    {
        auto bareOwner = std::make_shared<ofxOceanodeContainer>(registry, types); bareOwner->setCanvasID("Canvas");
        auto& bare = ofxOceanodeTimeline::attach(*bareOwner);
        bare.setSchedulingEnabled(false);
        check(bare.allTimelines().empty(), "A hand-patched project: no timeline");
        assistant::LiveContext bareContext;
        bareContext.manager = &bare; bareContext.root = bareOwner.get();
        assistant::EditSession bareEdits;
        assistant::SoundSession bareSound;
        bareEdits.beginRequest(&bare, nullptr, {});
        bool isError = false;
        auto reply = assistant::runConvertTool("set_lane_follow", {{"track", "1"}, {"clip", ""}, {"follow", "off"}}, bareContext, bareEdits, bareSound, isError);
        check(isError && has(reply, "create_timeline"), "Without a timeline a writing tool says how to get one: " + reply);
        reply = assistant::runConvertTool("create_timeline", {{"name", "Song"}}, bareContext, bareEdits, bareSound, isError);
        check(!isError && bare.allTimelines().size() == 1, "create_timeline makes it: " + reply);
        if(!bare.allTimelines().empty()) {
            bareContext.ref = bare.allTimelines().front();   // (as the panel finds it for the next tool)
            auto* made = bare.findTimeline(bareContext.ref);
            check(made != nullptr && bareEdits.stepSequence == made, "The request goes on in the new timeline");
            reply = assistant::runConvertTool("create_timeline", {{"name", ""}}, bareContext, bareEdits, bareSound, isError);
            check(!isError && has(reply, "already open") && bare.allTimelines().size() == 1, "Asked again: nothing more is made");
        }
        ofxOceanodeScheduling::unregisterOwner(&bare);
    }

    // ---- What needs the app.
    check(has(run("add_generator_track", {{"node", synthName}, {"name", "Lead"}}, true), "No audio engine"), "A generator track needs the audio engine");
    check(has(run("tidy_canvas", {{"reason", "test"}}, true), "No canvas"), "Auto Layout needs a canvas");

    // ---- add_generator_track with a stand-in audio engine (what the real one does with the calls runs only in the app).
    {
        StandInEngine engine;
        auto& mixerPro = owner->createNode(std::make_unique<FakeSequencer>(), 2).getNodeModel();   // any node: the engine says it is the mixer
        auto& oldMixer = static_cast<OldMixer&>(owner->createNode(std::make_unique<OldMixer>(), 1).getNodeModel());
        auto& second = static_cast<FakeSynth&>(owner->createNode(std::make_unique<FakeSynth>(), 2).getNodeModel());
        const std::string secondName = second.getParameterGroup().getEscapedName(), oldName = oldMixer.getParameterGroup().getEscapedName();
        engine.mixer = &mixerPro;
        engine.strips[&synth] = 0;
        ofxOceanodeTimelineAudioGraph::setProvider(&engine);
        owner->connectConnection(*sequencer.gatesOut, *synth.gateIn);
        owner->connectConnection(*second.audioOut, *oldMixer.input);
        model.forgetChannelMemo();
        edits.beginRequest(&model, sequence, {});
        sound.beginRequest();
        const size_t tracksBefore = sequence->tracks.size();
        const std::string before = model.sequenceToJson(*sequence).dump();

        // A sound on a Mixer Pro strip, played by the sequencer: a track with no notes.
        text = run("add_generator_track", {{"node", synthName}, {"name", "Lead"}});
        const auto* lead = sequence->tracks.size() == tracksBefore + 1 ? &sequence->tracks.back() : nullptr;
        check(lead != nullptr && lead->name == "Lead" && lead->channelSource == synthName && lead->isChannelTrack() && lead->clips.empty() && lead->bindings.empty() &&
              model.channelNode(*lead) == &synth && synth.gateIn->hasInConnection() && has(text, "mixer strip 1") && engine.routedCalls == 0,
              "A channel track for the synth: no clips, nothing bound, the sequencer's cable kept: " + text);
        check(has(run("add_generator_track", {{"node", synthName}, {"name", "Again"}}, true), "already the track \"Lead\""), "Not twice");
        check(has(run("survey_patch", {{"detail", "sources"}}), synthName + "  [track \"Lead\"]"), "The survey shows it as a track");
        {
            // Saved and loaded: still the synth's track, still with nothing bound to its Gate (the generator keeps playing).
            const auto saved = model.sequenceToJson(*sequence);
            ofxOceanodeTimelineSequence copy;
            model.sequenceFromJson(copy, saved);
            const auto* again = copy.tracks.empty() ? nullptr : &copy.tracks.back();
            check(again != nullptr && again->channelSource == synthName && again->clips.empty() && again->bindings.empty(), "It survives a save and load as it was");
        }

        // A sound behind an older mixer: refused with the steps; after remove_cable it gets a strip of its own.
        text = run("add_generator_track", {{"node", secondName}, {"name", ""}}, true);
        check(has(text, "plays into " + oldName + " (input \"In 3\")") && has(text, "remove_cable(\"" + oldName + "\", \"In 3\")") && engine.routedCalls == 0,
              "Behind an older mixer: the steps to move it, nothing routed: " + text);
        run("remove_cable", {{"node", oldName}, {"input", "In 3"}});
        text = run("add_generator_track", {{"node", secondName}, {"name", "Pad"}});
        check(engine.routedCalls == 1 && sequence->tracks.size() == tracksBefore + 2 && sequence->tracks.back().channelSource == secondName && has(text, "The strip is new"),
              "Free of the old mixer: routed to a strip of its own and a track: " + text);

        // One undo step for the request's tracks; the removed cable comes back with the request's undo.
        check(model.undoTimelineEdit(*sequence) && model.sequenceToJson(*sequence).dump() == before, "Both tracks are one undo step");
        check(sound.undoAll(context) && oldMixer.input->hasInConnection(), "The cable into the old mixer is back");
        ofxOceanodeTimelineAudioGraph::setProvider(nullptr);
        model.forgetChannelMemo();
        edits.beginRequest(&model, sequence, {});
    }
    edits.enabled = false;
    check(has(run("remove_cable", {{"node", synthName}, {"input", "Gate"}}, true), "switched off"), "Edits off: refused");
    check(!has(run("survey_patch", {{"detail", "sources"}}), "switched off"), "Reading the patch is not an edit");

    if(failures > 0) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << "Assistant convert passed: live survey, create_timeline, remove_cable and its undo, set_lane_follow (one step), generator tracks with a stand-in engine, refusals.\n";
    return 0;
}
'''

if __name__ == '__main__':
    timeline = PRESET / 'timeline.json'
    if not timeline.exists():
        print(f'SKIP: {timeline} is not here (set OCEANODE_ASSISTANT_PRESET)')
        sys.exit(0)
    native.fixture.CASES = CASES.replace('PRESET_TIMELINE', json.dumps(str(timeline)))
    sources = [str(p) for p in (native.ADDON / 'src').rglob('*.cpp')]
    sources += ['src/Managers/ofxOceanodeScheduling.cpp', 'src/Controls/ofxOceanodeBaseController.cpp']
    includes = [native.ADDON / 'src', *sorted({p.parent for p in (native.ADDON / 'src').rglob('*.h')})]
    native.fixture.main(extra_sources=sources, extra_includes=includes)
