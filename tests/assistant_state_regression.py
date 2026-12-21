#!/usr/bin/env python3
"""The composition assistant's song state (src/Assistant/ofxOceanodeTimelineAssistantState.h).

Loads a real song, the future-garage demo preset 68 of OceanAudio
(Presets/DEBUG/68--FUTURE_GARAGE_revfix/timeline.json), into the real timeline
model (core's native headless fixture) and checks what get_state gives a
model to read:

- The whole song fits the phase-1 gate (about 5k tokens, with the mixer):
  the timeline part stays under STATE_CHAR_BUDGET characters, a budget
  calibrated against the API's token counter (docs/assistant.md).
- Its content: tempo, harmony with numerals, every track by name and kind,
  Drum Grid rows as steps, notes as MIDI names with their repeat, the Mute
  track's gaps and targets.
- The drill-downs: bars 5-8 bar by bar, one track in full, track lookup and
  bar parsing.

The preset lives in the app's data folder, outside git: the test is skipped
(exit 0, "SKIP") when it is not there. OCEANODE_ASSISTANT_PRESET names another
folder. The summary is written to $TMPDIR/assistant_state_68.txt for reading.
"""
import json
import os
import sys
from pathlib import Path

import attachment_regression as native

PRESET = Path(os.environ.get(
    'OCEANODE_ASSISTANT_PRESET',
    native.ADDON.parents[1] / 'apps/Playmodes/OceanAudio/bin/data/Presets/DEBUG/68--FUTURE_GARAGE_revfix'))
# Measured 2026-12-21 with the API's count_tokens (claude-opus-5-5): this notation runs about
# 1.77 characters a token; preset 68's whole first message (context, this state and the mixer,
# 6979 characters) is 3947 tokens. 6500 characters here (~3.7k tokens) plus the mixer's 2500
# (tools/assistant/mixer_state_test.py in the SC addon, ~1.4k) keeps a song near the 5k-token gate.
STATE_CHAR_BUDGET = 6500
OUT = Path(os.environ.get('TMPDIR', '/tmp')) / 'assistant_state_68.txt'

CASES = r'''
#include "ofxOceanodeTimeline.h"
#include "Assistant/ofxOceanodeTimelineAssistantState.h"
#include "Assistant/ofxOceanodeTimelineAssistantTools.h"
#include <chrono>
#include <fstream>

static int failures = 0;
static void check(bool condition, const std::string& message) {
    if(!condition) { std::cerr << "FAIL: " << message << "\n"; ++failures; }
}
static bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }
namespace assistant = ofxOceanodeTimelineAssistant;

// A node with one parameter of each kind get_node lists.
class FakeSynth : public ofxOceanodeNodeModel {
public:
    FakeSynth() : ofxOceanodeNodeModel("Fake Synth") {}
    ofParameter<float> cutoff; ofParameter<int> voices; ofParameter<bool> drone;
    ofParameter<std::vector<float>> pitch; ofParameter<std::string> label;
    void setup() override {
        addParameter(cutoff.set("Cutoff", 64.0f, 20.0f, 135.0f));
        addParameter(voices.set("Voices", 4, 1, 16));
        addParameter(drone.set("Drone", false));
        addParameter(pitch.set("Pitch", {42.0f, 51.0f}, {0.0f}, {127.0f}));
        addParameter(label.set("Label", "bass"));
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

    std::ifstream file(PRESET_TIMELINE);
    ofJson json = ofJson::parse(file);
    model.fromJson(json);
    const auto refs = model.allTimelines();
    check(!refs.empty(), "The preset's timeline loads");
    if(refs.empty()) return 1;
    const auto* sequence = model.findTimeline(refs.front());
    check(sequence != nullptr && sequence->tracks.size() >= 10, "Its tracks load");
    if(sequence == nullptr) return 1;

    assistant::SongInfo info;
    info.bpm = 132.0;
    info.numerator = json["timeSignature"]["numerator"].get<int>();
    info.denominator = json["timeSignature"]["denominator"].get<int>();
    info.gridBeats = json.value("masterGridBeats", 0.25);

    const auto timed = std::chrono::steady_clock::now();
    const auto song = assistant::songSummary(*sequence, info);
    std::cout << "song state built in " << std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - timed).count()
              << " us (-O0)\n";
    { std::ofstream out(SUMMARY_OUT); out << song; }
    std::cout << "song state: " << song.size() << " characters\n";
    check(song.size() <= CHAR_BUDGET, "The song fits the budget: " + std::to_string(song.size()) + " > " + std::to_string(CHAR_BUDGET));

    // Tempo, length, loop.
    check(has(song, "SONG 132 BPM, 4/4, 32 beats (8 bars)") && has(song, "loop beats 0-32"), "Tempo, metre, length and loop");
    // Harmony: symbols and numerals, bars.
    check(has(song, "key F# Minor") && has(song, "F#m7 (i7)") && has(song, "Em7") && has(song, "Gmaj7") && has(song, "(bars 7-8)"),
          "Harmony with key, symbols, numerals and bars");
    // Every track by name, in order, with its kind.
    for(const auto& track : sequence->tracks)
        check(has(song, "- " + track.name + "  {" + track.id + "}"), "Track listed: " + track.name);
    check(has(song, "{timeline_track_mute} Mute track") && has(song, "targets: every channel track except"), "The Mute track and its targets");
    check(has(song, "gaps (silent): 7.75-8 15.5-16"), "The Mute track's gaps as beat ranges");
    // Drum Grid: rows as steps, swing.
    check(has(song, "Drum Grid:"), "Drum Grid present");
    check(has(song, "Kick [pad 1"), "The kick row with its pad");
    check(has(song, "Snare [pad 1, pattern 4 beats] every bar: .... X... .... X..."), "A one-bar row: every bar, steps grouped by beat");
    check(has(song, "Rev Snare [pad 10, pattern 32 beats] hits at beat 26.6(x)"), "A sparse row lists its hits");
    check(has(song, "Kick [pad 1, pattern 32 beats] bars 1,3,5,7,8: X... .... ..x. .... | bars 2,4,6: X... ...x ..x. ...."), "Identical bars of a long row grouped");
    check(has(song, "X") && has(song, "steps of .25 beat"), "Rows as steps on the grid");
    // Notes: MIDI names, following the harmony, a repeat found.
    check(has(song, "follows harmony (as bass)") && has(song, "F#"), "Bass notes follow the harmony as bass, MIDI names");
    check(has(song, "repeats every") || has(song, "rhythm repeats every"), "A repeat found in some part");
    check(has(song, "instrument: analogBox (SC_analogBox_1 in Macro 1 / Macro 1)"), "The instrument named from its node without the live patch");

    // Bars 5-8 in detail: the chords there, notes bar by bar.
    const auto bars = assistant::barsDetail(*sequence, info, 16.0, 32.0);
    check(has(bars, "BARS 5-8 (beats 16-32") && has(bars, "chord beats 16-24: Em7") && has(bars, "bar 5:") && has(bars, "bar 8:"),
          "Bars 5-8: their chords and notes bar by bar");
    check(!has(bars, "bar 4:"), "Bars 5-8: nothing from before");
    { std::ofstream out(SUMMARY_OUT, std::ios::app); out << "\n\n=== get_state(bars 5-8) ===\n" << bars; }

    // One track in full.
    const auto* bass = assistant::findTrack(*sequence, "bass");
    check(bass != nullptr && bass->name == "Bass", "Track found by name, any case");
    check(assistant::findTrack(*sequence, "1") == &sequence->tracks.front(), "Track found by position");
    check(assistant::findTrack(*sequence, "timeline_track_mute") != nullptr, "Track found by id");
    if(bass != nullptr) {
        const auto detail = assistant::trackDetail(*sequence, *bass, info, 0.0, 32.0);
        check(has(detail, "bar 1:") && has(detail, "targets:"), "A track in full: its notes bar by bar and its targets");
        { std::ofstream out(SUMMARY_OUT, std::ios::app); out << "\n\n=== get_track(Bass) ===\n" << detail; }
    }

    // Chords whose notes end apart, and mutation only where a note has it.
    check(has(song, "0 F#3(16)+C#4(16)+E4(24)+F#4(16)+A4(16)"), "A chord's notes of different lengths: each its own");
    check(!has(song, "may mutate") && !has(song, "mutation on"), "No mutation shown where no note has any");

    // get_node's generic listing: values and ranges of a real node.
    {
        FakeSynth synth;
        synth.setup();
        const auto text = assistant::genericNode(synth, "Macro 1");
        check(has(text, "Cutoff = 64  [20 .. 135]") && has(text, "Voices = 4  [1 .. 16]") && has(text, "Drone = off") &&
              has(text, "Pitch = [42, 51]  [0 .. 127]") && has(text, "Label = \"bass\"") && has(text, " in Macro 1"),
              "get_node lists a node's values and ranges:\n" + text);
    }

    // Bars as text.
    double from = 0, to = 0;
    check(assistant::parseBars("bars 5-8", info, 32.0, from, to) && from == 16.0 && to == 32.0, "bars 5-8");
    check(assistant::parseBars("3", info, 32.0, from, to) && from == 8.0 && to == 12.0, "bar 3");
    check(assistant::parseBars("", info, 32.0, from, to) && from == 0.0 && to == 32.0, "everything");
    check(!assistant::parseBars("eight", info, 32.0, from, to), "unreadable bars refused");

    // Formatting.
    check(assistant::noteName(60) == "C4" && assistant::noteName(42) == "F#2", "Note names (C4 = 60)");
    check(assistant::num(2.75) == "2.75" && assistant::shortNum(0.25) == ".25" && assistant::num(4.0) == "4", "Numbers");

    if(failures > 0) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << "Assistant state passed: song summary within budget, harmony, tracks, drum steps, notes, Mute track, bars 5-8, one track, lookups.\n";
    return 0;
}
'''

if __name__ == '__main__':
    timeline = PRESET / 'timeline.json'
    if not timeline.exists():
        print(f'SKIP: {timeline} is not here (set OCEANODE_ASSISTANT_PRESET)')
        sys.exit(0)
    cases = CASES.replace('PRESET_TIMELINE', json.dumps(str(timeline)))
    cases = cases.replace('SUMMARY_OUT', json.dumps(str(OUT))).replace('CHAR_BUDGET', f'size_t({STATE_CHAR_BUDGET})')
    native.fixture.CASES = cases
    sources = [str(p) for p in (native.ADDON / 'src').rglob('*.cpp')]
    sources += ['src/Managers/ofxOceanodeScheduling.cpp', 'src/Controls/ofxOceanodeBaseController.cpp']
    includes = [native.ADDON / 'src', *sorted({p.parent for p in (native.ADDON / 'src').rglob('*.h')})]
    native.fixture.main(extra_sources=sources, extra_includes=includes)
