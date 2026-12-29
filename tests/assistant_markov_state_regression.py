#!/usr/bin/env python3
"""The composition assistant on a song with Markov harmony (src/Assistant/ofxOceanodeTimelineAssistantState.h, ...Edits.h).

Loads OceanAudio's GENERATIVE_MUSIC/207--BOHREN_MARKOV (five 32-beat Markov
regions with the same 17 steps, lanes with Avoid repeats and Keep in range)
into the real timeline model and checks:

- The song state shows each region as a Markov region (steps, step length,
  jumps), prints identical steps once, and shows the lane options.
- set_harmony refuses to write over a region, and writes once the same call
  removes it whole.
- A Drum Grid hit's chance group is written by set_drum_row (g1) and shown.

Skipped (exit 0, "SKIP") when the preset is not in the app's data folder.
The summary is written to $TMPDIR/assistant_state_markov.txt for reading.
"""
import json
import os
import sys
from pathlib import Path

import attachment_regression as native

PRESET = Path(os.environ.get(
    'OCEANODE_ASSISTANT_MARKOV_PRESET',
    native.ADDON.parents[1] / 'apps/Playmodes/OceanAudio/bin/data/Presets/GENERATIVE_MUSIC/207--BOHREN_MARKOV'))
OUT = Path(os.environ.get('TMPDIR', '/tmp')) / 'assistant_state_markov.txt'

CASES = r'''
#include "ofxOceanodeTimeline.h"
#include "Assistant/ofxOceanodeTimelineAssistantEdits.h"
#include <fstream>

static int failures = 0;
static void check(bool condition, const std::string& message) {
    if(!condition) { std::cerr << "FAIL: " << message << "\n"; ++failures; }
}
static bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }
static size_t count(const std::string& text, const std::string& part) {
    size_t n = 0;
    for(size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + 1)) ++n;
    return n;
}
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
    std::ifstream file(PRESET_TIMELINE);
    ofJson json = ofJson::parse(file);
    model.fromJson(json);
    owner->setBpm(52.0f);
    const auto ref = model.allTimelines().front();
    auto* sequence = model.findTimeline(ref);
    check(sequence != nullptr && sequence->harmony.hasMarkov(), "The song and its Markov regions load");
    if(sequence == nullptr) return 1;

    assistant::SongInfo info;
    info.bpm = 52.0;
    info.gridBeats = json.value("masterGridBeats", 0.25);

    // ---- The state.
    const auto song = assistant::songSummary(*sequence, info);
    { std::ofstream out(SUMMARY_OUT); out << song; }
    std::cout << "song state: " << song.size() << " characters\n";
    check(has(song, "beats 0-32 (bars 1-8): MARKOV region, 17 steps, a chord every 4 beats, drawn as it plays"), "A region shown as Markov:\n" + song.substr(0, 1500));
    check(has(song, "      1 CmMaj9 -> 2 .75, 9 .25"), "A step with its jumps");
    check(count(song, "MARKOV region") == 5 && count(song, "same steps as the region at beat 0") == 4, "Identical steps printed once");
    check(!has(song, "beats 0-32 (bars 1-8): Cm"), "No placeholder chord");
    check(has(song, "followers re-voice to what is drawn"), "The note on followers");
    check(has(song, "avoid repeats"), "Avoid repeats shown");
    check(has(song, "kept in range "), "Keep in range shown");
    check(has(song, "(pitch up to 1 chord tone)"), "Mutation on the harmony's chord tones shown");
    const auto bars = assistant::barsDetail(*sequence, info, 32.0, 48.0);
    check(has(bars, "chord beats 32-64: MARKOV region, 17 steps"), "bars: the region by its header");

    // ---- set_harmony and the regions.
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
    const std::string original = model.sequenceToJson(*sequence).dump();
    session.beginRequest(&model, sequence, {});
    auto text = run("set_harmony", {{"chords", "0 Cm9 8"}}, true);
    check(has(text, "Markov region") && has(text, "\"0 - 32; ...\""), "Over a region: refused, with the way to replace it");
    run("set_harmony", {{"chords", "32 - 16"}}, true);   // part of a region: refused too
    check(model.sequenceToJson(*sequence).dump() == original, "A refusal changes nothing");
    text = run("set_harmony", {{"chords", "0 - 32; 0 Cm9 16; 16 Abmaj7 16"}});
    check(has(text, "beats 0-16 (bars 1-4): Cm9") && has(text, "beats 16-32 (bars 5-8): Abmaj7") &&
          has(text, "beats 32-64 (bars 9-16): MARKOV region"), "Removed whole, then written; the next region stays");

    // ---- Chance groups.
    text = run("set_drum_row", {{"track", "Brush"}, {"clip", ""}, {"row", "Tap"}, {"from_bar", 9}, {"to_bar", 9}, {"steps", ""},
                                {"hits", "33 v.8 p.5 g1; 33.5 v.6 p.5 g1"}, {"new_pad", 0}});
    const auto brush = assistant::barsDetail(*sequence, info, 32.0, 36.0);
    check(has(brush, "chance group 1 (a group's hits play together or not at all)") && has(brush, "33 v.8 p.5 g1;"), "A chance group written and shown:\n" + brush);
    run("set_drum_row", {{"track", "Brush"}, {"clip", ""}, {"row", "Tap"}, {"from_bar", 9}, {"to_bar", 9}, {"steps", ""},
                         {"hits", "33 g17"}, {"new_pad", 0}}, true);
    check(model.undoTimelineEdit(*sequence) && model.sequenceToJson(*sequence).dump() == original, "One undo restores the song");

    if(failures > 0) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << "Assistant Markov state passed: regions shown, identical steps once, lane options, set_harmony guard, chance groups.\n";
    return 0;
}
'''

if __name__ == '__main__':
    timeline = PRESET / 'timeline.json'
    if not timeline.exists():
        print(f'SKIP: {timeline} is not here (set OCEANODE_ASSISTANT_MARKOV_PRESET)')
        sys.exit(0)
    cases = CASES.replace('PRESET_TIMELINE', json.dumps(str(timeline))).replace('SUMMARY_OUT', json.dumps(str(OUT)))
    native.fixture.CASES = cases
    sources = [str(p) for p in (native.ADDON / 'src').rglob('*.cpp')]
    sources += ['src/Managers/ofxOceanodeScheduling.cpp', 'src/Controls/ofxOceanodeBaseController.cpp']
    includes = [native.ADDON / 'src', *sorted({p.parent for p in (native.ADDON / 'src').rglob('*.h')})]
    native.fixture.main(extra_sources=sources, extra_includes=includes)
