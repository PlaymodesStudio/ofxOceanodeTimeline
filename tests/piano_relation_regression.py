#!/usr/bin/env python3
"""A Piano Roll lane's Relation (ofxOceanodeTimelineLane::relationTrackId): another track's level, where a note
starts, scales the note's chance. Avoid and Follow, the amount, the level range, slides, a source that plays by
chance (the two never sound together), no Relation = as before, saved and loaded, and the scheduler agrees."""
import timeline_regression as fixture

CASES = fixture.CASES.split('int main()')[0] + r'''
int main() {
    ofSeedRandom();
    ofxOceanodeContainer owner;
    owner.transport->setDriverMode(TransportDriverMode::External);
    ofParameter<float> choirPitches("ChoirPitch", 60, 0, 127), choirGates("ChoirGate", 0, 0, 1), drumPitches("DrumPitch", 40, 0, 127), drumGates("DrumGate", 0, 0, 1);
    ofxOceanodeParameter<float> choirPitch, choirGate, drumPitch, drumGate;
    choirPitch.bindParameter(choirPitches); choirGate.bindParameter(choirGates); drumPitch.bindParameter(drumPitches); drumGate.bindParameter(drumGates);
    for(auto* p : {&choirPitch, &choirGate, &drumPitch, &drumGate}) owner.targets[p->getEscapedName()] = p;
    TestTimeline model(&owner);
    model.setSchedulingEnabled(false);
    auto make = [&](const std::string& name, ofxOceanodeParameter<float>& pitch, ofxOceanodeParameter<float>& gate, std::string& clip, std::string& lane) {
        const auto t = model.createTrack(name);
        const auto pb = model.addBinding(t, pitch), gb = model.addBinding(t, gate);
        const auto group = model.createNoteGroup(t, "Notes", pb, gb, "");
        clip = model.createNoteGroupClip(t, group, name, 0, 8, &lane);
        return t;
    };
    std::string choirClip, choirLane, drumClip, drumLane;
    const auto choir = make("Choir", choirPitch, choirGate, choirClip, choirLane);
    const auto drum = make("Drum", drumPitch, drumGate, drumClip, drumLane);
    auto choirPart = [&]() { return model.getLane(choir, choirClip, choirLane); };
    auto drumPart = [&]() { return model.getLane(drum, drumClip, drumLane); };
    // The choir sounds over beats 0..4 and rests over 4..8; a drum hit in each half.
    choirPart()->pianoNotes = {{0, 4, 60, 1.0f, 1}};
    drumPart()->pianoNotes = {{1, 0.5, 40, 1.0f, 1}, {5, 0.5, 40, 1.0f, 1}};
    owner.transport->play();
    // How often the drum's gate is open at a beat, over new starts (each a new roll).
    auto plays = [&](double beat, int starts = 200) {
        int open = 0;
        for(int i = 0; i < starts; ++i) {
            owner.transport->seekToBeat(beat); model.update(); model.applyAutomation();
            open += drumGates.get() > 0.5f;
        }
        return open;
    };
    // No Relation: both hits always.
    assert(plays(1.25, 40) == 40 && plays(5.25, 40) == 40);
    // Avoid: never under the choir, always in its rest.
    drumPart()->relationTrackId = choir;
    assert(plays(1.25) == 0 && plays(5.25) == 200);
    // Follow: the other way round.
    drumPart()->relationMode = 1;
    assert(plays(1.25) == 200 && plays(5.25) == 0);
    // Amount: how much of the chance it takes.
    drumPart()->relationMode = 0; drumPart()->relationAmount = 0.5f;
    { const int n = plays(1.25); assert(n > 70 && n < 130); }
    assert(plays(5.25, 40) == 40);
    drumPart()->relationAmount = 0.0f;
    assert(plays(1.25, 40) == 40);
    // The level range: a choir at 0.65 read between 0.3 and 1 counts as half.
    drumPart()->relationAmount = 1.0f; drumPart()->relationLow = 0.3f; drumPart()->relationHigh = 1.0f;
    choirPart()->pianoNotes = {{0, 4, 60, 0.65f, 1}};
    { const int n = plays(1.25); assert(n > 70 && n < 130); }
    // At or under the low end it counts as silence.
    choirPart()->pianoNotes = {{0, 4, 60, 0.3f, 1}};
    assert(plays(1.25, 40) == 40);
    // The note's own probability is scaled, not replaced: 0.8 * 0.5.
    choirPart()->pianoNotes = {{0, 4, 60, 0.65f, 1}};
    drumPart()->pianoNotes = {{1, 0.5, 40, 1.0f, 0.8f}, {5, 0.5, 40, 1.0f, 1}};
    { const int n = plays(1.25, 400); assert(n > 120 && n < 200); }
    drumPart()->pianoNotes = {{1, 0.5, 40, 1.0f, 1}, {5, 0.5, 40, 1.0f, 1}};
    // Slides move the level: a swell from 0.3 up to 1 over beats 0..2, back to 0.3 by 4.
    {
        ofxOceanodeTimelinePianoNote up{0, 2, 60, 1.0f, 1}, down{2, 2, 60, 0.3f, 1};
        up.slide = down.slide = true;
        choirPart()->pianoNotes = {{0, 4, 60, 0.3f, 1}, up, down};
        drumPart()->pianoNotes = {{0.5, 0.25, 40, 1.0f, 1}, {1.9, 0.25, 40, 1.0f, 1}, {3.9, 0.25, 40, 1.0f, 1}};
        const int early = plays(0.6), peak = plays(2.0), late = plays(4.0);   // level 0.475, 0.965, 0.335
        assert(early > 120 && early < 180);
        assert(peak < 30);
        assert(late > 170);
    }
    // A source that plays by chance: the drum plays exactly when the choir does not.
    choirPart()->pianoNotes = {{0, 4, 60, 1.0f, 0.5f}};
    drumPart()->pianoNotes = {{1, 0.5, 40, 1.0f, 1}, {5, 0.5, 40, 1.0f, 1}};
    drumPart()->relationLow = 0.0f;
    {
        int both = 0, neither = 0, drums = 0;
        for(int i = 0; i < 300; ++i) {
            owner.transport->seekToBeat(1.25); model.update(); model.applyAutomation();
            const bool c = choirGates.get() > 0.5f, d = drumGates.get() > 0.5f;
            both += c && d; neither += !c && !d; drums += d;
        }
        assert(both == 0 && neither == 0);
        assert(drums > 100 && drums < 200);
    }
    // The same with the source's clip chance.
    choirPart()->pianoNotes = {{0, 4, 60, 1.0f, 1}};
    assert(model.setClipChance(choir, choirClip, 0.5f));
    {
        int both = 0, neither = 0;
        for(int i = 0; i < 300; ++i) {
            owner.transport->seekToBeat(1.25); model.update(); model.applyAutomation();
            const bool c = choirGates.get() > 0.5f, d = drumGates.get() > 0.5f;
            both += c && d; neither += !c && !d;
        }
        assert(both == 0 && neither == 0);
    }
    assert(model.setClipChance(choir, choirClip, 1.0f));
    // A track that is gone: no Relation.
    drumPart()->relationTrackId = "no_such_track";
    assert(plays(1.25, 40) == 40);
    // Saved and loaded; absent when there is none.
    drumPart()->relationTrackId = choir; drumPart()->relationMode = 1; drumPart()->relationAmount = 0.75f;
    drumPart()->relationLow = 0.2f; drumPart()->relationHigh = 0.9f;
    auto saved = model.toJson();
    assert(saved.dump().find("\"relation\"") != std::string::npos);
    model.fromJson(saved);
    assert(drumPart() != nullptr && drumPart()->relationTrackId == choir && drumPart()->relationMode == 1);
    near(drumPart()->relationAmount, 0.75); near(drumPart()->relationLow, 0.2); near(drumPart()->relationHigh, 0.9);
    drumPart()->relationTrackId.clear();
    assert(model.toJson().dump().find("\"relation\"") == std::string::npos);
    // The track's Relations: every clip of the track takes them; a lane's own wins; no pair waiting for each other.
    choirPart()->pianoNotes = {{0, 4, 60, 1.0f, 1}};
    drumPart()->pianoNotes = {{1, 0.5, 40, 1.0f, 1}, {5, 0.5, 40, 1.0f, 1}};
    assert(plays(1.25, 40) == 40);
    assert(model.setTrackRelation(model.editSequence(), drum, choir, 0));
    assert(plays(1.25) == 0 && plays(5.25) == 200);
    assert(!model.setTrackRelation(model.editSequence(), choir, drum, 0));      // (the drum already waits for the choir)
    assert(!model.setTrackRelation(model.editSequence(), drum, drum, 0));
    assert(model.setTrackRelation(model.editSequence(), drum, choir, 1));        // Follow
    assert(plays(1.25) == 200 && plays(5.25) == 0);
    drumPart()->relationTrackId = choir; drumPart()->relationMode = 0;            // the lane's own: Avoid
    drumPart()->relationAmount = 1.0f; drumPart()->relationLow = 0.0f; drumPart()->relationHigh = 1.0f;
    assert(plays(1.25) == 0 && plays(5.25) == 200);
    drumPart()->relationTrackId.clear();
    assert(model.setTrackRelationRange(model.editSequence(), drum, choir, 0.5f, 0.0f, 1.0f));
    { const int n = plays(5.25); assert(n > 70 && n < 130); }                     // Follow at half: half the hits in the choir's rest
    saved = model.toJson();
    model.fromJson(saved);
    assert(model.getTrack(drum) != nullptr && model.getTrack(drum)->relations.size() == 1 && model.getTrack(drum)->relations[0].trackId == choir &&
           model.getTrack(drum)->relations[0].mode == 1);
    near(model.getTrack(drum)->relations[0].amount, 0.5);
    assert(model.setTrackRelation(model.editSequence(), drum, choir, -1));
    assert(model.toJson().dump().find("\"relation") == std::string::npos);
    assert(plays(1.25, 40) == 40);
    // Several at once: a drum that avoids both a choir (beats 0..4) and a flute (beats 4..6) plays only where neither sounds.
        ofParameter<float> flutePitches("FlutePitch", 40, 0, 127), fluteGates("FluteGate", 0, 0, 1);
        ofxOceanodeParameter<float> flutePitch, fluteGate;
        flutePitch.bindParameter(flutePitches); fluteGate.bindParameter(fluteGates);
        owner.targets[flutePitch.getEscapedName()] = &flutePitch; owner.targets[fluteGate.getEscapedName()] = &fluteGate;
        std::string fluteClip, fluteLane;
        const auto flute = make("Flute", flutePitch, fluteGate, fluteClip, fluteLane);
        model.getLane(flute, fluteClip, fluteLane)->pianoNotes = {{4, 2, 45, 0.2f, 1}};      // a quiet one
        drumPart()->pianoNotes = {{1, 0.5, 40, 1.0f, 1}, {5, 0.5, 40, 1.0f, 1}, {7, 0.5, 40, 1.0f, 1}};
        assert(plays(1.25, 40) == 40 && plays(5.25, 40) == 40 && plays(7.25, 40) == 40);
        assert(model.setTrackRelation(model.editSequence(), drum, choir, 0));
        assert(model.setTrackRelation(model.editSequence(), drum, flute, 0));
        assert(model.getTrack(drum)->relations.size() == 2);
        assert(plays(1.25) == 0);                                                // under the choir
        { const int n = plays(5.25); assert(n > 130 && n < 185); }               // under the quiet flute: its 0.2 takes a fifth
        assert(plays(7.25) == 200);                                              // where neither sounds
        // A narrow level range: any sound of the flute counts as full.
        assert(model.setTrackRelationRange(model.editSequence(), drum, flute, 1.0f, 0.0f, 0.05f));
        assert(plays(5.25) == 0 && plays(7.25) == 200 && plays(1.25) == 0);
        // One taken away: the other stays.
        assert(model.setTrackRelation(model.editSequence(), drum, choir, -1));
        assert(plays(1.25) == 200 && plays(5.25) == 0);
        // Saved and loaded, both; one object alone (as first written) reads too.
        assert(model.setTrackRelation(model.editSequence(), drum, choir, 0));
        saved = model.toJson();
        model.fromJson(saved);
        assert(model.getTrack(drum)->relations.size() == 2 && model.getTrack(drum)->relationWith(flute) != nullptr);
        near(model.getTrack(drum)->relationWith(flute)->high, 0.05);
        assert(plays(1.25) == 0 && plays(5.25) == 0 && plays(7.25) == 200);
        assert(model.setTrackRelation(model.editSequence(), drum, choir, -1) && model.setTrackRelation(model.editSequence(), drum, flute, -1));
        // A chain: the flute (beats 4..6) avoids the choir, moved over it; the drum avoids the flute only. Where the
        // choir silences the flute, the drum hears no flute and plays.
        model.getLane(flute, fluteClip, fluteLane)->pianoNotes = {{1, 4, 45, 1.0f, 1}};      // beats 1..5: under the choir until 4
        assert(model.setTrackRelation(model.editSequence(), flute, choir, 0));
        assert(model.setTrackRelation(model.editSequence(), drum, flute, 0));
        assert(model.setTrackRelationRange(model.editSequence(), drum, flute, 1.0f, 0.0f, 0.05f));
        drumPart()->pianoNotes = {{2, 0.5, 40, 1.0f, 1}, {7, 0.5, 40, 1.0f, 1}};
        assert(plays(2.25) == 200);          // the flute note (started under the choir) never sounded: the drum is free
        assert(model.setTrackRelation(model.editSequence(), flute, choir, -1));
        assert(plays(2.25) == 0);            // without that Relation the flute sounds and the drum yields
        // Whole clips: the drum rests for as long as the flute's clip lasts (beats 0..8), its rests included.
        assert(plays(7.25) == 200);          // the flute's note ended at 5: by its notes the drum is free at 7
        assert(model.setTrackRelationReads(model.editSequence(), drum, flute, 1));
        assert(plays(7.25) == 0 && plays(2.25) == 0);
        assert(model.setClipChance(flute, fluteClip, 0.5f));
        { const int n = plays(7.25); assert(n > 70 && n < 130); }      // the clip plays half the time
        assert(model.setClipChance(flute, fluteClip, 1.0f));
        saved = model.toJson();
        model.fromJson(saved);
        assert(model.getTrack(drum)->relationWith(flute) != nullptr && model.getTrack(drum)->relationWith(flute)->reads == 1);
        assert(model.setTrackRelation(model.editSequence(), drum, flute, -1));
        model.removeTrack(flute);
        drumPart()->pianoNotes = {{1, 0.5, 40, 1.0f, 1}, {5, 0.5, 40, 1.0f, 1}};
    // The scheduler rolls as the frame does: no hit is sent under the choir.
    owner.transport->pause(); model.update();
    drumPart()->relationTrackId = choir; drumPart()->relationMode = 0; drumPart()->relationAmount = 1.0f;
    drumPart()->relationLow = 0.0f; drumPart()->relationHigh = 1.0f;
    drumPart()->pianoNotes = {{0.25, 0.5, 40, 1.0f, 1}};
    std::vector<ofxOceanodeScheduledParameterEvent> sent;
    ofxOceanodeScheduling::registerParameterTarget(&drumGate, &model, [&](const auto& event) { sent.push_back(event); return true; });
    model.setSchedulingEnabled(true); model.setSchedulingLookaheadAdaptive(false); model.setSchedulingLookaheadMs(500);
    owner.transport->seekToBeat(0); owner.transport->play(); model.update(); model.update();
    for(const auto& event : sent) assert(event.value != "1");
    // (Without the Relation the same start sends it.)
    owner.transport->pause(); model.update();
    sent.clear(); drumPart()->relationTrackId.clear();
    owner.transport->seekToBeat(0); owner.transport->play(); model.update(); model.update();
    assert(std::any_of(sent.begin(), sent.end(), [](const auto& event) { return event.value == "1"; }));
    ofxOceanodeScheduling::unregisterOwner(&model);
    std::cout << "Piano Relation passed: Avoid, Follow, amount, level range, own probability, slides, a source by chance, clip chance, a missing track, persistence, the track's Relations (several at once, a chain, whole clips), the scheduler.\n";
    return 0;
}
'''

if __name__ == '__main__':
    fixture.main(cases=CASES)
