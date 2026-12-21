#!/usr/bin/env python3
"""The composition assistant's edit tools (src/Assistant/ofxOceanodeTimelineAssistantEdits.h).

Real timeline model (core's native headless fixture) loaded with OceanAudio's
future-garage demo, preset 68, and edited through the tools as the model
would call them:

- set_notes, set_drum_row (steps, hits, a row unrolled for one different bar
  and folded back, a new row), set_swing, set_harmony, set_key, add_clip,
  set_clip, remove_clip, set_loop, set_tempo, set_track_muted.
- Validation: a bad call changes nothing and says why.
- One undo step per request: several edits, one undo restores the timeline
  exactly; a user edit elsewhere in between ends the assistant's step (undo
  never takes the user's work); a user edit of the same part is refused.
- Scope: tracks and beats outside the request's selection are refused.
- Edits switched off: refused.

Skipped (exit 0, "SKIP") when the preset is not in the app's data folder.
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
#include "Assistant/ofxOceanodeTimelineAssistantEdits.h"
#include <chrono>
#include <fstream>

static int failures = 0;
static void check(bool condition, const std::string& message) {
    if(!condition) { std::cerr << "FAIL: " << message << "\n"; ++failures; }
}
static bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }
namespace assistant = ofxOceanodeTimelineAssistant;
using Json = nlohmann::json;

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
    check(sequence != nullptr, "The timeline loads");
    if(sequence == nullptr) return 1;

    assistant::LiveContext context;
    context.manager = &model;
    context.root = owner.get();
    context.ref = ref;
    assistant::EditSession session;
    auto run = [&](const std::string& name, const Json& input, bool expectError = false) {
        bool isError = false;
        const auto text = assistant::runEditTool(name, input, context, session, isError);
        if(isError != expectError) { std::cerr << "FAIL: " << name << (expectError ? " should have been refused: " : " was refused: ") << text << "\n"; ++failures; }
        std::cout << "--- " << name << (isError ? " [refused]" : "") << "\n" << text << "\n";
        return text;
    };
    auto dump = [&]() { return model.sequenceToJson(*sequence).dump(); };
    auto bass = [&]() -> ofxOceanodeTimelineLane& { return sequence->findTrack("timeline_track_3")->clips.front().lanes.front(); };
    auto drums = [&]() -> ofxOceanodeTimelineLane& { return sequence->findTrack("timeline_track_2")->clips.front().lanes.front(); };
    auto row = [&](const std::string& name) -> const ofxOceanodeTimelineDrumRow* {
        for(const auto& r : drums().drumRows) if(r.name == name) return &r;
        return nullptr;
    };

    // ---- Definitions: strict, every property required.
    {
        const auto tools = assistant::editToolDefinitions();
        check(tools.size() == 12, "Twelve edit tools");
        for(const auto& tool : tools) {
            check(tool.value("strict", false) && tool["input_schema"].value("additionalProperties", true) == false &&
                  tool["input_schema"]["required"].size() == tool["input_schema"]["properties"].size(),
                  "Strict schema: " + tool.value("name", std::string()));
            check(assistant::isEditTool(tool["name"].get<std::string>()), "Named an edit tool: " + tool.value("name", std::string()));
        }
        check(!assistant::isEditTool("get_state"), "Read tools are not edit tools");
    }

    const std::string original = dump();
    check(!model.canUndoTimelineEdit(*sequence), "Nothing to undo after a load");

    // ---- A request of several edits: one undo step.
    session.beginRequest(&model, sequence, {});
    const size_t bassNotes = bass().pianoNotes.size();
    auto text = run("set_notes", {{"track", "Bass"}, {"clip", ""}, {"from_beat", 0.0}, {"to_beat", 4.0},
                                  {"notes", "2.75 F#2 .3 v.9; 3.5 A2+C#3 .22 p.5"}});
    check(has(text, "Wrote 3 notes (replacing 2)") && has(text, "bar 1: 2.75 F#2 (.3 v.9) 3.5 A2+C#3 (.22 v.85 p.5)"), "set_notes: written and echoed bar by bar");
    check(has(text, "follows the harmony"), "set_notes: a following lane says so");
    check(bass().pianoNotes.size() == bassNotes + 1, "set_notes: the lane holds them");
    {
        bool found = false;
        for(const auto& n : bass().pianoNotes) found |= std::abs(n.startBeat - 3.5) < 1e-9 && n.pitch == 49 && std::abs(n.probability - 0.5f) < 1e-6;
        check(found, "set_notes: pitch, place and probability as written (C#3 = 49)");
    }
    check(assistant::contentSerial() > 0 && assistant::recordedSteps().size() == 1, "A step recorded for the editor's undo order");
    session.tick();
    text = run("set_drum_row", {{"track", "Drums"}, {"clip", ""}, {"row", "Snare"}, {"from_bar", 8}, {"to_bar", 8},
                                {"steps", ".... X... ..x. X.X."}, {"hits", "31.75 v.5 p.6"}, {"new_pad", 0}});
    check(row("Snare") != nullptr && std::abs(row("Snare")->length - 32.0) < 1e-9, "A different last bar: the row's pattern becomes the whole clip");
    check(has(text, "bars 1-7: .... X... .... X...") && has(text, "bar 8: .... X... ..x. X.X?"), "set_drum_row: the other bars keep playing as before: " + text);
    session.tick();
    text = run("set_swing", {{"track", "Drums"}, {"clip", ""}, {"amount", 0.15}, {"grid_beats", 0.25}});
    check(std::abs(drums().drumSwing - 0.15f) < 1e-6, "set_swing");
    check(assistant::recordedSteps().size() == 1, "Later edits of the request fold into its one step");
    check(model.canUndoTimelineEdit(*sequence), "The request can be undone");
    check(model.undoTimelineEdit(*sequence) && dump() == original, "One undo restores the timeline exactly");
    check(!model.canUndoTimelineEdit(*sequence), "It was one step");

    // ---- Rows: folded back to a short pattern; a new row; clearing.
    session.beginRequest(&model, sequence, {});
    run("set_drum_row", {{"track", "Drums"}, {"clip", ""}, {"row", "snare"}, {"from_bar", 8}, {"to_bar", 8}, {"steps", "X... .... X... ...."}, {"hits", ""}, {"new_pad", 0}});
    check(std::abs(row("Snare")->length - 32.0) < 1e-9, "Unrolled for bar 8");
    text = run("set_drum_row", {{"track", "Drums"}, {"clip", ""}, {"row", "pad 1"}, {"from_bar", 1}, {"to_bar", 8}, {"steps", ".... X... .... X..."}, {"hits", ""}, {"new_pad", 0}});
    check(std::abs(row("Snare")->length - 4.0) < 1e-9 && row("Snare")->steps.size() == 2, "The same bar everywhere: a one-bar pattern again");
    check(has(text, "every bar: .... X... .... X..."), "And it reads so");
    const size_t rows = drums().drumRows.size();
    text = run("set_drum_row", {{"track", "Drums"}, {"clip", ""}, {"row", "Clap"}, {"from_bar", 1}, {"to_bar", 8}, {"steps", ".... x... .... x..."}, {"hits", ""}, {"new_pad", 7}});
    check(drums().drumRows.size() == rows + 1 && row("Clap") != nullptr && row("Clap")->slot == 6 && std::abs(row("Clap")->length - 4.0) < 1e-9, "A new row on pad 7");
    run("set_drum_row", {{"track", "Drums"}, {"clip", ""}, {"row", "Clap"}, {"from_bar", 1}, {"to_bar", 8}, {"steps", ""}, {"hits", ""}, {"new_pad", 0}});
    check(row("Clap")->steps.empty(), "No steps and no hits: the row cleared");
    run("set_drum_row", {{"track", "Drums"}, {"clip", ""}, {"row", "Tom"}, {"from_bar", 1}, {"to_bar", 1}, {"steps", ""}, {"hits", ""}, {"new_pad", 4}}, true);
    run("set_drum_row", {{"track", "Drums"}, {"clip", ""}, {"row", "Tom"}, {"from_bar", 1}, {"to_bar", 1}, {"steps", ""}, {"hits", ""}, {"new_pad", 0}}, true);

    // ---- Validation: a bad call changes nothing.
    const std::string beforeBad = dump();
    text = run("set_notes", {{"track", "Bass"}, {"clip", ""}, {"from_beat", 0.0}, {"to_beat", 4.0}, {"notes", "1 F#2 .5; 6 A2 .5"}}, true);
    check(has(text, "beat 6") && dump() == beforeBad, "A note outside the range: refused whole");
    text = run("set_notes", {{"track", "Bass"}, {"clip", ""}, {"from_beat", 0.0}, {"to_beat", 4.0}, {"notes", "1 H2 .5"}}, true);
    check(has(text, "H2"), "A bad pitch is named");
    text = run("set_notes", {{"track", "Bass"}, {"clip", ""}, {"from_beat", 30.0}, {"to_beat", 36.0}, {"notes", ""}}, true);
    check(has(text, "beats 0-32"), "Past the clip: told what can be written");
    text = run("set_notes", {{"track", "Drums"}, {"clip", ""}, {"from_beat", 0.0}, {"to_beat", 4.0}, {"notes", ""}}, true);
    check(has(text, "set_drum_row"), "Notes on a Drum Grid: pointed at the right tool");
    text = run("set_drum_row", {{"track", "Drums"}, {"clip", ""}, {"row", "Snare"}, {"from_bar", 1}, {"to_bar", 1}, {"steps", "X.X."}, {"hits", ""}, {"new_pad", 0}}, true);
    check(has(text, "16 characters"), "Steps of the wrong length: told how many");
    text = run("set_notes", {{"track", "Nope"}, {"clip", ""}, {"from_beat", 0.0}, {"to_beat", 4.0}, {"notes", ""}}, true);
    check(has(text, "Tracks:") && has(text, "Bass"), "An unknown track: the tracks are listed");
    run("set_swing", {{"track", "Drums"}, {"clip", ""}, {"amount", 2.0}, {"grid_beats", 0.25}}, true);
    check(dump() == beforeBad, "Refusals changed nothing");

    // ---- Harmony and key.
    text = run("set_harmony", {{"chords", "16 Am7 8; 24 Gmaj7 4; 28 - 4"}});
    check(has(text, "beats 16-24 (bars 5-6): Am7") && has(text, "beats 24-28 (bars 7-7): Gmaj7") && !has(text, "beats 28-32"), "set_harmony: written, cut and removed: " + text);
    run("set_harmony", {{"chords", "0 Xyz 8"}}, true);
    text = run("set_key", {{"beat", 0.0}, {"key", "F# dorian"}});
    check(has(text, "key F# Dorian"), "set_key");
    run("set_key", {{"beat", 0.0}, {"key", "F# wobble"}}, true);

    // ---- Clips.
    session.tick();
    text = run("add_clip", {{"track", "Stabs"}, {"start_beat", 13.0}, {"length_beats", 3.0}, {"copy_from", ""}, {"name", "Fill"}});
    {
        const auto* stabs = sequence->findTrack("timeline_track_5");
        const ofxOceanodeTimelineClip* fill = nullptr;
        for(const auto& c : stabs->clips) if(c.name == "Fill") fill = &c;
        check(fill != nullptr && fill->startBeat == 13.0 && fill->durationBeats == 3.0 && !fill->lanes.empty() && fill->lanes.front().pianoNotes.empty() &&
              fill->lanes.front().type == ofxOceanodeTimelineLaneType::PianoRoll && !fill->lanes.front().pianoPitchBindingId.empty(),
              "add_clip: an empty clip with the track's lane and note bindings");
    }
    text = run("set_notes", {{"track", "Stabs"}, {"clip", "Fill"}, {"from_beat", 13.0}, {"to_beat", 16.0}, {"notes", "14.5 F#3+A3+C#4 .12 v.7"}});
    check(has(text, "bar 4: 2.5 F#3+A3+C#4 (.12 v.7)"), "Notes written into the new clip");
    run("add_clip", {{"track", "Stabs"}, {"start_beat", 12.0}, {"length_beats", 3.0}, {"copy_from", ""}, {"name", ""}}, true);
    text = run("set_clip", {{"track", "Stabs"}, {"clip", "Fill"}, {"start_beat", 13.0}, {"length_beats", 2.0}, {"muted", true}, {"chance", 0.5}});
    check(has(text, "beats 13-15, muted, chance .5"), "set_clip: " + text);
    run("remove_clip", {{"track", "Stabs"}, {"clip", "Fill"}});
    check(sequence->findTrack("timeline_track_5")->clips.size() == 4, "remove_clip");
    run("set_track_muted", {{"track", "Seq"}, {"muted", true}});
    check(sequence->findTrack("timeline_track_7")->muted, "set_track_muted");

    // ---- Loop and tempo.
    run("set_loop", {{"enabled", true}, {"from_beat", 0.0}, {"to_beat", 16.0}});
    check(sequence->play.loopEnabled && sequence->play.loopEndBeat == 16.0, "set_loop");
    run("set_tempo", {{"bpm", 134.0}});
    check(std::abs(owner->getTransportState().bpm - 134.0f) < 1e-3, "set_tempo");
    run("set_tempo", {{"bpm", 900.0}}, true);

    // ---- undo_last_change: the request's step, by the model.
    text = run("undo_last_change", {{"reason", "test"}});
    check(has(text, "Undone") && bass().pianoNotes.size() == bassNotes && row("Clap") == nullptr && !sequence->play.loopEnabled == false,
          "undo_last_change takes the request's timeline changes back");
    run("undo_last_change", {{"reason", "again"}}, true);

    // ---- The user edits while the assistant works.
    while(model.canUndoTimelineEdit(*sequence)) model.undoTimelineEdit(*sequence);
    const std::string clean = dump();
    session.beginRequest(&model, sequence, {});
    run("set_notes", {{"track", "Bass"}, {"clip", ""}, {"from_beat", 0.0}, {"to_beat", 4.0}, {"notes", "1 F#2 .5"}});
    // The user moves a Seq note (their own step).
    model.beginTimelineEdit(*sequence);
    sequence->findTrack("timeline_track_7")->clips.front().lanes.front().pianoNotes.front().pitch += 1;
    model.endTimelineEdit(*sequence);
    const std::string withUser = dump();
    session.tick();
    run("set_swing", {{"track", "Drums"}, {"clip", ""}, {"amount", 0.2}, {"grid_beats", 0.25}});
    check(model.undoTimelineEdit(*sequence) && dump() == withUser, "After a user edit elsewhere the assistant starts a new step: undo keeps the user's edit");
    // The user changes the Bass, the part the assistant is writing.
    model.beginTimelineEdit(*sequence);
    bass().pianoNotes.front().velocity = 0.33f;
    model.endTimelineEdit(*sequence);
    const std::string userBass = dump();
    text = run("set_notes", {{"track", "Bass"}, {"clip", ""}, {"from_beat", 4.0}, {"to_beat", 8.0}, {"notes", ""}}, true);
    check(has(text, "The user changed") && dump() == userBass, "A part the user changed meanwhile is refused: their edit wins");
    text = run("undo_last_change", {{"reason", "x"}}, true);
    check(has(text, "user has edited"), "And the model's undo will not take the user's edit");
    (void)clean;

    // ---- A solo to listen is not a conflict; followers re-voiced after a chord change stay in the one step.
    while(model.canUndoTimelineEdit(*sequence)) model.undoTimelineEdit(*sequence);
    {
        const std::string start = dump();
        session.beginRequest(&model, sequence, {});
        const auto t0 = std::chrono::steady_clock::now();
        run("set_notes", {{"track", "Bass"}, {"clip", ""}, {"from_beat", 0.0}, {"to_beat", 4.0}, {"notes", "1 F#2 .5"}});
        const auto ms = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count() / 1000.0;
        std::cout << "one set_notes call: " << ms << " ms (-O0)\n";
        model.setTrackSolo(*sequence, "timeline_track_3", true);
        session.tick();
        run("set_notes", {{"track", "Bass"}, {"clip", ""}, {"from_beat", 4.0}, {"to_beat", 8.0}, {"notes", "5 F#2 .5"}});
        check(assistant::recordedSteps().back() == sequence, "Soloing the track meanwhile is no conflict");
        model.setTrackSolo(*sequence, "timeline_track_3", false);
        run("set_harmony", {{"chords", "0 Am7 8"}});
        // (The next update: the timeline re-voices the followers, folded into the step.)
        model.beginTimelineEdit(*sequence);
        const int revoiced = model.reharmonize(*sequence);
        model.foldTimelineEdit(*sequence);
        check(revoiced > 0, "Followers re-voiced after the chord change");
        session.tick();
        session.tick();
        run("set_swing", {{"track", "Drums"}, {"clip", ""}, {"amount", 0.2}, {"grid_beats", 0.25}});
        check(session.unchangedSinceLastWrite(model, *sequence), "The panel's Undo sees the assistant's step as the latest");
        check(model.undoTimelineEdit(*sequence) && dump() == start && !model.canUndoTimelineEdit(*sequence),
              "Edits, a re-voicing and more edits: still one step, undone exactly");
    }

    // ---- Scope.
    assistant::EditScope scope;
    scope.trackIds = {"timeline_track_3"};
    scope.hasRange = true; scope.from = 0.0; scope.to = 16.0;
    session.beginRequest(&model, sequence, scope);
    const std::string scoped = dump();
    text = run("set_swing", {{"track", "Drums"}, {"clip", ""}, {"amount", 0.1}, {"grid_beats", 0.25}}, true);
    check(has(text, "outside this request's scope") && has(text, "Bass"), "A track outside the selection is refused");
    text = run("set_notes", {{"track", "Bass"}, {"clip", ""}, {"from_beat", 20.0}, {"to_beat", 24.0}, {"notes", ""}}, true);
    check(has(text, "outside this request's scope (beats 0-16)"), "Beats outside the selection are refused");
    run("set_loop", {{"enabled", true}, {"from_beat", 0.0}, {"to_beat", 8.0}}, true);
    run("set_harmony", {{"chords", "24 Em7 8"}}, true);
    check(dump() == scoped, "Nothing outside the scope changed");
    run("set_notes", {{"track", "Bass"}, {"clip", ""}, {"from_beat", 8.0}, {"to_beat", 12.0}, {"notes", "10.75 F#2 .25"}});
    run("set_harmony", {{"chords", "8 F#m7 8"}}, true);   // tracks selected: the harmony is outside

    // ---- Switched off.
    session.enabled = false;
    text = run("set_tempo", {{"bpm", 120.0}}, true);
    check(has(text, "switched off"), "Edits off: refused");

    if(failures > 0) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << "Assistant edits passed: notes, drum rows (unroll, fold, new row), swing, harmony, key, clips, loop, tempo, validation, "
                 "one undo step per request, user edits win, scope, switch.\n";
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
