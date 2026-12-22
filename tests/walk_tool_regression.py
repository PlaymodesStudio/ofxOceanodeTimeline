#!/usr/bin/env python3
"""The piano roll's Walk generator (src/Timeline/ofxOceanodeTimelineWalk.h) and set_generator kind "walk".

The real timeline with OceanAudio's preset 68 (skipped when it is absent):

- set_generator writes the settings and the walk writes the notes at once,
  in one undo step: inside the range, on the Harmony track's scale where
  each note falls, velocities between the softest and the loudest, no note
  past the clip's content; an unknown name is reported.
- A seed gives the same walk again; another seed another one. A named scale
  from its root.
- A chord changed under the clip: the walk is written again. Notes edited by
  hand are left alone.
- Seed 0: every repeat walks again, with its own number of notes, still on
  the harmony as it was written.
- Another generator on the lane is refused; off keeps the notes.

About three minutes (the fixture's build).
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
#include "Timeline/ofxOceanodeTimelineWalk.h"
#include <fstream>
#include <set>

static int failures = 0;
static void check(bool condition, const std::string& message) {
    if(!condition) { std::cerr << "FAIL: " << message << "\n"; ++failures; }
}
static bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }
namespace assistant = ofxOceanodeTimelineAssistant;
namespace theory = ofxOceanodeTimelineHarmonyTheory;
namespace walk = ofxOceanodeTimelineWalk;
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
    const auto ref = model.allTimelines().front();
    auto* sequence = model.findTimeline(ref);
    if(sequence == nullptr) { std::cerr << "FAIL: no timeline\n"; return 1; }
    ofxOceanodeTimelineRegisterPianoTool(walk::hooks());

    assistant::LiveContext context;
    context.manager = &model; context.root = owner.get(); context.ref = ref;
    assistant::EditSession edits;
    assistant::SoundSession sound;
    edits.beginRequest(&model, sequence, {});
    auto run = [&](const Json& input, bool expectError = false) {
        bool isError = false;
        const auto text = assistant::runConvertTool("set_generator", input, context, edits, sound, isError);
        if(isError != expectError) { std::cerr << "FAIL: set_generator" << (expectError ? " should have been refused: " : " was refused: ") << text << "\n"; ++failures; }
        std::cout << "--- set_generator" << (isError ? " [refused]" : "") << "\n" << text.substr(0, 400) << "\n";
        return text;
    };
    auto clipOf = [&]() -> ofxOceanodeTimelineClip& { return sequence->findTrack("timeline_track_5")->clips.front(); };   // Stabs
    auto lane = [&]() -> ofxOceanodeTimelineLane& { return clipOf().lanes.front(); };
    const double content = ofxOceanodeTimelineClipTime::sourceDuration(clipOf());
    const std::string original = model.sequenceToJson(*sequence).dump();
    ofxOceanodeTimelineHarmony scratch;
    auto heard = [&]() -> const ofxOceanodeTimelineHarmony& { return theory::sounding(sequence->harmony, scratch); };
    auto onScale = [&](const std::vector<ofxOceanodeTimelinePianoNote>& notes) {
        for(const auto& note : notes) {
            int root = 0;
            const auto steps = theory::followSteps(heard(), ofxOceanodeTimelineClipTime::sourceToTimelineBeat(clipOf(), note.startBeat, 0), 1, root);
            const int within = ((note.pitch - root) % 12 + 12) % 12;
            if(std::find(steps.begin(), steps.end(), within) == steps.end()) return false;
        }
        return !notes.empty();
    };
    auto starts = [](const std::vector<ofxOceanodeTimelinePianoNote>& notes) {
        std::vector<std::pair<long long, int>> out;
        for(const auto& n : notes) out.push_back({std::llround(n.startBeat * 960.0), n.pitch});
        return out;
    };

    // ---- The assistant sets it: the walk is written at once, in one undo step.
    auto text = run({{"track", "Stabs"}, {"clip", "1"}, {"kind", "walk"}, {"row", ""},
                     {"settings", "scale=harmony; minPitch=55; maxPitch=79; durations=0.25, 0.5, 0.5, 1; activity=1; silenceChance=0.2; minVel=0.3; maxVel=0.8; trills=off; seed=11; bogus=2"}});
    const auto first = lane().pianoNotes;
    {
        const auto st = walk::load(lane());
        bool inRange = true, velocities = true, inside = true;
        for(const auto& note : first) {
            inRange &= note.pitch >= 55 && note.pitch <= 79;
            velocities &= note.velocity >= 0.3f - 1e-4f && note.velocity <= 0.8f + 1e-4f;
            inside &= note.startBeat >= 0.0 && note.startBeat < content && note.startBeat + note.durationBeats <= content + 1e-6;
        }
        check(st.on && !st.pending && st.roll.seed == 11 && st.roll.walk.minPitch == 55 && st.roll.walk.durations.size() == 4 && !st.roll.trills,
              "The settings are read (range, lengths, trills off)");
        check(first.size() >= 4 && inRange && velocities && inside, "A walk of " + std::to_string(first.size()) + " notes: in range, between the softest and loudest, inside the clip");
        check(onScale(first), "Every note is on the scale sounding on the Harmony track where it falls");
        check(has(text, "ignored") && has(text, "bogus"), "The unknown name is reported");
        check(has(assistant::followName(lane()), "notes written by its Walk generator"), "The song's state says who writes the notes");
    }
    check(model.undoTimelineEdit(*sequence) && model.sequenceToJson(*sequence).dump() == original, "One undo step puts the clip back");
    edits.beginRequest(&model, sequence, {});

    // ---- A seed gives the same walk; another seed another one. A named scale from its root.
    run({{"track", "Stabs"}, {"clip", "1"}, {"kind", "walk"}, {"row", ""},
         {"settings", "scale=harmony; minPitch=55; maxPitch=79; durations=0.25, 0.5, 0.5, 1; activity=1; silenceChance=0.2; minVel=0.3; maxVel=0.8; trills=off; seed=11"}});
    check(starts(lane().pianoNotes) == starts(first), "The same seed and settings: the same walk");
    run({{"track", "Stabs"}, {"clip", "1"}, {"kind", "walk"}, {"row", ""}, {"settings", "seed=12"}});
    check(starts(lane().pianoNotes) != starts(first), "Another seed: another walk");
    run({{"track", "Stabs"}, {"clip", "1"}, {"kind", "walk"}, {"row", ""}, {"settings", "scale=minor pentatonic; root=2; trills=on; trillChance=0.6"}});
    {
        bool pentatonic = !lane().pianoNotes.empty();
        for(const auto& note : lane().pianoNotes) { const int within = ((note.pitch - 2) % 12 + 12) % 12; pentatonic &= within == 0 || within == 3 || within == 5 || within == 7 || within == 10; }
        check(pentatonic, "A named scale: every note on D minor pentatonic");
    }

    // ---- The harmony changes under it: the walk is written again. Notes edited by hand are left alone.
    run({{"track", "Stabs"}, {"clip", "1"}, {"kind", "walk"}, {"row", ""}, {"settings", "scale=harmony; seed=11"}});
    {
        const auto before = lane().pianoNotes;
        for(auto& chord : sequence->harmony.chords) chord.root += 1;
        check(model.refreshPianoTools(*sequence) > 0 && onScale(lane().pianoNotes), "A chord changed: the walk is written again, on the new harmony");
        lane().pianoNotes.front().pitch += 1;   // by hand
        const auto edited = starts(lane().pianoNotes);
        for(auto& chord : sequence->harmony.chords) chord.root += 2;
        model.refreshPianoTools(*sequence);
        check(starts(lane().pianoNotes) == edited, "Notes changed by hand are not written over");
        edits.beginRequest(&model, sequence, {});
    }

    // ---- Seed 0: every repeat walks again, with its own number of notes, on the harmony as it was written.
    run({{"track", "Stabs"}, {"clip", "1"}, {"kind", "walk"}, {"row", ""}, {"settings", "seed=0; trills=off"}});
    {
        check(walk::rerolls(lane()) && ofxOceanodeTimelinePianoToolRerolls(lane()), "Seed 0: each repeat is rolled");
        std::set<size_t> counts;
        std::set<std::vector<std::pair<long long, int>>> walks;
        bool inScale = true;
        for(int64_t repeat = 0; repeat < 10; ++repeat) {
            std::vector<ofxOceanodeTimelinePianoNote> played;
            if(!model.pianoRepeatNotes(*sequence, "timeline_track_5", clipOf().id, lane().id, repeat, played)) continue;
            counts.insert(played.size());
            walks.insert(starts(played));
            inScale &= played.empty() || onScale(played);
        }
        check(walks.size() > 5, "Repeats are different walks (" + std::to_string(walks.size()) + " in 10)");
        check(counts.size() > 1, "With different numbers of notes (" + std::to_string(counts.size()) + " counts)");
        check(inScale, "Each on the scale sounding where its notes fall");
    }

    // ---- Another generator on the lane; off.
    {
        auto& other = sequence->findTrack("timeline_track_5")->clips[1].lanes.front();
        other.pianoToolState = {{"Arpeggiator", {{"on", true}}}};
        edits.beginRequest(&model, sequence, {});
        check(has(run({{"track", "Stabs"}, {"clip", "2"}, {"kind", "walk"}, {"row", ""}, {"settings", ""}}, true), "Arpeggiator"), "A lane the Arp writes is refused");
        other.pianoToolState = ofJson();
        edits.beginRequest(&model, sequence, {});
    }
    const size_t kept = lane().pianoNotes.size();
    text = run({{"track", "Stabs"}, {"clip", "1"}, {"kind", "off"}, {"row", ""}, {"settings", ""}});
    check(!walk::present(lane()) && lane().pianoNotes.size() == kept && has(text, "ordinary notes"), "Off: the notes stay, the generator is gone");

    if(failures > 0) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << "Walk generator passed: set_generator in one undo step, range and harmony, seeds, a named scale, following a changed chord, hand edits kept, seed 0 walks per repeat, refusals, off.\n";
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
