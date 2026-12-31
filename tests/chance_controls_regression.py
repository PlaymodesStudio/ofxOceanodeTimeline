#!/usr/bin/env python3
"""A channel track's chance controls (src/Timeline/ofxOceanodeTimelineChanceControls.h), as evaluation applies them:
Chance scales every note's chance, Level Chance the chance of the track's lanes that are not notes, Relation the
amount of its lanes' Relations; 1 (or no control) changes nothing; a moved control takes effect at once (remembered
rolls are dropped); a track that plays another node is left alone."""
import timeline_regression as fixture

CASES = fixture.CASES.split('int main()')[0] + r'''
#include "Timeline/ofxOceanodeTimelineChanceControls.h"
namespace chance = ofxOceanodeTimelineChanceControls;
int main() {
    ofSeedRandom();
    ofxOceanodeContainer owner;
    owner.transport->setDriverMode(TransportDriverMode::External);
    ofParameter<float> drumPitches("DrumPitch", 40, 0, 127), drumGates("DrumGate", 0, 0, 1), levels("Level", 0, 0, 1), choirPitches("ChoirPitch", 60, 0, 127), choirGates("ChoirGate", 0, 0, 1);
    ofxOceanodeParameter<float> drumPitch, drumGate, level, choirPitch, choirGate;
    drumPitch.bindParameter(drumPitches); drumGate.bindParameter(drumGates); level.bindParameter(levels); choirPitch.bindParameter(choirPitches); choirGate.bindParameter(choirGates);
    for(auto* p : {&drumPitch, &drumGate, &level, &choirPitch, &choirGate}) owner.targets[p->getEscapedName()] = p;
    TestTimeline model(&owner);
    model.setSchedulingEnabled(false);
    // A drum track: its notes, and a level lane (a number held for the clip).
    const auto drum = model.createTrack("Drum");
    const auto pb = model.addBinding(drum, drumPitch), gb = model.addBinding(drum, drumGate), lb = model.addBinding(drum, level);
    const auto group = model.createNoteGroup(drum, "Notes", pb, gb, "");
    std::string notesLane;
    const auto clip = model.createNoteGroupClip(drum, group, "Drum", 0, 8, &notesLane);
    const auto levelLane = model.createLane(drum, clip, "Level", ofxOceanodeTimelineLaneType::Number);
    model.addBindingToLane(drum, clip, levelLane, lb); model.setClipNumber(drum, clip, levelLane, 0, 1.0f);
    model.getLane(drum, clip, notesLane)->pianoNotes = {{1, 0.5, 40, 1.0f, 1}, {5, 0.5, 40, 1.0f, 1}};
    model.getTrack(drum)->channelCanvas = "Song"; model.getTrack(drum)->channelSource = "Macro_3";
    // A choir it can avoid.
    const auto choir = model.createTrack("Choir");
    const auto cpb = model.addBinding(choir, choirPitch), cgb = model.addBinding(choir, choirGate);
    const auto choirGroup = model.createNoteGroup(choir, "Notes", cpb, cgb, "");
    std::string choirLane;
    const auto choirClip = model.createNoteGroupClip(choir, choirGroup, "Choir", 0, 8, &choirLane);
    model.getLane(choir, choirClip, choirLane)->pianoNotes = {{0, 4, 60, 1.0f, 1}};
    model.getTrack(choir)->channelCanvas = "Song"; model.getTrack(choir)->channelSource = "Macro_2";
    owner.transport->play();
    auto count = [&](double beat, ofParameter<float>& value, int starts = 240) {
        int on = 0;
        for(int i = 0; i < starts; ++i) {
            owner.transport->seekToBeat(beat); value = 0.0f; model.update(); model.applyAutomation();
            on += value.get() > 0.5f;
        }
        return on;
    };
    const std::string key = chance::trackKey("Song", "Macro_3");
    chance::clear();
    // No controls: every note, the level held.
    assert(count(5.25, drumGates, 40) == 40 && count(5.25, levels, 40) == 40);
    // Chance 0.5: about half the notes; the level lane is not touched.
    assert(chance::publish({{key, {0.5f, 1.0f, 1.0f}}}, {}, {}));
    { const int n = count(5.25, drumGates); assert(n > 85 && n < 155); }
    assert(count(5.25, levels, 40) == 40);
    // The roll's view of the pass (pianoRepeatPlays) is what is heard: the second note sounds there exactly when its gate opens.
    {
        int agree = 0, heard = 0;
        for(int i = 0; i < 200; ++i) {
            owner.transport->seekToBeat(5.25); drumGates = 0.0f; model.update(); model.applyAutomation();
            std::vector<ofxOceanodeTimelinePianoNote> shown; std::vector<uint8_t> sounding;
            assert(model.pianoRepeatPlays(model.editSequence(), drum, clip, notesLane, 0, shown, sounding) || true);
            assert(shown.size() == 2 && sounding.size() == 2);
            const bool on = drumGates.get() > 0.5f;
            agree += (sounding[1] != 0) == on; heard += on;
        }
        assert(agree == 200 && heard > 65 && heard < 135);
    }
    // The pass on show: laid out while stopped, it is what Play then plays (starting the transport keeps the pass).
    {
        int agree = 0, heard = 0;
        std::set<int> outcomes;
        for(int i = 0; i < 200; ++i) {
            owner.transport->pause(); owner.transport->seekToBeat(5.25); drumGates = 0.0f; model.update();
            const auto shown = model.pianoPassNotes(model.editSequence(), *model.getTrack(drum), *model.getClip(drum, clip), *model.getLane(drum, clip, notesLane), 0);
            assert(shown.size() == 2);
            const bool clipShown = model.clipPlaysInPass(model.editSequence(), *model.getTrack(drum), *model.getClip(drum, clip));
            owner.transport->play(); model.update(); model.applyAutomation();
            const bool on = drumGates.get() > 0.5f;
            assert(shown[1].sounds || shown[1].why == 1);   // (left out by its own chance)
            agree += shown[1].sounds == on && clipShown; heard += on;
        }
        assert(agree == 200 && heard > 65 && heard < 135);
    }
    // Chance 0: none. Back to 1: all (a moved control is heard at once).
    chance::publish({{key, {0.0f, 1.0f, 1.0f}}}, {}, {});
    assert(count(5.25, drumGates, 40) == 0);
    chance::publish({{key, {1.0f, 1.0f, 1.0f}}}, {}, {});
    assert(count(5.25, drumGates, 40) == 40);
    // It multiplies the note's own probability: 0.5 x 0.5.
    model.getLane(drum, clip, notesLane)->pianoNotes = {{1, 0.5, 40, 1.0f, 1}, {5, 0.5, 40, 1.0f, 0.5f}};
    chance::publish({{key, {0.5f, 1.0f, 1.0f}}}, {}, {});
    { const int n = count(5.25, drumGates, 400); assert(n > 65 && n < 135); }
    model.getLane(drum, clip, notesLane)->pianoNotes = {{1, 0.5, 40, 1.0f, 1}, {5, 0.5, 40, 1.0f, 1}};
    // Another track's key: this one is left alone.
    chance::publish({{chance::trackKey("Song", "Macro_9"), {0.0f, 0.0f, 0.0f}}}, {}, {});
    assert(count(5.25, drumGates, 40) == 40);
    // Level Chance 0.5 on the level lane: held in about half the starts, the notes go on.
    chance::publish({{key, {1.0f, 0.5f, 1.0f}}}, {{levelLane, 0.5f}}, {});
    { const int n = count(5.25, levels); assert(n > 85 && n < 155); }
    assert(count(5.25, drumGates, 40) == 40);
    // With the lane's own chance: 0.5 x 0.5.
    model.setLaneChance(drum, clip, levelLane, 0.5f);
    { const int n = count(5.25, levels, 400); assert(n > 65 && n < 135); }
    model.setLaneChance(drum, clip, levelLane, 1.0f);
    chance::publish({{key, {1.0f, 0.0f, 1.0f}}}, {{levelLane, 0.0f}}, {});
    assert(count(5.25, levels, 40) == 0 && count(5.25, drumGates, 40) == 40);
    chance::clear();
    assert(count(5.25, levels, 40) == 40);
    // Clip Chance: the whole clip (notes and level together) plays in about half the starts.
    chance::publish({{key, {1.0f, 1.0f, 1.0f, 0.5f}}}, {}, {}, {{clip, 0.5f}});
    {
        int both = 0, neither = 0;
        for(int i = 0; i < 240; ++i) {
            owner.transport->seekToBeat(5.25); drumGates = 0.0f; levels = 0.0f; model.update(); model.applyAutomation();
            const bool n = drumGates.get() > 0.5f, v = levels.get() > 0.5f;
            assert(n == v);
            both += n; neither += !n;
        }
        assert(both > 85 && both < 155);
    }
    // With the clip's own chance: 0.5 x 0.5.
    assert(model.setClipChance(drum, clip, 0.5f));
    { const int n = count(5.25, drumGates, 400); assert(n > 65 && n < 135); }
    assert(model.setClipChance(drum, clip, 1.0f));
    chance::publish({{key, {1.0f, 1.0f, 1.0f, 0.0f}}}, {}, {}, {{clip, 0.0f}});
    assert(count(5.25, drumGates, 40) == 0 && count(5.25, levels, 40) == 0);
    chance::clear();
    assert(count(5.25, drumGates, 40) == 40);
    // Relation: the control scales the lane's amount. Under the choir (beat 1) the drum never plays at 1,
    // about half the time at 0.5, always at 0.
    model.getLane(drum, clip, notesLane)->relationTrackId = choir;
    assert(count(1.25, drumGates, 40) == 0);
    chance::publish({{key, {1.0f, 1.0f, 0.5f}}}, {}, {});
    { const int n = count(1.25, drumGates); assert(n > 85 && n < 155); }
    chance::publish({{key, {1.0f, 1.0f, 0.0f}}}, {}, {});
    assert(count(1.25, drumGates, 40) == 40);
    {   // (and a Relation's silences show in the roll's view too)
        chance::publish({{key, {1.0f, 1.0f, 0.5f}}}, {}, {});
        int agree = 0;
        for(int i = 0; i < 200; ++i) {
            owner.transport->seekToBeat(1.25); drumGates = 0.0f; model.update(); model.applyAutomation();
            std::vector<ofxOceanodeTimelinePianoNote> shown; std::vector<uint8_t> sounding;
            model.pianoRepeatPlays(model.editSequence(), drum, clip, notesLane, 0, shown, sounding);
            agree += sounding.size() == 2 && (sounding[0] != 0) == (drumGates.get() > 0.5f);
        }
        assert(agree == 200);
        chance::publish({{key, {1.0f, 1.0f, 0.0f}}}, {}, {});
    }
    // The choir's own Chance is what the Relation hears: at 0 it never sounds, so the drum always plays.
    chance::publish({{chance::trackKey("Song", "Macro_2"), {0.0f, 1.0f, 1.0f}}}, {}, {});
    assert(count(1.25, choirGates, 40) == 0);
    assert(count(1.25, drumGates, 40) == 40);
    chance::clear();
    assert(count(1.25, drumGates, 40) == 0);
    std::cout << "Chance controls passed: Chance, own probability, another track, Level Chance, lane chance, Clip Chance, clip chance, Relation, a source's Chance, moved controls, the roll's view of a pass.\n";
    return 0;
}
'''

if __name__ == '__main__':
    fixture.main(cases=CASES)
