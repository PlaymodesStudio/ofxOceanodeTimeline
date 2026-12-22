#!/usr/bin/env python3
"""The composition assistant's graph and hearing tools
(src/Assistant/ofxOceanodeTimelineAssistantGraph.h, ...Hear.h).

Real timeline model with OceanAudio's preset 68 (skipped when it is absent):

- set_mute_track: a Mute track made with its targets and gaps, then updated
  (same track, new gaps), in the request's one undo step; bad targets and
  ranges refused whole. set_fx_track without effects: the track and its blocks.
- render with a stand-in audio addon that writes a file: the tool's result
  comes through its poll (as the agent loop asks it), with the measurements;
  analyze on the render's files; renders switched off refuse.
- propose_taste / propose_note queue what the panel shows; no duplicates.
- The tools that need the audio addon's graph (add_instrument, add_effect,
  add_return, adopt_as_track) refuse plainly without one. With one they run
  only in the app.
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
#include "Assistant/ofxOceanodeTimelineAssistantHear.h"
#include <fstream>

static int failures = 0;
static void check(bool condition, const std::string& message) {
    if(!condition) { std::cerr << "FAIL: " << message << "\n"; ++failures; }
}
static bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }
namespace assistant = ofxOceanodeTimelineAssistant;
using Json = nlohmann::json;

// Writes a 16-bit stereo file: a 1 kHz tone at -20 dBFS, one second.
static void writeTone(const std::string& path) {
    std::ofstream out(path, std::ios::binary);
    const uint32_t rate = 48000, frames = 48000, bytes = frames * 4;
    auto u32 = [&](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    auto u16 = [&](uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };
    out.write("RIFF", 4); u32(36 + bytes); out.write("WAVEfmt ", 8); u32(16); u16(1); u16(2); u32(rate); u32(rate * 4); u16(4); u16(16);
    out.write("data", 4); u32(bytes);
    for(uint32_t i = 0; i < frames; ++i) {
        const int16_t v = static_cast<int16_t>(3276.7 * std::sin(2.0 * 3.14159265358979 * 1000.0 * i / rate));
        u16(static_cast<uint16_t>(v)); u16(static_cast<uint16_t>(v));
    }
}

class FakeRenderer : public ofxOceanodeTimelineAssistantProvider {
public:
    std::string path; bool stems = false; int polls = 0; double in = 0, out = 0;
    bool startRender(const std::string&, double inBeat, double outBeat, double, float, bool withStems, const std::string& file, std::string&) override {
        path = file; stems = withStems; in = inBeat; out = outBeat; polls = 0;
        return true;
    }
    bool renderEnded(bool& ok, std::string& message) override {
        if(++polls < 3) return false;   // still rendering for two frames
        writeTone(path);
        if(stems) writeTone(path.substr(0, path.size() - 4) + "_Bass.wav");
        ok = true; message = "done";
        return true;
    }
};

int main(int, char**) {
    ofDisableDataPath(); ofSeedRandom();
    auto window = std::make_shared<ofAppNoWindow>(); ofGetMainLoop()->setCurrentWindow(window);
    auto registry = std::make_shared<ofxOceanodeNodeRegistry>();
    auto types = std::make_shared<ofxOceanodeTypesRegistry>();
    auto owner = std::make_shared<ofxOceanodeContainer>(registry, types); owner->setCanvasID("Canvas");
    auto& model = ofxOceanodeTimeline::attach(*owner);
    model.setSchedulingEnabled(false);
    { std::ifstream file(PRESET_TIMELINE); model.fromJson(ofJson::parse(file)); }
    owner->setBpm(132.0f);
    const auto ref = model.allTimelines().front();
    auto* sequence = model.findTimeline(ref);
    if(sequence == nullptr) { std::cerr << "FAIL: no timeline\n"; return 1; }

    assistant::LiveContext context;
    context.manager = &model; context.root = owner.get(); context.ref = ref;
    assistant::EditSession edits;
    assistant::SoundSession sound;
    assistant::HearSession hear;
    hear.folder = RENDER_FOLDER;
    assistant::Poll pending;
    const assistant::Defer defer = [&](assistant::Poll poll) { pending = std::move(poll); };
    // Runs a tool as the agent loop does: a deferred result is polled until it comes.
    auto finish = [&](std::string text, bool& isError) {
        int frames = 0;
        while(pending) {
            if(pending(text, isError)) pending = nullptr;
            else if(++frames > 2000000) { text = "never finished"; isError = true; pending = nullptr; }
        }
        return text;
    };
    auto graph = [&](const std::string& name, const Json& input, bool expectError = false) {
        bool isError = false;
        auto text = finish(assistant::runGraphTool(name, input, context, edits, sound, defer, isError), isError);
        if(isError != expectError) { std::cerr << "FAIL: " << name << (expectError ? " should have been refused: " : " was refused: ") << text << "\n"; ++failures; }
        std::cout << "--- " << name << (isError ? " [refused]" : "") << "\n" << text << "\n";
        return text;
    };
    auto hearTool = [&](const std::string& name, const Json& input, bool expectError = false) {
        bool isError = false;
        auto text = finish(assistant::runHearTool(name, input, context, hear, defer, isError), isError);
        if(isError != expectError) { std::cerr << "FAIL: " << name << (expectError ? " should have been refused: " : " was refused: ") << text << "\n"; ++failures; }
        std::cout << "--- " << name << (isError ? " [refused]" : "") << "\n" << text << "\n";
        return text;
    };
    auto dump = [&]() { return model.sequenceToJson(*sequence).dump(); };
    auto trackNamed = [&](const std::string& name) -> const ofxOceanodeTimelineTrack* {
        for(const auto& t : sequence->tracks) if(t.name == name) return &t;
        return nullptr;
    };

    // ---- Definitions.
    for(const auto& list : {assistant::graphToolDefinitions(), assistant::hearToolDefinitions(true)})
        for(const auto& tool : list)
            check(tool.value("strict", false) && tool["input_schema"]["required"].size() == tool["input_schema"]["properties"].size() &&
                  (assistant::isGraphTool(tool["name"].get<std::string>()) || assistant::isHearTool(tool["name"].get<std::string>())),
                  "Strict tool: " + tool.value("name", std::string()));
    check(assistant::graphToolDefinitions().size() == 7 && assistant::hearToolDefinitions(true).size() == 4 && assistant::hearToolDefinitions(false).size() == 2,
          "Seven graph tools; four hearing tools, two without an audio addon");

    // ---- A Mute track made, then updated, in one undo step.
    const std::string original = dump();
    const size_t tracks = sequence->tracks.size();
    edits.beginRequest(&model, sequence, {});
    auto text = graph("set_mute_track", {{"name", "Breaks"}, {"targets", "all except Solo, Drone"}, {"gaps", "7.5-8; 15-16"}});
    const auto* mute = trackNamed("Breaks");
    check(sequence->tracks.size() == tracks + 1 && mute != nullptr && mute->isMuteTrack && mute->muteAll && mute->muteTracks.size() == 2 &&
          mute->clips.size() == 1 && !mute->clips.front().lanes.empty() && mute->clips.front().lanes.front().multiGateRows.front().size() == 2,
          "A Mute track with its rule, a clip and two gaps");
    check(has(text, "Made Mute track") && has(text, "gaps (silent): 7.5-8 15-16") && has(text, "every channel track except Solo, Drone"), "It reads back: " + text);
    edits.tick();
    text = graph("set_mute_track", {{"name", "breaks"}, {"targets", "only Bass"}, {"gaps", "31-32"}});
    mute = trackNamed("Breaks");
    check(sequence->tracks.size() == tracks + 1 && mute != nullptr && !mute->muteAll && mute->muteTracks == std::vector<std::string>({"timeline_track_3"}) &&
          mute->clips.front().lanes.front().multiGateRows.front().size() == 1, "The same track updated: new targets, the gaps replaced");
    check(has(text, "Updated Mute track") && has(text, "targets: Bass"), "Updated: " + text);
    check(model.undoTimelineEdit(*sequence) && dump() == original, "Made and updated in one undo step");
    const std::string held = dump();
    graph("set_mute_track", {{"name", "Breaks"}, {"targets", "only Nope"}, {"gaps", "1-2"}}, true);
    graph("set_mute_track", {{"name", "Breaks"}, {"targets", "all"}, {"gaps", "8-7"}}, true);
    graph("set_mute_track", {{"name", "Bass"}, {"targets", "all"}, {"gaps", "1-2"}}, true);   // an instrument track's name
    check(dump() == held, "Refusals changed nothing");
    // An FX track with its blocks (its effects need the audio addon).
    edits.beginRequest(&model, sequence, {});
    text = graph("set_fx_track", {{"name", "Stutter"}, {"targets", "only Drums"}, {"effects", ""}, {"blocks", "14-16; 30-32"}});
    const auto* fx = trackNamed("Stutter");
    check(fx != nullptr && fx->isFxTrack && !fx->fxAll && fx->fxTracks.size() == 1 && has(text, "effect blocks: 14-16 30-32"), "An FX track with blocks: " + text);
    model.undoTimelineEdit(*sequence);

    // ---- Without the audio addon's graph: refused plainly.
    check(has(graph("add_instrument", {{"kind", "AnalogBox"}, {"name", "Sub"}}, true), "No audio engine"), "add_instrument needs the audio addon");
    check(has(graph("add_return", {{"name", "Hall"}}, true), "No audio engine"), "add_return needs it too");
    graph("add_effect", {{"track", "Bass"}, {"kind", "Filter4Pole"}}, true);
    text = graph("adopt_as_track", {{"node", ""}});
    check(has(text, "already a track") || has(text, "NOT TRACKS YET"), "adopt_as_track lists what there is: " + text);
    assistant::EditScope scope;
    scope.trackIds = {"timeline_track_3"};
    edits.beginRequest(&model, sequence, scope);
    check(has(graph("set_mute_track", {{"name", "M2"}, {"targets", "all"}, {"gaps", ""}}, true), "scope"), "Adding a track is outside a selection's scope");
    edits.beginRequest(&model, sequence, {});

    // ---- render: through its poll, measured; analyze; the switch.
    hear.rendersAllowed = true;
    check(has(hearTool("render", {{"from_bar", 5}, {"to_bar", 8}, {"stems", false}}, true), "No audio addon"), "No renderer: refused");
    hear.rendersAllowed = false;
    check(!hear.rendersAllowed, "Renders are off until the user allows them");
    hear.rendersAllowed = true;
    FakeRenderer renderer;
    ofxOceanodeTimelineAssistantProviders::setProvider(&renderer);
    text = hearTool("render", {{"from_bar", 5}, {"to_bar", 8}, {"stems", true}});
    check(renderer.polls >= 3 && !hear.rendering && renderer.in == 16.0 && renderer.out == 32.0, "The render asked for beats 16-32, polled until it ended");
    check(has(text, "RENDER of bars 5-8 (2 files") && has(text, "master: 1.00 s, stereo; loudness -20.0 LUFS") && has(text, "Bass: 1.00 s") &&
          has(text, "bar 5"), "Its measurements come back: " + text);
    check(hear.files.size() == 2, "The render's files are kept for analyze");
    text = hearTool("analyze", {{"file", "Bass"}, {"detail", "summary"}});
    check(has(text, "Bass: 1.00 s") && has(text, "mid 400-2k 0.0 dB"), "analyze on a stem");
    check(has(hearTool("analyze", {{"file", "master"}, {"detail", "onsets"}}), "ONSETS of master"), "analyze: onsets");
    check(has(hearTool("analyze", {{"file", "Nope"}, {"detail", "summary"}}, true), "Files: master; Bass;"), "An unknown file lists the files");
    hearTool("render", {{"from_bar", 9}, {"to_bar", 12}, {"stems", false}}, true);   // past the song's end
    hearTool("render", {{"from_bar", 4}, {"to_bar", 2}, {"stems", false}}, true);
    hear.rendersAllowed = false;
    check(has(hearTool("render", {{"from_bar", 1}, {"to_bar", 2}, {"stems", false}}, true), "switched off"), "Renders off: refused");

    // ---- Proposals.
    text = hearTool("propose_taste", {{"entry", "Snares: warm and short, never metallic."}});
    check(hear.proposals.size() == 1 && hear.proposals[0].kind == assistant::Proposal::Kind::Taste && has(text, "Taste"), "A taste line waits for the user");
    hearTool("propose_taste", {{"entry", "Snares: warm and short, never metallic."}});
    hearTool("propose_note", {{"subject", "AnalogBox"}, {"note", "Ladder4 below the note's pitch bends it flat by about a semitone."}});
    check(hear.proposals.size() == 2 && hear.proposals[1].subject == "AnalogBox", "No duplicate; a note with its subject");
    hearTool("propose_taste", {{"entry", ""}}, true);

    if(failures > 0) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << "Assistant graph and hearing passed: Mute and FX tracks (made, updated, one step), refusals, render through its poll, analyze, proposals.\n";
    return 0;
}
'''

if __name__ == '__main__':
    timeline = PRESET / 'timeline.json'
    if not timeline.exists():
        print(f'SKIP: {timeline} is not here (set OCEANODE_ASSISTANT_PRESET)')
        sys.exit(0)
    import tempfile
    with tempfile.TemporaryDirectory() as folder:
        cases = CASES.replace('PRESET_TIMELINE', json.dumps(str(timeline))).replace('RENDER_FOLDER', json.dumps(folder))
        native.fixture.CASES = cases
        sources = [str(p) for p in (native.ADDON / 'src').rglob('*.cpp')]
        sources += ['src/Managers/ofxOceanodeScheduling.cpp', 'src/Controls/ofxOceanodeBaseController.cpp']
        includes = [native.ADDON / 'src', *sorted({p.parent for p in (native.ADDON / 'src').rglob('*.h')})]
        native.fixture.main(extra_sources=sources, extra_includes=includes)
