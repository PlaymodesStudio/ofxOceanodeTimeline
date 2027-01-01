#!/usr/bin/env python3
"""The piano roll's Random generator (src/Timeline/ofxOceanodeTimelineRandomNotes.h).

Pure draws first, then the real timeline with OceanAudio's preset 68 (that
part is skipped when the preset is absent):

- Events fill the content: keys in the range (and on a named scale), as many
  notes as Voices per event, lengths inside Length / Divide, whole Grid steps
  with a grid, rests about as often as asked.
- Note handles: a value per event inside its range, the same on every note
  of the event.
- Only plain notes are written (a level shape is the lane's, as it plays).
- A seed gives the same draws again, another seed others.
- Settings written from outside ("pending") become notes at the next
  refresh; notes edited by hand are left alone.
- Seed 0 on a playing lane: every repeat is drawn again and plays whole
  (handle values included), also when it has as many notes as
  written.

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
#include "Timeline/ofxOceanodeTimelineRandomNotes.h"
#include <fstream>
#include <set>

static int failures = 0;
static void check(bool condition, const std::string& message) {
    if(!condition) { std::cerr << "FAIL: " << message << "\n"; ++failures; }
}
namespace rnd = ofxOceanodeTimelineRandomNotes;
using Notes = std::vector<ofxOceanodeTimelinePianoNote>;

// The notes of each event (same start), slides apart.
struct Event { double start = 0.0; Notes notes, slides; };
static std::vector<Event> events(const Notes& notes) {
    std::vector<Event> out;
    for(const auto& n : notes) {
        if(n.slide) { if(!out.empty()) out.back().slides.push_back(n); continue; }
        if(out.empty() || std::abs(out.back().start - n.startBeat) > 1e-9) { out.emplace_back(); out.back().start = n.startBeat; }
        out.back().notes.push_back(n);
    }
    return out;
}
static std::string print(const Notes& notes) {
    std::string out;
    for(const auto& n : notes) out += std::to_string(std::llround(n.startBeat * 9600.0)) + ":" + std::to_string(n.pitch) + (n.slide ? "s " : " ");
    return out;
}

int main(int, char**) {
    ofDisableDataPath(); ofSeedRandom();
    auto window = std::make_shared<ofAppNoWindow>(); ofGetMainLoop()->setCurrentWindow(window);

    // ---- Keys, voices, lengths.
    {
        rnd::Roll roll;
        roll.minPitch = 32; roll.maxPitch = 48; roll.voices = 3;
        roll.lengthMin = 1.0f; roll.lengthMax = 8.0f; roll.divideMin = 1.0f; roll.divideMax = 8.0f;
        roll.seed = 7;
        const auto notes = rnd::generate(roll, 256.0, {}, 1);
        const auto evs = events(notes);
        check(evs.size() > 30, "Events fill the content (" + std::to_string(evs.size()) + ")");
        bool keys = true, voices = true, lengths = true, legato = true;
        std::set<int> used;
        for(size_t e = 0; e < evs.size(); ++e) {
            voices &= evs[e].notes.size() == 3;
            for(const auto& n : evs[e].notes) { keys &= n.pitch >= 32 && n.pitch <= 48; used.insert(n.pitch); }
            const double length = evs[e].notes.front().durationBeats;
            if(e + 1 < evs.size()) {
                lengths &= length >= 1.0 / 8.0 - 1e-6 && length <= 8.0 + 1e-6;
                legato &= std::abs(evs[e].start + length - evs[e + 1].start) < 1e-6;
            }
        }
        check(keys, "Every key inside the range");
        check(used.size() > 12, "Most keys of the range come up (" + std::to_string(used.size()) + " of 17)");
        check(voices, "Each event plays Voices notes");
        check(lengths, "Lengths inside Length / Divide");
        check(legato, "With gate 1 each event runs into the next");
        check(notes.back().startBeat + notes.back().durationBeats <= 256.0 + 1e-6, "No note past the content");
        check(print(notes) == print(rnd::generate(roll, 256.0, {}, 99)), "A seed gives the same draws, whatever the salt");
        roll.seed = 8;
        check(print(notes) != print(rnd::generate(roll, 256.0, {}, 1)), "Another seed, other draws");
        roll.seed = 0;
        check(print(rnd::generate(roll, 256.0, {}, 1)) != print(rnd::generate(roll, 256.0, {}, 2)), "Seed 0: the salt decides");
    }
    // ---- The content's end: a stub shorter than any drawable length joins the event before.
    {
        rnd::Roll roll;
        roll.lengthMin = roll.lengthMax = 4.0f;
        auto evs = events(rnd::generate(roll, 10.0, {}, 1));
        check(evs.size() == 2 && std::abs(evs[1].start - 4.0) < 1e-9 && std::abs(evs[1].notes.front().durationBeats - 6.0) < 1e-9, "A 2-beat stub after 4-beat events: the last event runs to the end");
        roll.lengthMin = 1.0f;   // (now a 2-beat event could be drawn: it stays)
        roll.lengthMax = 1.0f; roll.divideMin = roll.divideMax = 1.0f;
        evs = events(rnd::generate(roll, 2.5, {}, 1));
        check(evs.size() == 2 && std::abs(evs[1].notes.front().durationBeats - 1.5) < 1e-9, "And never an event shorter than the shortest");
        roll.lengthMin = 0.25f; roll.lengthMax = 4.0f;
        evs = events(rnd::generate(roll, 64.0, {}, 3));
        check(std::abs(evs.back().start + evs.back().notes.front().durationBeats - 64.0) < 1e-6 && evs.back().notes.front().durationBeats >= 0.25 - 1e-9, "The last event ends with the content");
    }
    // ---- Chords of different sizes; voices each on a line of their own.
    {
        rnd::Roll roll;
        roll.minPitch = 36; roll.maxPitch = 96; roll.lengthMin = 1.0f; roll.lengthMax = 1.0f; roll.voices = 8; roll.voicesMin = 3; roll.seed = 5;
        const auto evs = events(rnd::generate(roll, 400.0, {}, 1));
        std::set<size_t> sizes;
        for(const auto& e : evs) sizes.insert(e.notes.size());
        check(*sizes.begin() >= 3 && *sizes.rbegin() <= 8 && sizes.size() >= 5, "Each event draws its number of notes between Fewest and Voices (" + std::to_string(sizes.size()) + " sizes)");
        roll.voicesMin = 0;
        for(const auto& e : events(rnd::generate(roll, 40.0, {}, 1))) check(e.notes.size() == 8, "Fewest 0: always Voices");
        roll.voices = 4; roll.lines = 1; roll.lengthMin = 0.5f; roll.lengthMax = 3.0f;
        const auto notes = rnd::generate(roll, 200.0, {}, 1);
        std::set<long long> starts;
        double sounding = 0.0;
        bool sorted = true;
        for(size_t n = 0; n < notes.size(); ++n) {
            starts.insert(std::llround(notes[n].startBeat * 960.0)); sounding += notes[n].durationBeats;
            sorted &= n == 0 || notes[n].startBeat >= notes[n - 1].startBeat - 1e-9;
        }
        check(starts.size() > notes.size() * 3 / 4, "Lines: the voices start on their own (" + std::to_string(starts.size()) + " starts of " + std::to_string(notes.size()) + " notes)");
        check(std::abs(sounding - 4 * 200.0) < 1.0, "Each line fills the content");
        check(sorted, "In order of start");
        check(print(notes) == print(rnd::generate(roll, 200.0, {}, 77)), "Lines: a seed gives the same draws");
        ofJson json = rnd::settingsToJson(roll);
        rnd::Roll back; rnd::settingsFromJson(json, back);
        check(back.lines == 1 && back.voicesMin == 0 && back.voices == 4, "Saved and read");
    }
    // ---- Grid, rests, a named scale.
    {
        rnd::Roll roll;
        roll.minPitch = 48; roll.maxPitch = 84; roll.lengthMin = 0.2f; roll.lengthMax = 1.9f; roll.grid = 0.5f; roll.restChance = 0.5f;
        roll.scaleMode = rnd::ScaleNamed; roll.scaleName = "major"; roll.root = 2; roll.gate = 0.5f;
        const auto notes = rnd::generate(roll, 400.0, {}, 1);
        bool grid = true, scale = true, gate = true;
        const std::set<int> dMajor = {2, 4, 6, 7, 9, 11, 1};
        double sounding = 0.0;
        for(const auto& n : notes) {
            grid &= std::abs(n.startBeat / 0.5 - std::round(n.startBeat / 0.5)) < 1e-6;
            scale &= dMajor.count(n.pitch % 12) > 0;
            gate &= std::abs(n.durationBeats / 0.25 - std::round(n.durationBeats / 0.25)) < 1e-6;
            sounding += n.durationBeats * 2.0;
        }
        check(grid, "With a grid every event starts on it");
        check(scale, "A named scale from its root");
        check(gate, "Gate 0.5: notes half their event");
        check(sounding > 400.0 * 0.3 && sounding < 400.0 * 0.7, "About half the events rest (" + std::to_string(sounding / 400.0) + " play)");
    }
    // ---- Handles: a value per event inside its range, the same on every note of the event. Plain notes only.
    {
        rnd::Roll roll;
        roll.voices = 4; roll.lengthMin = 4.0f; roll.lengthMax = 24.0f; roll.minVel = 0.5f; roll.maxVel = 0.9f;
        roll.handles["cut"] = {0.2f, 0.4f};
        roll.handles["fm"] = {0.9f, 0.9f};
        const auto notes = rnd::generate(roll, 4000.0, {}, 1);
        const auto evs = events(notes);
        bool handles = true, shared = true, plain = true, velocity = true;
        std::set<long long> cuts;
        for(const auto& n : notes) plain &= !n.slide;
        for(const auto& e : evs) {
            const auto& first = e.notes.front();
            for(const auto& n : e.notes) {
                handles &= n.expression.count("cut") && n.expression.at("cut") >= 0.2f && n.expression.at("cut") <= 0.4f && std::abs(n.expression.at("fm") - 0.9f) < 1e-6f;
                shared &= n.expression == first.expression && n.velocity == first.velocity;
                velocity &= n.velocity >= 0.5f && n.velocity <= 0.9f;
            }
            cuts.insert(std::llround(first.expression.at("cut") * 1e6));
        }
        check(plain, "Only plain notes: no slides");
        check(handles, "Handle values inside their ranges");
        check(shared, "One value and one velocity per event, on all its notes");
        check(velocity, "Velocities inside their range");
        check(cuts.size() > evs.size() / 2, "Another value each event");
    }
    // ---- Settings from outside; hand edits.
    {
        ofxOceanodeTimelineLane lane;
        lane.type = ofxOceanodeTimelineLaneType::PianoRoll;
        lane.expressionIds = {"cut"};
        lane.pianoToolState = {{rnd::kKey, {{"on", true}, {"pending", true},
            {"settings", {{"minPitch", 60}, {"maxPitch", 62}, {"lengthMin", 1}, {"lengthMax", 1}, {"seed", 3}, {"handles", {{"cut", {0.5, 0.6}}, {"gone", {0, 1}}}}, {"nonsense", 1}}}}}};
        std::set<int> none;
        ofxOceanodeTimelinePianoToolContext context{lane, none, 16.0};
        check(rnd::stale(context), "Pending settings are stale");
        rnd::refresh(context);
        check(lane.pianoNotes.size() == 16, "The refresh writes the notes (" + std::to_string(lane.pianoNotes.size()) + ")");
        const auto st = rnd::load(lane);
        check(!st.pending && st.roll.handles.size() == 1 && st.roll.handles.count("cut"), "Only the lane's handles are kept");
        check(lane.pianoToolState[rnd::kKey].value("unknown", std::vector<std::string>{}) == std::vector<std::string>{"nonsense"}, "An unknown name is reported");
        check(!rnd::stale(context), "Then nothing to do");
        // Seed 0: two lanes with the same settings draw on their own.
        {
            ofxOceanodeTimelineLane one, two;
            one.id = "lane_one"; two.id = "lane_two";
            rnd::State free;
            free.on = true; free.roll.seed = 0;
            std::set<int> empty;
            ofxOceanodeTimelinePianoToolContext first{one, empty, 64.0}, second{two, empty, 64.0};
            rnd::render(free, first); rnd::render(free, second);
            check(print(one.pianoNotes) != print(two.pianoNotes), "Seed 0: each lane its own draws");
        }
        ofxOceanodeTimelinePianoToolContext longer{lane, none, 32.0};
        rnd::refresh(longer);
        check(lane.pianoNotes.size() == 32, "A longer clip: written again");
        lane.pianoNotes.front().pitch = 20;
        ofxOceanodeTimelinePianoToolContext again{lane, none, 8.0};
        rnd::refresh(again);
        check(lane.pianoNotes.size() == 32 && lane.pianoNotes.front().pitch == 20, "Notes edited by hand are left alone");
    }
    // ---- Hold: keys and a whole Divide kept for a bar.
    {
        rnd::Roll roll;
        roll.minPitch = 60; roll.maxPitch = 96; roll.voices = 9; roll.lengthMin = roll.lengthMax = 1.0f;
        roll.divideMin = 1.0f; roll.divideMax = 3.0f; roll.gate = 0.388f; roll.minVel = roll.maxVel = 1.0f; roll.seed = 3;
        const auto unset = rnd::settingsToJson(roll);
        check(!unset.contains("hold"), "Hold is saved only when set");
        roll.hold = 4.0f;
        rnd::Roll back;
        rnd::settingsFromJson(rnd::settingsToJson(roll), back);
        check(back.hold == 4.0f, "And loads back");
        std::map<int, int> rates;
        std::set<std::string> sets;
        bool steady = true, aligned = true, single = true;
        const int bars = 120;
        Notes held;   // (thirty bars a seed: a generator writes at most 4096 notes)
        for(int part = 0; part < 4; ++part) {
            roll.seed = 3 + part;
            for(auto note : rnd::generate(roll, 120.0, nullptr, 0)) { note.startBeat += part * 120.0; held.push_back(note); }
        }
        for(int bar = 0; bar < bars; ++bar) {
            std::map<double, std::set<int>> hits;
            for(const auto& n : held) if(n.startBeat >= bar * 4 - 1e-6 && n.startBeat < bar * 4 + 4 - 1e-6) {
                double at = n.startBeat;
                for(const auto& h : hits) if(std::abs(h.first - at) < 1e-6) at = h.first;
                single &= hits[at].insert(n.pitch).second;
            }
            if(hits.empty()) { check(false, "Bar " + std::to_string(bar) + " is empty"); break; }
            const int rate = static_cast<int>(hits.size()) / 4;
            steady &= hits.size() == static_cast<size_t>(rate * 4) && rate >= 1 && rate <= 3;
            ++rates[rate];
            int k = 0;
            for(const auto& h : hits) { aligned &= std::abs(h.first - (bar * 4 + k++ / static_cast<double>(rate))) < 1e-4; steady &= h.second == hits.begin()->second; }
            std::string text;
            for(int p : hits.begin()->second) text += std::to_string(p) + " ";
            sets.insert(text);
        }
        check(steady, "Every hit of a bar strikes the same keys, at one rate");
        check(aligned, "On the beat: a whole number of hits to each");
        check(single, "Two voices on a key: one note");
        check(rates[1] > 20 && rates[2] > 20 && rates[3] > 20, "Each rate as likely (" + std::to_string(rates[1]) + " " + std::to_string(rates[2]) + " " + std::to_string(rates[3]) + ")");
        check(sets.size() > 110, "Other keys every bar (" + std::to_string(sets.size()) + ")");
        roll.scaleMode = rnd::ScaleNamed; roll.scaleName = "major"; roll.root = 0; roll.minPitch = roll.maxPitch = 61;
        check(rnd::generate(roll, 16.0, nullptr, 0).empty(), "No key of the scale in the range: held sets rest");
        roll.hold = 0.0f;
        check(!rnd::generate(roll, 16.0, nullptr, 0).empty(), "Without Hold: any key of the range, as before");
    }
    // ---- Seed 0 on the timeline: each repeat drawn again, whole.
    if(std::ifstream file(PRESET_TIMELINE); file.good()) {
        auto registry = std::make_shared<ofxOceanodeNodeRegistry>();
        auto types = std::make_shared<ofxOceanodeTypesRegistry>();
        auto owner = std::make_shared<ofxOceanodeContainer>(registry, types); owner->setCanvasID("Canvas");
        auto& model = ofxOceanodeTimeline::attach(*owner);
        model.setSchedulingEnabled(false);
        model.fromJson(ofJson::parse(file));
        auto* sequence = model.findTimeline(model.allTimelines().front());
        ofxOceanodeTimelineRegisterPianoTool(rnd::hooks());
        auto& clip = sequence->findTrack("timeline_track_5")->clips.front();   // Stabs
        auto& lane = clip.lanes.front();
        lane.expressionIds = {"cut"};
        rnd::State st;
        st.on = true;
        st.roll.seed = 0; st.roll.lengthMin = 1.0f; st.roll.lengthMax = 1.0f; st.roll.handles["cut"] = {0.0f, 1.0f};
        std::set<int> none;
        ofxOceanodeTimelinePianoToolContext context{lane, none, ofxOceanodeTimelineClipTime::sourceDuration(clip)};
        rnd::render(st, context);
        rnd::store(lane, st);
        const size_t written = lane.pianoNotes.size();
        check(written >= 2, "A note per beat (" + std::to_string(written) + ")");
        std::set<std::string> takes;
        bool whole = true, same = true;
        for(int64_t repeat = 0; repeat < 8; ++repeat) {
            Notes played;
            if(!model.pianoRepeatNotes(*sequence, "timeline_track_5", clip.id, lane.id, repeat, played)) continue;
            takes.insert(print(played));
            same &= played.size() == written;
            // (its handle values are this repeat's, not the written note's at that place)
            int own = 0;
            for(size_t n = 0; n < played.size() && n < written; ++n) own += played[n].expression.count("cut") && played[n].expression.at("cut") != lane.pianoNotes[n].expression.at("cut");
            whole &= own > static_cast<int>(written) / 2;
        }
        check(same, "Each repeat has as many notes as written here");
        check(takes.size() > 5, "Repeats are different draws (" + std::to_string(takes.size()) + " in 8)");
        check(whole, "And play whole: their own handle values");
    } else std::cout << "(preset 68 is not here: the timeline part was skipped)\n";

    if(failures > 0) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << "Random generator passed: keys, voices, lengths, grid, rests, scale, handles, seeds, pending settings, hand edits, seed 0 per repeat.\n";
    return 0;
}
'''

if __name__ == '__main__':
    native.fixture.CASES = CASES.replace('PRESET_TIMELINE', json.dumps(str(PRESET / 'timeline.json')))
    sources = [str(p) for p in (native.ADDON / 'src').rglob('*.cpp')]
    sources += ['src/Managers/ofxOceanodeScheduling.cpp', 'src/Controls/ofxOceanodeBaseController.cpp']
    includes = [native.ADDON / 'src', *sorted({p.parent for p in (native.ADDON / 'src').rglob('*.h')})]
    native.fixture.main(extra_sources=sources, extra_includes=includes)
