#!/usr/bin/env python3
"""A Piano Roll lane's level shape (ofxOceanodeTimelineLane::pianoShapeKind): plain notes whose level, where the
gate carries it, follows a shape over each note as it plays. Swell (attack, end, fall), Oscillator (the core
oscillator's cycle), Low, the chance a note is shaped (a chord's notes together), a track's Level Chance control,
a Relation reading the shaped level, none = as before, saved and loaded."""
import timeline_regression as fixture

CASES = fixture.CASES.split('int main()')[0] + r'''
#include "Timeline/ofxOceanodeTimelineChanceControls.h"
#include "Nodes/Default_Nodes/Base/baseOscillator.h"
namespace chance = ofxOceanodeTimelineChanceControls;
int main() {
    ofSeedRandom();
    ofxOceanodeContainer owner;
    owner.transport->setDriverMode(TransportDriverMode::External);
    ofParameter<float> pitches("Pitch", 60, 0, 127), gates("Gate", 0, 0, 1), drumPitches("DrumPitch", 40, 0, 127), drumGates("DrumGate", 0, 0, 1);
    ofxOceanodeParameter<float> pitch, gate, drumPitch, drumGate;
    pitch.bindParameter(pitches); gate.bindParameter(gates); drumPitch.bindParameter(drumPitches); drumGate.bindParameter(drumGates);
    for(auto* p : {&pitch, &gate, &drumPitch, &drumGate}) owner.targets[p->getEscapedName()] = p;
    TestTimeline model(&owner);
    model.setSchedulingEnabled(false);
    chance::clear();
    const auto t = model.createTrack("Choir");
    const auto pb = model.addBinding(t, pitch), gb = model.addBinding(t, gate);
    const auto group = model.createNoteGroup(t, "Notes", pb, gb, "");
    std::string l;
    const auto c = model.createNoteGroupClip(t, group, "Chord", 0, 16, &l);
    auto lane = [&]() { return model.getLane(t, c, l); };
    lane()->pianoNotes = {{0, 8, 60, 1.0f, 1}};
    model.getTrack(t)->channelCanvas = "Song"; model.getTrack(t)->channelSource = "Macro_2";
    owner.transport->play();
    // (The level as a Relation reads it, and as an instrument's gate carries it.)
    auto levelAt = [&](double beat) { owner.transport->seekToBeat(beat); model.update(); model.applyAutomation(); return model.pianoTrackLevel(model.editSequence(), t, beat); };
    // No shape: the velocity, all along.
    near(levelAt(0.5), 1.0); near(levelAt(7.5), 1.0); near(levelAt(8.5), 0.0);
    // Swell: up in a line over the first quarter, back down in a line by the end.
    lane()->pianoShapeKind = 1; lane()->pianoShapeAttackMin = lane()->pianoShapeAttackMax = 0.25f; lane()->pianoShapeEnd = 0.0f; lane()->pianoShapeFall = 1.0f;
    near(levelAt(1.0), 0.5); near(levelAt(2.0), 1.0); near(levelAt(5.0), 0.5); near(levelAt(8.5), 0.0);
    // Fall 2: the squared way down. End: where it lands.
    lane()->pianoShapeFall = 2.0f;
    near(levelAt(5.0), 0.25);
    lane()->pianoShapeFall = 1.0f; lane()->pianoShapeEnd = 0.5f;
    near(levelAt(5.0), 0.75);
    lane()->pianoShapeEnd = 0.0f;
    // Low: where it starts from; the velocity scales it all.
    lane()->pianoShapeLow = 0.3f;
    near(levelAt(0.01), 0.3 + 0.7 * 0.005); near(levelAt(2.0), 1.0); near(levelAt(5.0), 0.65);
    lane()->pianoNotes = {{0, 8, 60, 0.5f, 1}};
    near(levelAt(2.0), 0.5); near(levelAt(5.0), 0.325);
    lane()->pianoNotes = {{0, 8, 60, 1.0f, 1}};
    // Oscillator: the core oscillator's cycle over the note.
    lane()->pianoShapeKind = 2; lane()->pianoShapeSkew = -0.5373f; lane()->pianoShapeRoundness = 0.6493f; lane()->pianoShapePow = 0.8358f;
    {
        baseOscillator osc;
        osc.skew_Param = -0.5373f; osc.roundness_Param = 0.6493f; osc.pow_Param = 0.8358f;
        for(double beat : {0.8, 2.4, 4.0, 6.0, 7.6}) near(levelAt(beat), 0.3 + 0.7 * osc.computeFunc(static_cast<float>(beat / 8.0)));
        assert(levelAt(4.0) > 0.95f && levelAt(7.9) < 0.5f);
    }
    // Shape chance: some starts stay at Low for the whole note; a chord's notes together.
    lane()->pianoShapeChance = 0.5f;
    lane()->pianoNotes = {{0, 8, 60, 1.0f, 1}, {0, 8, 64, 1.0f, 1}};
    {
        int shaped = 0;
        for(int i = 0; i < 200; ++i) { const float v = levelAt(4.0); assert(std::abs(v - 0.3f) < 1e-3f || v > 0.95f); shaped += v > 0.95f; }
        assert(shaped > 70 && shaped < 130);
    }
    // The track's Level Chance control scales it.
    lane()->pianoShapeChance = 1.0f;
    chance::publish({{chance::trackKey("Song", "Macro_2"), {1.0f, 0.0f, 1.0f}}}, {}, {{l, 0.0f}});
    for(int i = 0; i < 20; ++i) near(levelAt(4.0), 0.3);
    chance::clear();
    assert(levelAt(4.0) > 0.95f);
    // A Relation reads the shaped level: a drum that avoids it plays at the note's ends, not under its top.
    lane()->pianoNotes = {{0, 8, 60, 1.0f, 1}};
    const auto d = model.createTrack("Drum");
    const auto dpb = model.addBinding(d, drumPitch), dgb = model.addBinding(d, drumGate);
    const auto drumGroup = model.createNoteGroup(d, "Notes", dpb, dgb, "");
    std::string dl;
    const auto dc = model.createNoteGroupClip(d, drumGroup, "Drum", 0, 16, &dl);
    model.getLane(d, dc, dl)->pianoNotes = {{0.05, 0.25, 40, 1.0f, 1}, {4, 0.25, 40, 1.0f, 1}};
    assert(model.setTrackRelation(model.editSequence(), d, t, 0));
    assert(model.setTrackRelationRange(model.editSequence(), d, t, 1.0f, 0.3f, 1.0f));
    auto plays = [&](double beat) { int on = 0; for(int i = 0; i < 100; ++i) { owner.transport->seekToBeat(beat); drumGates = 0.0f; model.update(); model.applyAutomation(); on += drumGates.get() > 0.5f; } return on; };
    assert(plays(0.1) > 90);     // the choir is still at Low
    assert(plays(4.1) < 5);      // at its top
    // Saved and loaded; absent without one.
    auto saved = model.toJson();
    assert(saved.dump().find("\"pianoShape\"") != std::string::npos);
    model.fromJson(saved);
    assert(lane() != nullptr && lane()->pianoShapeKind == 2);
    near(lane()->pianoShapeLow, 0.3); near(lane()->pianoShapeSkew, -0.5373); near(lane()->pianoShapePow, 0.8358);
    lane()->pianoShapeKind = 0;
    assert(model.toJson().dump().find("\"pianoShape\"") == std::string::npos);
    near(levelAt(4.0), 1.0);
    std::cout << "Piano level shape passed: Swell, Fall, End, Low, velocity, Oscillator, shape chance, Level Chance, a Relation on the shaped level, persistence.\n";
    return 0;
}
'''

if __name__ == '__main__':
    fixture.main(cases=CASES)
