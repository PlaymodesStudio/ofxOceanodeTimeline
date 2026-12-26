#!/usr/bin/env python3
"""A harmony drawn as it plays, on the engine playing the timeline.

The engine fixture (timeline_regression's: a root transport, players): the
timeline loops, and across a wrap its pass moves on. What reads the pass
(playContextOf) reads the engine's, the one its Follow lanes are drawn for;
a lane plays the chord that pass draws; a harmony edit reaches the engine
(its copy follows the timeline's signature, the harmony in it).
"""
import timeline_regression as fixture

CASES = fixture.CASES.split('int main()')[0] + r'''
#include "Timeline/ofxOceanodeTimelineHarmony.h"
int main() {
    ofSeedRandom();
    namespace theory = ofxOceanodeTimelineHarmonyTheory;
    ofxOceanodeContainer owner;
    owner.transport->setDriverMode(TransportDriverMode::FrameStep);
    TestTimeline model(&owner); model.setSchedulingEnabled(false);
    const auto ref = model.getEditTarget();
    auto update = [&]() { owner.transport->latchFrameState(); model.update(); };
    auto* sequence = model.timelineFor(ref);
    auto& h = sequence->harmony;
    h.shown = true;
    h.keys = {{0.0, 0, 0}};
    theory::ChordData region;
    region.beat = 0.0; region.length = 8.0;
    ofxOceanodeTimelineHarmonyMarkov m;
    m.step = 4.0;
    for(const char* text : {"I", "IV", "V", "vi"}) {
        ofxOceanodeTimelineHarmonyMarkovState st;
        st.text = text;
        st.weights.assign(4, 1.0f);
        m.states.push_back(st);
    }
    region.markov = {m};
    h.chords = {region};
    const auto t = model.createTrack("Pad");
    const auto c = model.createClip(t, "Pad", 0, 8);
    const auto l = model.createLane(t, c, "Notes", ofxOceanodeTimelineLaneType::PianoRoll);
    auto* lane = model.getLane(t, c, l);
    lane->pianoHarmony = 3;
    lane->pianoNotes = {{0.0, 4.0, 60, 0.8f, 1.0f}};
    {
        // Placed as reharmonize places it: over the reference draw.
        theory::Data scratch;
        const auto& reference = theory::sounding(h, scratch);
        auto& note = lane->pianoNotes[0];
        const int root = theory::chordAt(reference, 0.0)->root;
        note.pitch = 48 + root;
        theory::placeOf(reference, 0.0, 0, note.pitch, note.harmonyDegree, note.harmonyOctave, note.harmonyOffset);
        note.harmonyRelative = true;
        note.harmonyPitch = note.harmonyAnchor = note.pitch;
    }
    model.setLoop(true, 0, 8);
    owner.transport->play();
    owner.transport->advanceFrameStep(0.25);
    update();
    const uint64_t before = model.playContextOf(ref).pass;
    owner.transport->advanceFrameStep(4.0);   // 8 beats at 120: one wrap
    update();
    const uint64_t after = model.playContextOf(ref).pass;
    if(after != before + 1) { std::cerr << "pass " << before << " -> " << after << "\n"; std::abort(); }
    double beat = -1.0;
    assert(model.timelinePlayheadBeat(ref, beat) && beat < 8.0);
    // The lane plays the chord this pass draws (the engine's pass, the one read here).
    auto playedRoot = [&]() {
        std::vector<ofxOceanodeTimelinePianoNote> played;
        assert(model.pianoRepeatNotes(t, c, l, 0, played) && played.size() == 1);
        return harmonybox::pc(played[0].pitch);
    };
    {
        theory::Data scratch;
        const auto& now = theory::soundingAt(h, scratch, theory::rollOf(model.playContextOf(ref)));
        const auto* chord = theory::chordAt(now, 0.5);
        assert(chord != nullptr);
        if(playedRoot() != harmonybox::pc(chord->root)) { std::cerr << "lane " << playedRoot() << " chord " << chord->root << "\n"; std::abort(); }
    }
    // An edit reaches the engine: one state, V, and the lane plays G.
    h.chords[0].markov.front().states.resize(1);
    h.chords[0].markov.front().states[0].text = "V";
    h.chords[0].markov.front().states[0].weights = {1.0f};
    update();
    if(playedRoot() != 7) { std::cerr << "after the edit: " << playedRoot() << "\n"; std::abort(); }
    // Its stored note stays as placed over the reference draw (no edit made by playing).
    assert(model.getLane(t, c, l)->pianoNotes[0].harmonyRelative);
    owner.transport->stop();
    std::cout << "Harmony drawn as it plays on the engine passed: the pass across a wrap, the lane plays that pass's draw, an edit reaches the engine.\n";
}
'''

if __name__ == '__main__':
    fixture.main(cases=CASES)
