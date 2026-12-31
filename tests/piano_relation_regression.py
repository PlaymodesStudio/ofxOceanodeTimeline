#!/usr/bin/env python3
"""A Piano Roll lane's Relation (ofxOceanodeTimelineLane::relationTrackId): another track's level, where a note
starts, scales the note's chance. Avoid and Follow, the amount, the level range, slides, a source that plays by
chance (the two never sound together), no Relation = as before, saved and loaded, and the scheduler agrees."""
import timeline_regression as fixture

CASES = fixture.CASES.split('int main()')[0] + r'''
// What the audio backend is told of each Wave clip: whether it plays now.
struct WaveProbe : ofxOceanodeTimelineWaveAudioProvider {
    std::map<std::string, bool> active;
    void updateWaveClip(const std::string&, const std::string& clipId, const std::string&,
        float, float, int, double, double, double, double, float, bool, float,
        bool, bool playingClip, bool) override { active[clipId] = playingClip; }
    void releaseWaveClip(const std::string&, const std::string&) override {}
};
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
        {
            // ---- Two tracks that hold a Relation with each other (the drum is the higher track).
            auto flutePart = [&]() { return model.getLane(flute, fluteClip, fluteLane); };
            auto& seq = model.editSequence();
            assert(model.setTrackRelation(seq, drum, flute, 0) && model.setTrackRelation(seq, flute, drum, 0));
            struct Heard { int drum = 0, flute = 0, both = 0, neither = 0, shown = 0; };
            auto hear = [&](double beat, int starts = 200) {
                Heard h;
                for(int i = 0; i < starts; ++i) {
                    owner.transport->seekToBeat(beat); drumGates = 0.0f; fluteGates = 0.0f; model.update(); model.applyAutomation();
                    const bool d = drumGates.get() > 0.5f, f = fluteGates.get() > 0.5f;
                    h.drum += d; h.flute += f; h.both += d && f; h.neither += !d && !f;
                    // (the roll's view of the pass agrees)
                    std::vector<ofxOceanodeTimelinePianoNote> notes; std::vector<uint8_t> sounding;
                    model.pianoRepeatPlays(seq, drum, drumClip, drumLane, 0, notes, sounding);
                    h.shown += !sounding.empty() && (sounding[0] != 0) == d;
                }
                return h;
            };
            // Both start on the same beat: the higher track goes first, always; never both, never neither.
            drumPart()->pianoNotes = {{0, 4, 40, 1.0f, 1}};
            flutePart()->pianoNotes = {{0, 4, 45, 1.0f, 1}};
            { const auto h = hear(1.25); assert(h.drum == 200 && h.flute == 0 && h.shown == 200); }
            // The flute started earlier: it plays, and the drum (higher or not) waits.
            drumPart()->pianoNotes = {{1, 2, 40, 1.0f, 1}};
            { const auto h = hear(1.25); assert(h.flute == 200 && h.drum == 0 && h.shown == 200); }
            // With the flute's clip playing half the time: one of the two, always, never both.
            assert(model.setClipChance(flute, fluteClip, 0.5f));
            { const auto h = hear(1.25); assert(h.both == 0 && h.neither == 0 && h.drum > 70 && h.drum < 130 && h.shown == 200); }
            assert(model.setClipChance(flute, fluteClip, 1.0f));
            // A longer chain back in time: flute 0..2, drum 1..4 (held back), flute again at 3 (the drum is silent: it plays).
            flutePart()->pianoNotes = {{0, 2, 45, 1.0f, 1}, {3, 2, 45, 1.0f, 1}};
            drumPart()->pianoNotes = {{1, 3, 40, 1.0f, 1}};
            { const auto h = hear(3.25); assert(h.flute == 200 && h.drum == 0); }
            assert(model.setTrackRelation(seq, flute, drum, -1));
            // ---- The whole clip: read once where the clip starts. A flute note there keeps the drum's clip from playing
            //      at all, hits in the flute's rests included; a flute note later does not.
            flutePart()->pianoNotes = {{0, 1, 45, 1.0f, 1}};
            drumPart()->pianoNotes = {{2, 0.5, 40, 1.0f, 1}, {5, 0.5, 40, 1.0f, 1}};
            assert(plays(2.25, 40) == 40 && plays(5.25, 40) == 40);
            assert(model.setTrackRelationActs(seq, drum, flute, 1));
            assert(plays(2.25) == 0 && plays(5.25) == 0);
            flutePart()->pianoNotes = {{2, 1, 45, 1.0f, 1}};
            assert(plays(2.25) == 200 && plays(5.25) == 200);
            // Half the amount: the clip plays whole or not at all (both hits or neither).
            flutePart()->pianoNotes = {{0, 1, 45, 1.0f, 1}};
            assert(model.setTrackRelationRange(seq, drum, flute, 0.5f, 0.0f, 0.05f));
            {
                int whole = 0;
                for(int i = 0; i < 200; ++i) {
                    owner.transport->seekToBeat(2.25); drumGates = 0.0f; model.update(); model.applyAutomation();
                    const bool first = drumGates.get() > 0.5f;
                    std::vector<ofxOceanodeTimelinePianoNote> notes; std::vector<uint8_t> sounding;
                    model.pianoRepeatPlays(seq, drum, drumClip, drumLane, 0, notes, sounding);
                    assert(sounding.size() == 2 && sounding[0] == sounding[1] && (sounding[0] != 0) == first);
                    whole += first;
                }
                assert(whole > 70 && whole < 130);
            }
            // A third track reading the drum's whole clips sees a clip that was held back as not playing.
            assert(model.setTrackRelationRange(seq, drum, flute, 1.0f, 0.0f, 0.05f));
            assert(model.setTrackRelation(seq, choir, drum, 0) && model.setTrackRelationReads(seq, choir, drum, 1));
            choirPart()->pianoNotes = {{3, 2, 60, 1.0f, 1}};
            auto choirPlays = [&](double beat, int starts = 100) {
                int open = 0;
                for(int i = 0; i < starts; ++i) { owner.transport->seekToBeat(beat); choirGates = 0.0f; model.update(); model.applyAutomation(); open += choirGates.get() > 0.5f; }
                return open;
            };
            assert(choirPlays(3.25) == 100);                       // the drum's clip is held back by the flute at its start
            flutePart()->pianoNotes = {{6, 1, 45, 1.0f, 1}};
            assert(choirPlays(3.25) == 0);                         // now it plays: the choir yields to it
            // Nor does a phrase count that the drum's Relation on its notes silences where it starts.
            assert(model.setTrackRelationActs(seq, drum, flute, 0));
            flutePart()->pianoNotes = {{0, 1, 45, 1.0f, 1}};
            assert(choirPlays(3.25) == 100);
            flutePart()->pianoNotes = {{6, 1, 45, 1.0f, 1}};
            assert(choirPlays(3.25) == 0);
            assert(model.setTrackRelationActs(seq, drum, flute, 1));
            assert(model.setTrackRelation(seq, choir, drum, -1));
            assert(model.setTrackRelation(seq, drum, flute, -1));
            // ---- The swell: the choir's level shape stays down under the flute; its note sounds all the same.
            choirPart()->pianoNotes = {{0, 4, 60, 1.0f, 1}};
            choirPart()->pianoShapeKind = 2; choirPart()->pianoShapeChance = 1.0f; choirPart()->pianoShapeLow = 0.2f;
            flutePart()->pianoNotes = {{0, 8, 45, 1.0f, 1}};
            auto choirLevel = [&](double beat) { owner.transport->seekToBeat(beat); model.update(); model.applyAutomation(); return model.pianoTrackLevel(seq, choir, beat); };
            assert(choirLevel(2.0) > 0.5f);
            assert(model.setTrackRelation(seq, choir, flute, 0) && model.setTrackRelationActs(seq, choir, flute, 2));
            for(int i = 0; i < 40; ++i) assert(std::abs(choirLevel(2.0) - 0.2f) < 1e-4f);
            assert(choirPlays(2.0, 40) == 40);
            // ---- Held notes: the drum reads the choir's note for as long as it is held, not its shaped level;
            //      a note whose swell stays down is not there.
            assert(model.setTrackRelation(seq, choir, flute, -1));
            drumPart()->pianoNotes = {{0.25, 0.5, 40, 1.0f, 1}};
            assert(model.setTrackRelation(seq, drum, choir, 0) && model.setTrackRelationRange(seq, drum, choir, 1.0f, 0.88f, 0.92f));
            assert(plays(0.5) == 200);                             // by its level the choir is still low there
            assert(model.setTrackRelationReads(seq, drum, choir, 2));
            assert(plays(0.5) == 0);
            choirPart()->pianoShapeChance = 0.0f;
            assert(plays(0.5) == 200);
            choirPart()->pianoShapeChance = 1.0f;
            // ---- The same track read twice: its held notes (above) and its level, each with its own range; both count.
            assert(model.addTrackRelationReading(seq, drum, choir));
            assert(model.getTrack(drum)->relations.size() == 2 && model.getTrack(drum)->relations[1].reads == 0);
            assert(model.setTrackRelationRange(seq, drum, choir, 1.0f, 0.0f, 0.05f, 1));
            assert(model.getTrack(drum)->relations[0].low > 0.8f && model.getTrack(drum)->relations[1].high < 0.1f);
            choirPart()->pianoShapeChance = 0.0f;                  // no swell: the held reading lets the drum play, the level reading (0.2 > 0.05) does not
            assert(plays(0.5) == 0);
            assert(model.removeTrackRelationReading(seq, drum, choir, 1) && model.getTrack(drum)->relations.size() == 1);
            assert(plays(0.5) == 200);
            choirPart()->pianoShapeChance = 1.0f;
            assert(model.addTrackRelationReading(seq, drum, choir));
            assert(model.setTrackRelationActs(seq, drum, choir, 1));
            saved = model.toJson();
            model.fromJson(saved);
            assert(model.getTrack(drum)->relations.size() == 2);
            { const auto* r = model.getTrack(drum)->relationWith(choir); assert(r != nullptr && r->reads == 2 && r->acts == 1); }
            assert(model.setTrackRelation(model.editSequence(), drum, choir, -1));
            choirPart()->pianoShapeKind = 0;
        }
        {
            // ---- A muted track is not there for the tracks that read it.
            auto& seq = model.editSequence();
            choirPart()->pianoNotes = {{0, 4, 60, 1.0f, 1}};
            drumPart()->pianoNotes = {{1, 0.5, 40, 1.0f, 1}, {2, 0.5, 40, 1.0f, 1}, {5, 0.5, 40, 1.0f, 1}};
            assert(model.setTrackRelation(seq, drum, choir, 0));
            assert(plays(1.25, 40) == 0);
            {   // (and the pass on show says why the drum's hit is left out: the choir holds it back)
                owner.transport->seekToBeat(1.25); model.update();
                const auto shown = model.pianoPassNotes(seq, *model.getTrack(drum), *model.getClip(drum, drumClip), *model.getLane(drum, drumClip, drumLane), 0);
                assert(shown.size() == 3 && !shown[0].sounds && shown[0].why == 4 && shown[0].by == choir && shown[2].sounds && shown[2].why == 0);
            }
            model.getTrack(choir)->muted = true;
            assert(plays(1.25, 40) == 40);
            model.getTrack(choir)->muted = false;
            assert(plays(1.25, 40) == 0);
            // Nor is a track that another's solo silences: with the flute soloed, the choir does not sound, so it
            // holds nothing back (what the drum would play if it were heard). Soloing the choir itself changes nothing.
            model.getTrack(flute)->solo = true;
            assert(!model.isTrackAudible(*model.getTrack(choir)));
            { std::vector<ofxOceanodeTimelinePianoNote> notes; std::vector<uint8_t> sounding;
              owner.transport->seekToBeat(1.25); model.update();
              model.pianoRepeatPlays(seq, drum, drumClip, drumLane, 0, notes, sounding);
              assert(!sounding.empty() && sounding[0] != 0); }
            model.getTrack(flute)->solo = false; model.getTrack(choir)->solo = true;
            assert(plays(1.25, 40) == 0);
            model.getTrack(choir)->solo = false;
            assert(model.setTrackRelation(seq, drum, choir, -1));
            // ---- Phrases. A phrase is a clip: its chance decides all the clip's notes together.
            auto both = [&](double a, double b, int starts = 200) {
                std::array<int, 4> n{};   // neither, first only, second only, both
                for(int i = 0; i < starts; ++i) {
                    owner.transport->seekToBeat(a); drumGates = 0.0f; model.update(); model.applyAutomation();
                    const bool first = drumGates.get() > 0.5f;
                    owner.transport->pause(); model.update();
                    // (the same pass: the notes of one start)
                    std::vector<ofxOceanodeTimelinePianoNote> notes; std::vector<uint8_t> sounding;
                    model.pianoRepeatPlays(seq, drum, drumClip, drumLane, 0, notes, sounding);
                    size_t ia = 0, ib = 0;
                    for(size_t k = 0; k < notes.size(); ++k) { if(std::abs(notes[k].startBeat - std::floor(a)) < 0.01) ia = k; if(std::abs(notes[k].startBeat - std::floor(b)) < 0.01) ib = k; }
                    assert((sounding[ia] != 0) == first);
                    n[(sounding[ia] != 0 ? 1 : 0) + (sounding[ib] != 0 ? 2 : 0)]++;
                    owner.transport->play();
                }
                return n;
            };
            assert(model.setTrackPhrases(seq, drum, 0, 0, 0.5f, 0));
            { const auto n = both(1.25, 5.25); assert(n[1] == 0 && n[2] == 0 && n[0] > 70 && n[3] > 70); }
            // Phrases of 4 beats: the hits at 1 and 2 share one, the hit at 5 is in the next.
            assert(model.setTrackPhrases(seq, drum, 4, 4, 0.5f, 0));
            { const auto n = both(1.25, 2.25); assert(n[1] == 0 && n[2] == 0 && n[0] > 70 && n[3] > 70); }
            { const auto n = both(1.25, 5.25); assert(n[0] > 25 && n[1] > 25 && n[2] > 25 && n[3] > 25); }
            // Lengths drawn between 1 and 8 beats: 1 and 2 are sometimes in one phrase, sometimes not.
            assert(model.setTrackPhrases(seq, drum, 1, 8, 0.5f, 0));
            { const auto n = both(1.25, 2.25); assert(n[0] > 40 && n[3] > 40 && n[1] + n[2] > 8); }
            // A seed: the same cut in every pass.
            assert(model.setTrackPhrases(seq, drum, 1, 8, 0.5f, 3));
            { const auto n = both(1.25, 2.25); assert((n[1] + n[2] == 0) || (n[1] > 25 && n[2] > 25)); }
            // Chance 1 and a Relation on the whole clip: read where the phrase starts (beat 4 for the hit at 5),
            // not where the clip does. The choir sounds over 0..4: the first phrase waits, the second plays.
            assert(model.setTrackPhrases(seq, drum, 4, 4, 1.0f, 0));
            assert(model.setTrackRelation(seq, drum, choir, 0) && model.setTrackRelationActs(seq, drum, choir, 1));
            assert(plays(1.25, 40) == 0 && plays(5.25, 40) == 40);
            saved = model.toJson();
            model.fromJson(saved);
            assert(model.getTrack(drum)->phraseMin == 4 && model.getTrack(drum)->phraseMax == 4 && model.getTrack(drum)->phraseChance == 1.0f);
            assert(model.setTrackRelation(model.editSequence(), drum, choir, -1));
            assert(model.setTrackPhrases(model.editSequence(), drum, 0, 0, 1.0f, 0));
        }
        {
            // ---- Turns: a lottery for the floor. Drum and flute both listed, one seat: exactly one of them starts notes.
            auto& seq = model.editSequence();
            auto flutePart = [&]() { return model.getLane(flute, fluteClip, fluteLane); };
            drumPart()->pianoNotes = {{1, 0.5, 40, 1.0f, 1}, {5, 0.5, 40, 1.0f, 1}};
            flutePart()->pianoNotes = {{1, 0.5, 45, 1.0f, 1}, {5, 0.5, 45, 1.0f, 1}};
            choirPart()->pianoNotes = {{1, 0.5, 60, 1.0f, 1}};
            const auto turnId = model.addTurn(seq, 0, 8);
            auto turn = seq.turns.regions.front();
            turn.stepBeats = 4; turn.weights = {{drum, {1.0f}}, {flute, {1.0f}}};
            assert(model.setTurn(seq, turn));
            auto floor = [&](double beat, int starts = 200) {
                std::array<int, 4> n{};
                for(int i = 0; i < starts; ++i) {
                    owner.transport->seekToBeat(beat); drumGates = 0.0f; fluteGates = 0.0f; choirGates = 0.0f; model.update(); model.applyAutomation();
                    const bool d = drumGates.get() > 0.5f, f = fluteGates.get() > 0.5f;
                    n[(d ? 1 : 0) + (f ? 2 : 0)]++;
                    assert(choirGates.get() > 0.5f || beat > 2.0);   // (the choir is not listed: left alone)
                    // (what the region shows is who plays)
                    const auto winners = model.turnWinners(seq, seq.turns.regions.front(), beat);
                    assert(!winners.empty() && (std::find(winners.begin(), winners.end(), drum) != winners.end()) == d &&
                           (std::find(winners.begin(), winners.end(), flute) != winners.end()) == f);
                }
                return n;
            };
            { const auto n = floor(1.25); assert(n[0] == 0 && n[3] == 0 && n[1] > 70 && n[2] > 70); }
            {   // (the loser's notes say who has the floor)
                owner.transport->seekToBeat(1.25); model.update();
                const auto winner = model.turnWinners(seq, seq.turns.regions.front(), 1.25).front();
                const auto& loser = winner == drum ? flute : drum;
                const auto shown = winner == drum ? model.pianoPassNotes(seq, *model.getTrack(flute), *model.getClip(flute, fluteClip), *model.getLane(flute, fluteClip, fluteLane), 0)
                                                  : model.pianoPassNotes(seq, *model.getTrack(drum), *model.getClip(drum, drumClip), *model.getLane(drum, drumClip, drumLane), 0);
                assert(!loser.empty() && !shown.empty() && !shown[0].sounds && shown[0].why == 3 && shown[0].by == winner);
            }
            // Weights: 3 to 1.
            turn.weights = {{drum, {0.75f}}, {flute, {0.25f}}}; assert(model.setTurn(seq, turn));
            { const auto n = floor(1.25, 400); assert(n[1] > 260 && n[1] < 340); }
            // Two seats: both play. A weight of 0: listed, never wins.
            turn.seats = 2; assert(model.setTurn(seq, turn));
            { const auto n = floor(1.25, 40); assert(n[3] == 40); }
            turn.seats = 1; turn.weights = {{drum, {1.0f}}, {flute, {0.0f}}}; assert(model.setTurn(seq, turn));
            { const auto n = floor(1.25, 40); assert(n[1] == 40); }
            // All weights 0: nobody is held back.
            turn.weights = {{drum, {0.0f}}, {flute, {0.0f}}}; assert(model.setTurn(seq, turn));
            { owner.transport->seekToBeat(1.25); drumGates = 0.0f; fluteGates = 0.0f; model.update(); model.applyAutomation(); assert(drumGates.get() > 0.5f && fluteGates.get() > 0.5f); }
            // Hold: one draw for the region; without it, a draw per step (the steps at 1 and 5 differ in about half the passes).
            turn.weights = {{drum, {1.0f}}, {flute, {1.0f}}}; turn.hold = true; assert(model.setTurn(seq, turn));
            int same = 0;
            for(int i = 0; i < 100; ++i) { owner.transport->seekToBeat(1.25); model.update(); same += model.turnWinners(seq, seq.turns.regions.front(), 1.25) == model.turnWinners(seq, seq.turns.regions.front(), 5.25); }
            assert(same == 100);
            turn.hold = false; assert(model.setTurn(seq, turn));
            same = 0;
            for(int i = 0; i < 200; ++i) { owner.transport->seekToBeat(1.25); model.update(); same += model.turnWinners(seq, seq.turns.regions.front(), 1.25) == model.turnWinners(seq, seq.turns.regions.front(), 5.25); }
            assert(same > 60 && same < 140);
            // Rows of weights, a value per step, read round and round: the drum alone at even steps, the flute alone at odd ones
            // (a row of 2 against a row of 1). Steps of 4 beats: the hits at 1 and 5.
            turn.weights = {{drum, {1.0f, 0.0f}}, {flute, {0.0f, 1.0f}}}; assert(model.setTurn(seq, turn));
            for(int i = 0; i < 30; ++i) {
                owner.transport->seekToBeat(1.25); model.update();
                const auto first = model.turnWinners(seq, seq.turns.regions.front(), 1.25), second = model.turnWinners(seq, seq.turns.regions.front(), 5.25);
                assert(first.size() == 1 && first[0] == drum && second.size() == 1 && second[0] == flute);
            }
            // Hold with rows: drawn again only where the weights change. Steps of 1 beat, a row of 4 equal steps then 4 others:
            // one draw for beats 0..3, another for 4..7.
            turn.stepBeats = 1; turn.hold = true;
            turn.weights = {{drum, {1.0f, 1.0f, 1.0f, 1.0f, 0.5f, 0.5f, 0.5f, 0.5f}}, {flute, {1.0f}}}; assert(model.setTurn(seq, turn));
            { int within = 0, across = 0;
              for(int i = 0; i < 200; ++i) {
                  owner.transport->seekToBeat(1.25); model.update();
                  const auto& region = seq.turns.regions.front();
                  within += model.turnWinners(seq, region, 0.5) == model.turnWinners(seq, region, 3.5) && model.turnWinners(seq, region, 4.5) == model.turnWinners(seq, region, 7.5);
                  across += model.turnWinners(seq, region, 0.5) == model.turnWinners(seq, region, 4.5);
              }
              assert(within == 200 && across > 60 && across < 150); }
            turn.stepBeats = 4; turn.hold = false; turn.weights = {{drum, {1.0f}}, {flute, {1.0f}}}; assert(model.setTurn(seq, turn));
            // A muted candidate is out of the lottery: the other always has the floor.
            model.getTrack(flute)->muted = true;
            { owner.transport->seekToBeat(1.25); model.update(); const auto w = model.turnWinners(seq, seq.turns.regions.front(), 1.25); assert(w.size() == 1 && w[0] == drum); }
            model.getTrack(flute)->muted = false;
            // The loser is not there for a track that waits for it: the choir avoids the flute, and plays whenever the drum has the floor.
            choirPart()->pianoNotes = {{1.25, 0.5, 60, 1.0f, 1}};
            flutePart()->pianoNotes = {{1, 2, 45, 1.0f, 1}};
            assert(model.setTrackRelation(seq, choir, flute, 0));
            for(int i = 0; i < 100; ++i) {
                owner.transport->seekToBeat(1.5); choirGates = 0.0f; model.update(); model.applyAutomation();
                const auto w = model.turnWinners(seq, seq.turns.regions.front(), 1.5);
                assert((choirGates.get() > 0.5f) == (w[0] == drum));
            }
            assert(model.setTrackRelation(seq, choir, flute, -1));
            saved = model.toJson();
            model.fromJson(saved);
            assert(model.editSequence().turns.regions.size() == 1 && model.editSequence().turns.regions.front().weights.size() == 2 && model.editSequence().turns.regions.front().stepBeats == 4);
            assert(model.removeTurn(model.editSequence(), turnId) && model.editSequence().turns.regions.empty());
            // ---- Answer: the drum plays where the flute has just stopped. Flute 0..2; drum hits at 1 (flute still on),
            //      at 3 (it stopped a beat ago) and at 6 (long silent).
            auto& seq2 = model.editSequence();
            flutePart()->pianoNotes = {{0, 2, 45, 1.0f, 1}};
            drumPart()->pianoNotes = {{1, 0.5, 40, 1.0f, 1}, {3, 0.5, 40, 1.0f, 1}, {6, 0.5, 40, 1.0f, 1}};
            assert(model.setTrackRelation(seq2, drum, flute, 2));
            assert(plays(1.25, 40) == 0 && plays(3.25, 40) == 40 && plays(6.25, 40) == 0);
            assert(model.setTrackRelationAfter(seq2, drum, flute, 5.0));
            assert(plays(6.25, 40) == 40);
            saved = model.toJson();
            model.fromJson(saved);
            { const auto* r = model.getTrack(drum)->relationWith(flute); assert(r != nullptr && r->mode == 2 && r->after == 5.0); }
            assert(model.setTrackRelation(model.editSequence(), drum, flute, -1));
            {
                // ---- All together, as a piece uses them: a melody (the drum here) that shares a floor with the flute,
                //      does not start a phrase under a chord that swells loud, while the choir's swell waits for the
                //      melody's phrases. What plays is what the pass on show says, and the melody does play.
                auto& seq3 = model.editSequence();
                auto flutePart = [&]() { return model.getLane(flute, fluteClip, fluteLane); };
                choirPart()->pianoNotes = {{0, 8, 60, 1.0f, 1}};
                choirPart()->pianoShapeKind = 2; choirPart()->pianoShapeChance = 0.6f; choirPart()->pianoShapeLow = 0.3f;
                drumPart()->pianoNotes = {{1, 0.5, 40, 1.0f, 1}, {5, 0.5, 40, 1.0f, 1}};
                flutePart()->pianoNotes = {{1, 0.5, 45, 1.0f, 1}};
                assert(model.setTrackRelation(seq3, choir, drum, 0) && model.setTrackRelationReads(seq3, choir, drum, 1) && model.setTrackRelationActs(seq3, choir, drum, 2));
                assert(model.setTrackRelation(seq3, drum, choir, 0) && model.setTrackRelationReads(seq3, drum, choir, 2) && model.setTrackRelationActs(seq3, drum, choir, 1));
                assert(model.setTrackRelationRange(seq3, drum, choir, 1.0f, 0.88f, 0.92f));
                const auto id = model.addTurn(seq3, 0, 8);
                auto turn = seq3.turns.regions.front();
                turn.stepBeats = 8; turn.weights = {{drum, {1.0f}}, {flute, {1.0f}}};
                assert(model.setTurn(seq3, turn));
                int heard = 0, agree = 0;
                for(int i = 0; i < 300; ++i) {
                    owner.transport->seekToBeat(1.25); drumGates = 0.0f; model.update(); model.applyAutomation();
                    const bool on = drumGates.get() > 0.5f;
                    const auto shown = model.pianoPassNotes(seq3, *model.getTrack(drum), *model.getClip(drum, drumClip), *model.getLane(drum, drumClip, drumLane), 0);
                    heard += on; agree += !shown.empty() && shown[0].sounds == on;
                }
                std::cerr << "COMBINED heard " << heard << " of 300, the pass on show agrees " << agree << "\n";
                assert(agree == 300 && heard > 30 && heard < 100);   // (the floor half the time, no loud swell 4 times in 10: 0.2)
                assert(model.removeTurn(seq3, id));
                assert(model.setTrackRelation(seq3, choir, drum, -1) && model.setTrackRelation(seq3, drum, choir, -1));
                choirPart()->pianoShapeKind = 0;
            }
            choirPart()->pianoNotes = {{0, 4, 60, 1.0f, 1}};
        }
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
    {
        // ---- Density (ofxOceanodeTimelineDensity, kept with the Dialogue): one control that thins (below 1) or
        //      fills (above 1) what chance wrote. A timeline of its own: a melody whose notes are a coin each, and
        //      three parts whose notes are certain.
        ofxOceanodeContainer stage;
        stage.transport->setDriverMode(TransportDriverMode::External);
        ofParameter<float> pitches[4] = {{"MelPitch", 60, 0, 127}, {"OnePitch", 60, 0, 127}, {"TwoPitch", 60, 0, 127}, {"ThreePitch", 60, 0, 127}};
        ofParameter<float> gates[4] = {{"MelGate", 0, 0, 1}, {"OneGate", 0, 0, 1}, {"TwoGate", 0, 0, 1}, {"ThreeGate", 0, 0, 1}};
        ofxOceanodeParameter<float> pitchPins[4], gatePins[4];
        std::string tracks[4], clips[4], lanes[4];
        TestTimeline piece(&stage);
        piece.setSchedulingEnabled(false);
        for(int t = 0; t < 4; ++t) {
            pitchPins[t].bindParameter(pitches[t]); gatePins[t].bindParameter(gates[t]);
            stage.targets[pitchPins[t].getEscapedName()] = &pitchPins[t]; stage.targets[gatePins[t].getEscapedName()] = &gatePins[t];
            tracks[t] = piece.createTrack(t == 0 ? "Melody" : "Part " + std::to_string(t));
            const auto pb = piece.addBinding(tracks[t], pitchPins[t]), gb = piece.addBinding(tracks[t], gatePins[t]);
            const auto group = piece.createNoteGroup(tracks[t], "Notes", pb, gb, "");
            clips[t] = piece.createNoteGroupClip(tracks[t], group, "Clip", 0, 8, &lanes[t]);
            auto& notes = piece.getLane(tracks[t], clips[t], lanes[t])->pianoNotes;
            for(int n = 0; n < 16; ++n) notes.push_back({n * 0.5, 0.5, 60 + t, 1.0f, t == 0 ? 0.5f : 1.0f});
        }
        auto& seq = piece.editSequence();
        // Which notes of a track sound in the pass on show.
        auto shown = [&](int t) {
            std::vector<int> out;
            for(const auto& played : piece.pianoPassNotes(seq, *piece.getTrack(tracks[t]), *piece.getClip(tracks[t], clips[t]), *piece.getLane(tracks[t], clips[t], lanes[t]), 0))
                out.push_back(played.sounds ? 1 : 0);
            return out;
        };
        auto count = [](const std::vector<int>& sounding) { return static_cast<int>(std::count(sounding.begin(), sounding.end(), 1)); };
        auto within = [](const std::vector<int>& inner, const std::vector<int>& outer) {
            for(size_t n = 0; n < inner.size(); ++n) if(inner[n] && !outer[n]) return false;
            return inner.size() == outer.size();
        };
        auto set = [&](float amount, int acts = 2, int mode = 0, std::vector<std::string> immune = {}, std::vector<std::string> order = {},
                       std::vector<std::pair<double, float>> points = {}, bool relax = false) {
            ofxOceanodeTimelineDensity density;
            density.amount = amount; density.acts = acts; density.mode = mode; density.immune = immune; density.order = order;
            density.points = points; density.relax = relax;
            assert(piece.setDensity(seq, density));
        };
        // A new pass (new rolls), laid out while stopped.
        auto newPass = [&](double beat = 0.0) { stage.transport->pause(); stage.transport->seekToBeat(beat); piece.update(); };
        // Neutral: amount 1 and no curve is the timeline without it, whatever its other settings; the same pass is
        // compared (nothing touches the transport in between).
        int coins = 0;
        for(int i = 0; i < 60; ++i) {
            newPass();
            set(1.0f);
            const auto written = shown(0);
            assert(written.size() == 16);
            coins += count(written);
            set(1.0f, 0, 1, {tracks[1]}, {tracks[3], tracks[2]}, {}, true);
            assert(shown(0) == written && count(shown(1)) == 16 && count(shown(2)) == 16);
            assert(piece.clipPlaysInPass(seq, *piece.getTrack(tracks[0]), *piece.getClip(tracks[0], clips[0])));
        }
        assert(coins > 60 * 16 * 0.4 && coins < 60 * 16 * 0.6);
        // Nesting: what sounds at 0.4 sounds at 0.7, at 1 (as written) and at 1.5; 0 leaves nothing, 2 everything.
        // On its notes alone, then on clips too (the one clip is in or out as a whole).
        for(int acts : {0, 2}) {
            int thinned = 0, more = 0, filled = 0, total04 = 0, total15 = 0;
            for(int i = 0; i < 80; ++i) {
                newPass();
                set(0.0f, acts); const auto none = shown(0);
                set(0.4f, acts); const auto low = shown(0);
                set(0.7f, acts); const auto mid = shown(0);
                set(1.0f, acts); const auto written = shown(0);
                set(1.5f, acts); const auto high = shown(0);
                set(2.0f, acts); const auto all = shown(0);
                assert(count(none) == 0 && count(all) == 16);
                assert(within(low, mid) && within(mid, written) && within(written, high));
                thinned += count(low) < count(mid); more += count(mid) < count(written); filled += count(written) < count(high);
                total04 += count(low); total15 += count(high);
                // (a certain part is thinned too, and never filled past what it is)
                set(0.4f, acts); const auto partLow = shown(1);
                set(1.5f, acts); assert(count(shown(1)) == 16 && within(partLow, shown(1)));
            }
            std::cerr << "DENSITY acts " << acts << ": 0.4 below 0.7 in " << thinned << ", 0.7 below 1 in " << more << ", 1 below 1.5 in " << filled
                      << " of 80 passes; notes at 0.4: " << total04 << ", at 1.5: " << total15 << " of " << 80 * 16 << "\n";
            assert(thinned > 20 && more > 20 && filled > 60);
            // (on notes: a coin times 0.4, and a coin and half of the rest)
            if(acts == 0) assert(total04 > 80 * 16 * 0.14 && total04 < 80 * 16 * 0.26 && total15 > 80 * 16 * 0.68 && total15 < 80 * 16 * 0.82);
        }
        // An immune track is left as written.
        for(int i = 0; i < 40; ++i) {
            newPass();
            set(1.0f); const auto written = shown(0);
            set(0.2f, 2, 0, {tracks[0]}); assert(shown(0) == written);
            set(1.8f, 2, 0, {tracks[0]}); assert(shown(0) == written);
            set(0.0f, 2, 0, {tracks[1]}); assert(count(shown(1)) == 16 && count(shown(2)) == 0);
        }
        // One by one: with the melody immune the three parts leave in order, the last of the order first
        // (Part 3 leaves last, then Part 1; Part 2, not listed, goes first).
        for(int acts : {0, 2})
            for(int i = 0; i < 40; ++i) {
                newPass();
                const std::vector<std::string> immune{tracks[0]}, order{tracks[3], tracks[1]};
                set(0.7f, acts, 1, immune, order);
                assert(count(shown(3)) == 16 && count(shown(1)) == 16 && count(shown(2)) < 16);
                set(0.5f, acts, 1, immune, order);
                assert(count(shown(3)) == 16 && count(shown(2)) == 0);
                const auto half = shown(1);
                set(0.34f, acts, 1, immune, order);
                assert(count(shown(3)) == 16 && count(shown(2)) == 0 && within(shown(1), half));
                set(0.3f, acts, 1, immune, order);
                assert(count(shown(1)) == 0 && count(shown(2)) == 0);
                set(1.0f, acts, 1, immune, order);
                assert(count(shown(1)) == 16 && count(shown(2)) == 16 && count(shown(3)) == 16);
            }
        // A curve: 0 at the start, 2 at the end of the clip (1 in the middle). The first half is thinned, the second filled.
        {
            ofxOceanodeTimelineDensity curve;
            curve.points = {{0.0, 0.0f}, {8.0, 2.0f}};
            assert(std::abs(curve.at(2.0) - 0.5f) < 1e-6f && std::abs(curve.at(6.0) - 1.5f) < 1e-6f && curve.at(-1.0) == 0.0f && curve.at(20.0) == 2.0f);
            curve.amount = 0.5f;
            assert(std::abs(curve.at(6.0) - 0.75f) < 1e-6f);
        }
        int early = 0, late = 0, writtenEarly = 0, writtenLate = 0;
        for(int i = 0; i < 80; ++i) {
            newPass();
            set(1.0f); const auto written = shown(0);
            set(1.0f, 0, 0, {}, {}, {{0.0, 0.0f}, {8.0, 2.0f}}); const auto curved = shown(0);
            assert(curved[0] == 0);   // (density 0 on the first beat)
            for(int n = 0; n < 16; ++n) {
                if(n < 8) { assert(!curved[n] || written[n]); early += curved[n]; writtenEarly += written[n]; }
                else { assert(curved[n] || !written[n]); late += curved[n]; writtenLate += written[n]; }
            }
        }
        std::cerr << "DENSITY curve: first half " << early << " of " << writtenEarly << " written, second half " << late << " of " << writtenLate << "\n";
        assert(early < writtenEarly * 0.5 && late > writtenLate * 1.3);
        // The pass on show is what plays, with a curve: a thinned note (beat 1.5, density 0.375), a filled one
        // (beat 6.5, 1.625), and a certain part's note that only Density can hold back (and says so).
        {
            int agree = 0, heardLow = 0, heardHigh = 0, blamed = 0, partHeard = 0;
            for(int i = 0; i < 240; ++i) {
                const double beat = i % 2 == 0 ? 1.75 : 6.75;
                const size_t note = i % 2 == 0 ? 3 : 13;
                set(1.0f, 0, 0, {}, {}, {{0.0, 0.0f}, {8.0, 2.0f}});
                stage.transport->pause(); stage.transport->seekToBeat(beat); gates[0] = 0.0f; gates[1] = 0.0f; piece.update();
                const auto melody = piece.pianoPassNotes(seq, *piece.getTrack(tracks[0]), *piece.getClip(tracks[0], clips[0]), *piece.getLane(tracks[0], clips[0], lanes[0]), 0);
                const auto part = piece.pianoPassNotes(seq, *piece.getTrack(tracks[1]), *piece.getClip(tracks[1], clips[1]), *piece.getLane(tracks[1], clips[1], lanes[1]), 0);
                stage.transport->play(); piece.update(); piece.applyAutomation();
                const bool on = gates[0].get() > 0.5f, partOn = gates[1].get() > 0.5f;
                agree += melody[note].sounds == on && part[note].sounds == partOn;
                (i % 2 == 0 ? heardLow : heardHigh) += on;
                partHeard += partOn;
                assert(part[note].sounds || part[note].why == 5);
                assert(melody[note].sounds || melody[note].why == 1 || melody[note].why == 5);
                blamed += !part[note].sounds;
            }
            std::cerr << "DENSITY forecast: agrees " << agree << " of 240; heard at density 0.375: " << heardLow << ", at 1.625: " << heardHigh
                      << " of 120; the certain part held back by Density " << blamed << " times\n";
            assert(agree == 240 && heardLow > 8 && heardLow < 40 && heardHigh > 82 && heardHigh < 112 && blamed > 40 && blamed < 110);
            stage.transport->pause(); piece.update();
        }
        // On clips: the whole clip is in or out, the clip says Density held it back, and that is what plays.
        {
            int agree = 0, out = 0;
            for(int i = 0; i < 160; ++i) {
                set(0.5f, 1);
                stage.transport->pause(); stage.transport->seekToBeat(1.75); gates[1] = 0.0f; piece.update();
                bool byDensity = false;
                const bool plays = piece.clipPlaysInPass(seq, *piece.getTrack(tracks[1]), *piece.getClip(tracks[1], clips[1]), &byDensity);
                const auto part = piece.pianoPassNotes(seq, *piece.getTrack(tracks[1]), *piece.getClip(tracks[1], clips[1]), *piece.getLane(tracks[1], clips[1], lanes[1]), 0);
                assert(byDensity == !plays);
                for(const auto& played : part) assert(played.sounds == plays && (plays || played.why == 5));
                stage.transport->play(); piece.update(); piece.applyAutomation();
                agree += (gates[1].get() > 0.5f) == plays; out += !plays;
            }
            std::cerr << "DENSITY clips: the clip held back " << out << " of 160, playback agrees " << agree << "\n";
            assert(agree == 160 && out > 55 && out < 105);
            stage.transport->pause(); piece.update();
        }
        // Phrases of a track's own (2 beats: 4 notes each): below 1 whole phrases are held back, nested, and say so.
        {
            piece.getTrack(tracks[2])->phraseMin = 2.0; piece.getTrack(tracks[2])->phraseMax = 2.0;
            int fewer = 0;
            for(int i = 0; i < 60; ++i) {
                newPass();
                set(0.4f, 1); const auto low = shown(2);
                const auto why = piece.pianoPassNotes(seq, *piece.getTrack(tracks[2]), *piece.getClip(tracks[2], clips[2]), *piece.getLane(tracks[2], clips[2], lanes[2]), 0);
                set(0.8f, 1); const auto mid = shown(2);
                set(1.0f, 1); assert(count(shown(2)) == 16);
                assert(within(low, mid));
                for(int n = 0; n < 16; n += 4) assert(low[n] == low[n + 1] && low[n] == low[n + 2] && low[n] == low[n + 3]);
                for(const auto& played : why) assert(played.sounds || played.why == 5);
                fewer += count(low) < count(mid);
            }
            assert(fewer > 20);
            piece.getTrack(tracks[2])->phraseMin = 0.0; piece.getTrack(tracks[2])->phraseMax = 0.0;
        }
        // Filling a clip its own chance left out; one whose chance is 0 stays out.
        {
            int written = 0, filled = 0;
            for(int i = 0; i < 120; ++i) {
                newPass();
                piece.getClip(tracks[3], clips[3])->chance = 0.5f;
                set(1.0f, 1); const bool plays = piece.clipPlaysInPass(seq, *piece.getTrack(tracks[3]), *piece.getClip(tracks[3], clips[3]));
                set(1.6f, 1); const bool more = piece.clipPlaysInPass(seq, *piece.getTrack(tracks[3]), *piece.getClip(tracks[3], clips[3]));
                assert(more || !plays);
                assert(count(shown(3)) == (more ? 16 : 0));
                written += plays; filled += more;
                piece.getClip(tracks[3], clips[3])->chance = 0.0f;
                set(2.0f, 1); assert(!piece.clipPlaysInPass(seq, *piece.getTrack(tracks[3]), *piece.getClip(tracks[3], clips[3])));
            }
            piece.getClip(tracks[3], clips[3])->chance = 1.0f;
            std::cerr << "DENSITY fill: the clip plays " << written << " of 120 as written, " << filled << " at 1.6\n";
            assert(written > 40 && written < 80 && filled > written + 15);
        }
        // Relax: Part 1 avoids Part 3 (always there): filling alone leaves it held back, with Relax it lets some through.
        {
            assert(piece.setTrackRelation(seq, tracks[1], tracks[3], 0));
            int strict = 0, relaxed = 0;
            for(int i = 0; i < 40; ++i) {
                newPass();
                set(1.5f, 0); strict += count(shown(1));
                set(1.5f, 0, 0, {}, {}, {}, true); relaxed += count(shown(1));
                // (below 1 it changes nothing; Part 3 immune there, or its thinned notes would leave room)
                set(0.9f, 0, 0, {tracks[3]}, {}, {}, true); assert(count(shown(1)) == 0);
            }
            std::cerr << "DENSITY relax: " << strict << " notes at 1.5, " << relaxed << " of " << 40 * 16 << " with Relax\n";
            assert(strict == 0 && relaxed > 40 * 16 * 0.38 && relaxed < 40 * 16 * 0.62);
            assert(piece.setTrackRelation(seq, tracks[1], tracks[3], -1));
        }
        // ---- A Wave track in the dialogue: one decision per clip, where it starts, the same in the pass on show
        //      and in what the audio backend is told.
        {
            WaveProbe audio;
            piece.addWaveAudioProvider(&audio);
            const auto wave = piece.createWaveTrack("Hits");
            const auto early = piece.createClip(wave, "Hit", 2, 1), late = piece.createClip(wave, "Hit", 6, 1);
            set(1.0f);
            auto forecast = [&](const std::string& clip, bool* byDensity = nullptr) {
                return piece.clipPlaysInPass(seq, *piece.getTrack(wave), *piece.getClip(wave, clip), byDensity);
            };
            // (the forecast while stopped, then what plays inside each clip)
            auto heard = [&](const std::string& clip, double beat) {
                stage.transport->seekToBeat(beat); stage.transport->play(); piece.update();
                const bool on = audio.active[clip];
                stage.transport->pause(); piece.update();
                return on;
            };
            // Its own chance: half the passes, and the forecast is what plays. Nothing else set: as before.
            {
                piece.getClip(wave, early)->chance = 0.5f;
                int agree = 0, played = 0;
                for(int i = 0; i < 160; ++i) {
                    newPass(2.5);
                    const bool shownEarly = forecast(early), shownLate = forecast(late);
                    assert(shownLate);
                    stage.transport->play(); piece.update();
                    agree += audio.active[early] == shownEarly && !audio.active[late]; played += shownEarly;
                    stage.transport->seekToBeat(6.5); piece.update();   // (the same pass? a seek is a new one: only the certain clip is asked)
                    assert(audio.active[late]);
                }
                std::cerr << "WAVE chance: plays " << played << " of 160, playback agrees " << agree << "\n";
                assert(agree == 160 && played > 55 && played < 105);
                piece.getClip(wave, early)->chance = 1.0f;
            }
            // Answer: Part 1 sounds over beats 0..1.75 only. The clip at 2 comes after it (it sounded 2 beats
            // before, not now); the one at 6 has nothing to answer.
            {
                piece.getLane(tracks[1], clips[1], lanes[1])->pianoNotes = {{0, 1.75, 61, 1.0f, 1.0f}};
                assert(piece.setTrackRelation(seq, wave, tracks[1], 2));
                for(int i = 0; i < 20; ++i) {
                    newPass(2.5);
                    assert(forecast(early) && !forecast(late));
                    assert(heard(early, 2.5) && !heard(late, 6.5));
                }
                // (Avoid, read the same way: the other way round at beat 0.5 would be silence; here Part 1 is
                // silent at both starts, so both play.)
                assert(piece.setTrackRelation(seq, wave, tracks[1], 0));
                newPass(2.5); assert(forecast(early) && forecast(late));
                assert(piece.setTrackRelation(seq, wave, tracks[1], -1));
            }
            // A piano track that avoids the Wave track's clips is silent while one plays, and only then.
            {
                assert(piece.setTrackRelation(seq, tracks[2], wave, 0) && piece.setTrackRelationReads(seq, tracks[2], wave, 1));
                for(int i = 0; i < 20; ++i) {
                    newPass();
                    piece.getClip(wave, early)->chance = 1.0f; piece.setClipMuted(wave, late, false);
                    auto part = shown(2);
                    for(int n = 0; n < 16; ++n) assert(part[n] == ((n == 4 || n == 5 || n == 12 || n == 13) ? 0 : 1));
                    // (a clip that does not play in the pass is not there)
                    piece.getClip(wave, early)->chance = 0.0f; piece.setClipMuted(wave, late, true);
                    part = shown(2);
                    assert(count(part) == 16);
                }
                piece.getClip(wave, early)->chance = 1.0f; piece.setClipMuted(wave, late, false);
                // (and its level reads 1 there: a Relation on the level does the same)
                assert(piece.setTrackRelationReads(seq, tracks[2], wave, 0));
                newPass();
                { const auto part = shown(2); assert(part[4] == 0 && part[5] == 0 && part[3] == 1 && part[6] == 1); }
                assert(piece.setTrackRelation(seq, tracks[2], wave, -1));
            }
            // Turns: a region that lists the Wave track and Part 3, one seat. A clip starts only with the floor.
            {
                const auto id = piece.addTurn(seq, 0, 8);
                auto turn = *std::find_if(seq.turns.regions.begin(), seq.turns.regions.end(), [&](const auto& t) { return t.id == id; });
                turn.stepBeats = 8; turn.weights = {{wave, {1.0f}}, {tracks[3], {1.0f}}};
                assert(piece.setTurn(seq, turn));
                int floor = 0;
                for(int i = 0; i < 80; ++i) {
                    newPass(2.5);
                    const bool has = forecast(early);
                    assert(has == forecast(late) && has == (count(shown(3)) == 0));
                    stage.transport->play(); piece.update();
                    assert(audio.active[early] == has);
                    floor += has;
                }
                assert(floor > 20 && floor < 60);
                assert(piece.removeTurn(seq, id));
            }
            // Density on clips: 0 leaves no Wave clip, and says so; an immune Wave track plays.
            for(int i = 0; i < 20; ++i) {
                newPass(2.5);
                set(0.0f, 1);
                bool byDensity = false;
                assert(!forecast(early, &byDensity) && byDensity && !heard(early, 2.5));
                set(0.0f, 1, 0, {wave});
                assert(forecast(early, &byDensity) && !byDensity && heard(early, 2.5));
                set(1.0f);
                assert(forecast(early) && heard(early, 2.5));
            }
            piece.removeWaveAudioProvider(&audio);
        }
        // The scheduler rolls with Density as the frame does: at 0 no note of Part 3 is sent, at 1 they are.
        {
            std::vector<ofxOceanodeScheduledParameterEvent> queued;
            ofxOceanodeScheduling::registerParameterTarget(&gatePins[3], &piece, [&](const auto& event) { queued.push_back(event); return true; });
            piece.setSchedulingEnabled(true); piece.setSchedulingLookaheadAdaptive(false); piece.setSchedulingLookaheadMs(500);
            set(0.0f, 0);
            stage.transport->pause(); piece.update();
            stage.transport->seekToBeat(0); stage.transport->play(); piece.update(); piece.update();
            for(const auto& event : queued) assert(event.value != "1");
            stage.transport->pause(); piece.update();
            queued.clear();
            set(1.0f, 0);
            stage.transport->seekToBeat(0); stage.transport->play(); piece.update(); piece.update();
            assert(std::any_of(queued.begin(), queued.end(), [](const auto& event) { return event.value == "1"; }));
            stage.transport->pause(); piece.update();
            ofxOceanodeScheduling::unregisterOwner(&piece);
            piece.setSchedulingEnabled(false);
        }
        // Saved and loaded; the default is not written; an edit is a step that undoes.
        set(1.0f);
        assert(piece.toJson().dump().find("\"density\"") == std::string::npos);
        set(0.6f, 0, 1, {tracks[1]}, {tracks[3], tracks[2]}, {{4.0, 1.5f}, {0.0, 0.5f}}, true);
        const auto kept = piece.toJson();
        assert(kept.dump().find("\"density\"") != std::string::npos);
        piece.fromJson(kept);
        {
            const auto& density = piece.editSequence().turns.density;
            assert(std::abs(density.amount - 0.6f) < 1e-6f && density.acts == 0 && density.mode == 1 && density.relax);
            assert(density.immune == std::vector<std::string>{tracks[1]} && (density.order == std::vector<std::string>{tracks[3], tracks[2]}));
            assert(density.points.size() == 2 && density.points[0].first == 0.0 && density.points[0].second == 0.5f && density.points[1].first == 4.0);
            auto& loaded = piece.editSequence();
            piece.beginTimelineEdit(loaded);
            auto edited = density; edited.amount = 1.4f;
            assert(piece.setDensity(loaded, edited));
            assert(piece.endTimelineEdit(loaded) && loaded.turns.density.amount == 1.4f);
            assert(piece.undoTimelineEdit(loaded) && std::abs(loaded.turns.density.amount - 0.6f) < 1e-6f);
        }
    }
    {
        // ---- A Drum Grid track in the chance dialogue: its hits are decided as a Piano Roll's notes are
        //      (Relations, Turns, phrases, Density), other tracks read them, and the pass on show covers them.
        ofxOceanodeContainer room;
        room.transport->setDriverMode(TransportDriverMode::External);
        ofParameter<float> leadPitches("LeadPitch", 60, 0, 127), leadGates("LeadGate", 0, 0, 1);
        ofParameter<std::vector<float>> kitGates{"KitGate", {0, 0}, {0}, {1}}, kitPitches{"KitPitch", {60, 60}, {0}, {127}};
        ofxOceanodeParameter<float> leadPitch, leadGate;
        ofxOceanodeParameter<std::vector<float>> kitGate, kitPitch;
        leadPitch.bindParameter(leadPitches); leadGate.bindParameter(leadGates); kitGate.bindParameter(kitGates); kitPitch.bindParameter(kitPitches);
        room.targets[leadPitch.getEscapedName()] = &leadPitch; room.targets[leadGate.getEscapedName()] = &leadGate;
        room.targets[kitGate.getEscapedName()] = &kitGate; room.targets[kitPitch.getEscapedName()] = &kitPitch;
        TestTimeline band(&room);
        band.setSchedulingEnabled(false);
        const auto lead = band.createTrack("Lead");
        std::string leadClip, leadLane, kitClip, kitLane;
        {
            const auto pb = band.addBinding(lead, leadPitch), gb = band.addBinding(lead, leadGate);
            leadClip = band.createNoteGroupClip(lead, band.createNoteGroup(lead, "Notes", pb, gb, ""), "Lead", 0, 8, &leadLane);
        }
        const auto kit = band.createTrack("Kit");
        {
            const auto pb = band.addBinding(kit, kitPitch), gb = band.addBinding(kit, kitGate);
            kitClip = band.createNoteGroupClip(kit, band.createNoteGroup(kit, "Kit", pb, gb, ""), "Beat", 0, 8, &kitLane, ofxOceanodeTimelineLaneType::DrumGrid);
        }
        auto& tune = band.editSequence();
        auto grid = [&]() -> ofxOceanodeTimelineLane& { return *band.getLane(kit, kitClip, kitLane); };
        auto leadPart = [&]() -> ofxOceanodeTimelineLane& { return *band.getLane(lead, leadClip, leadLane); };
        assert(grid().type == ofxOceanodeTimelineLaneType::DrumGrid);
        // One row of 8 beats: 16 hits, half a beat each (the gate open for a quarter).
        auto hitsEvery = [&](float probability, int count = 16, double length = 0.5) {
            auto& lane = grid();
            lane.drumRows.resize(1);
            lane.drumRows[0].length = 8.0; lane.drumRows[0].slot = 0; lane.drumRows[0].steps.clear();
            lane.probabilityEnabled = true;
            for(int n = 0; n < count; ++n) {
                ofxOceanodeTimelineDrumStep step;
                step.beat = n * 0.5; step.length = length; step.gate = 0.5f; step.velocity = 1.0f; step.probability = probability;
                lane.drumRows[0].steps.push_back(step);
            }
           
        };
        auto shownHits = [&]() {
            std::vector<int> out;
            for(const auto& hit : band.drumPassHits(tune, *band.getTrack(kit), *band.getClip(kit, kitClip), grid(), 0)) out.push_back(hit.sounds ? 1 : 0);
            return out;
        };
        auto shownLead = [&]() {
            std::vector<int> out;
            for(const auto& played : band.pianoPassNotes(tune, *band.getTrack(lead), *band.getClip(lead, leadClip), leadPart(), 0)) out.push_back(played.sounds ? 1 : 0);
            return out;
        };
        auto count = [](const std::vector<int>& sounding) { return static_cast<int>(std::count(sounding.begin(), sounding.end(), 1)); };
        auto within = [](const std::vector<int>& inner, const std::vector<int>& outer) {
            for(size_t n = 0; n < inner.size(); ++n) if(inner[n] && !outer[n]) return false;
            return inner.size() == outer.size();
        };
        auto newPass = [&](double beat = 0.0) { room.transport->pause(); room.transport->seekToBeat(beat); band.update(); };
        // The pass on show for hit `n`, laid out while stopped, then whether its gate opens when played there.
        auto agrees = [&](int n, bool* heard = nullptr) {
            room.transport->pause(); room.transport->seekToBeat(n * 0.5 + 0.1); kitGates = std::vector<float>{0, 0}; band.update();
            const auto shown = shownHits();
            room.transport->play(); band.update(); band.applyAutomation();
            const bool on = kitGates.get()[0] > 0.5f;
            room.transport->pause(); band.update();
            if(heard != nullptr) *heard = on;
            return static_cast<size_t>(n) < shown.size() && (shown[static_cast<size_t>(n)] != 0) == on;
        };
        auto density = [&](float amount, int acts = 0, std::vector<std::string> immune = {}) {
            ofxOceanodeTimelineDensity d;
            d.amount = amount; d.acts = acts; d.immune = immune;
            assert(band.setDensity(tune, d));
        };
        leadPart().pianoNotes = {{0, 4, 60, 1.0f, 1.0f}};
        // Nothing set: every hit decided by its own probability, the very roll of before (and the pass on show
        // is that roll, and what plays). A Turns region that lists the kit alone goes through the dialogue and
        // changes nothing either.
        {
            hitsEvery(0.5f);
            int agree = 0, total = 0;
            for(int i = 0; i < 60; ++i) {
                newPass();
                assert(!band.drumTrackInDialogue(&tune, *band.getTrack(kit)));
                const auto shown = shownHits();
                assert(shown.size() == 16);
                const uint64_t epoch = band.passContext(tune).epoch();
                for(int n = 0; n < 16; ++n)
                    assert((shown[n] != 0) == ofxOceanodeTimelineDrumGrid::probabilityPasses(grid(), grid().drumRows[0].steps[n], 0, 0, epoch));
                total += count(shown);
                const auto id = band.addTurn(tune, 0, 8);
                auto turn = *std::find_if(tune.turns.regions.begin(), tune.turns.regions.end(), [&](const auto& t) { return t.id == id; });
                turn.stepBeats = 8; turn.weights = {{kit, {1.0f}}};
                assert(band.setTurn(tune, turn) && band.drumTrackInDialogue(&tune, *band.getTrack(kit)));
                assert(shownHits() == shown);
                assert(band.removeTurn(tune, id));
                agree += agrees(i % 16);
            }
            assert(agree == 60 && total > 60 * 16 * 0.4 && total < 60 * 16 * 0.6);
            hitsEvery(1.0f);
            newPass(); assert(count(shownHits()) == 16);
        }
        // The kit avoids the lead's held note (beats 0..4): silent under it, playing after, and it says who.
        {
            assert(band.setTrackRelation(tune, kit, lead, 0) && band.setTrackRelationReads(tune, kit, lead, 2));
            int agree = 0;
            for(int i = 0; i < 40; ++i) {
                newPass();
                const auto shown = shownHits();
                for(int n = 0; n < 16; ++n) assert(shown[n] == (n < 8 ? 0 : 1));
                const auto& hits = band.drumPassHits(tune, *band.getTrack(kit), *band.getClip(kit, kitClip), grid(), 0);
                assert(hits[3].why == 4 && hits[3].by == lead);
                bool heard = false;
                agree += agrees(i % 2 == 0 ? 3 : 11, &heard);
                assert(heard == (i % 2 != 0));
            }
            assert(agree == 40);
            assert(band.setTrackRelation(tune, kit, lead, -1));
        }
        // The lead answers the kit: one hit at beat 0 (a beat long). The note at 2 comes after it; the one at 6
        // has nothing to answer. And the lead avoiding the kit's level is silent on the hit, not after it.
        {
            hitsEvery(1.0f, 1, 1.0);
            leadPart().pianoNotes = {{0.5, 0.25, 60, 1.0f, 1.0f}, {2, 0.5, 60, 1.0f, 1.0f}, {6, 0.5, 60, 1.0f, 1.0f}};
           
            assert(band.setTrackRelation(tune, lead, kit, 2));
            for(int i = 0; i < 20; ++i) {
                newPass();
                assert((shownLead() == std::vector<int>{0, 1, 0}));
                room.transport->seekToBeat(2.25); leadGates = 0.0f; room.transport->play(); band.update(); band.applyAutomation();
                assert(leadGates.get() > 0.5f);
                room.transport->seekToBeat(6.25); leadGates = 0.0f; band.update(); band.applyAutomation();
                assert(leadGates.get() < 0.5f);
            }
            assert(band.setTrackRelation(tune, lead, kit, 0));
            newPass(); assert((shownLead() == std::vector<int>{0, 1, 1}));
            // (a muted kit is not there)
            band.getTrack(kit)->muted = true;
            newPass(); assert((shownLead() == std::vector<int>{1, 1, 1}));
            band.getTrack(kit)->muted = false;
            assert(band.setTrackRelation(tune, lead, kit, -1));
            leadPart().pianoNotes = {{0, 4, 60, 1.0f, 1.0f}};
            hitsEvery(1.0f);
        }
        // Turns: one seat for the kit and the lead. One of them has everything, the other nothing.
        {
            const auto id = band.addTurn(tune, 0, 8);
            auto turn = *std::find_if(tune.turns.regions.begin(), tune.turns.regions.end(), [&](const auto& t) { return t.id == id; });
            turn.stepBeats = 8; turn.weights = {{kit, {1.0f}}, {lead, {1.0f}}};
            assert(band.setTurn(tune, turn));
            int kitHas = 0, agree = 0;
            for(int i = 0; i < 80; ++i) {
                newPass();
                const int hits = count(shownHits()), notes = count(shownLead());
                assert((hits == 16 && notes == 0) || (hits == 0 && notes == 1));
                if(hits == 0) { const auto& why = band.drumPassHits(tune, *band.getTrack(kit), *band.getClip(kit, kitClip), grid(), 0); assert(why[5].why == 3 && why[5].by == lead); }
                kitHas += hits == 16;
                agree += agrees(5);
            }
            assert(agree == 80 && kitHas > 20 && kitHas < 60);
            assert(band.removeTurn(tune, id));
        }
        // Density on hits that are a coin each: nested; 0 leaves none, 2 all; an immune kit is as written; a
        // certain hit held back says Density; and it is what plays.
        {
            hitsEvery(0.5f);
            int thinned = 0, filled = 0, agree = 0;
            for(int i = 0; i < 80; ++i) {
                newPass();
                density(0.0f); const auto none = shownHits();
                density(0.4f); const auto low = shownHits();
                density(0.7f); const auto mid = shownHits();
                density(1.0f); const auto written = shownHits();
                density(1.5f); const auto high = shownHits();
                density(2.0f); const auto all = shownHits();
                assert(count(none) == 0 && count(all) == 16);
                assert(within(low, mid) && within(mid, written) && within(written, high));
                thinned += count(low) < count(written); filled += count(written) < count(high);
                density(0.0f, 0, {kit}); assert(shownHits() == written);
                density(0.0f, 2, {kit}); assert(shownHits() == written);
                density(i % 2 == 0 ? 0.4f : 1.5f);
                agree += agrees(i % 16);
            }
            std::cerr << "DRUM density: 0.4 below 1 in " << thinned << ", 1 below 1.5 in " << filled << " of 80 passes; playback agrees " << agree << "\n";
            assert(thinned > 60 && filled > 60 && agree == 80);
            hitsEvery(1.0f);
            int blamed = 0;
            for(int i = 0; i < 20; ++i) {
                newPass(); density(0.5f);
                for(const auto& hit : band.drumPassHits(tune, *band.getTrack(kit), *band.getClip(kit, kitClip), grid(), 0)) { assert(hit.sounds || hit.why == 5); blamed += !hit.sounds; }
                // (on clips: the whole clip of the kit is in or out, and says so)
                density(0.5f, 1);
                bool byDensity = false;
                const bool plays = band.clipPlaysInPass(tune, *band.getTrack(kit), *band.getClip(kit, kitClip), &byDensity);
                assert(count(shownHits()) == (plays ? 16 : 0) && byDensity == !plays);
            }
            assert(blamed > 100 && blamed < 220);
            density(1.0f);
        }
        // Phrases of the kit's own (2 beats: 4 hits each) at a chance of a half: whole phrases, about half of them.
        {
            band.getTrack(kit)->phraseMin = 2.0; band.getTrack(kit)->phraseMax = 2.0; band.getTrack(kit)->phraseChance = 0.5f;
           
            int total = 0, agree = 0;
            for(int i = 0; i < 80; ++i) {
                newPass();
                const auto shown = shownHits();
                for(int n = 0; n < 16; n += 4) assert(shown[n] == shown[n + 1] && shown[n] == shown[n + 2] && shown[n] == shown[n + 3]);
                for(const auto& hit : band.drumPassHits(tune, *band.getTrack(kit), *band.getClip(kit, kitClip), grid(), 0)) assert(hit.sounds || hit.why == 2);
                total += count(shown);
                agree += agrees(i % 16);
            }
            std::cerr << "DRUM phrases: " << total << " hits of " << 80 * 16 << ", playback agrees " << agree << "\n";
            assert(agree == 80 && total > 80 * 16 * 0.38 && total < 80 * 16 * 0.62);
            band.getTrack(kit)->phraseMin = 0.0; band.getTrack(kit)->phraseMax = 0.0; band.getTrack(kit)->phraseChance = 1.0f;
           
        }
        // The scheduler decides as the frame does: under the lead's note no hit is sent.
        {
            assert(band.setTrackRelation(tune, kit, lead, 0) && band.setTrackRelationReads(tune, kit, lead, 2));
            std::vector<ofxOceanodeScheduledParameterEvent> queued;
            ofxOceanodeScheduling::registerParameterTarget(&kitGate, &band, [&](const auto& event) { queued.push_back(event); return true; });
            band.setSchedulingEnabled(true); band.setSchedulingLookaheadAdaptive(false); band.setSchedulingLookaheadMs(500);
            room.transport->pause(); band.update();
            room.transport->seekToBeat(0); room.transport->play(); band.update(); band.update();
            auto opens = [](const ofxOceanodeScheduledParameterEvent& event) { return ofToFloat(ofSplitString(event.value, ",").front()) > 0.5f; };
            for(const auto& event : queued) assert(!opens(event));
            room.transport->pause(); band.update();
            queued.clear();
            assert(band.setTrackRelation(tune, kit, lead, -1));
            room.transport->seekToBeat(0); room.transport->play(); band.update(); band.update();
            assert(std::any_of(queued.begin(), queued.end(), opens));
            room.transport->pause(); band.update();
            ofxOceanodeScheduling::unregisterOwner(&band);
            band.setSchedulingEnabled(false);
        }
        // ---- Silence (ofxOceanodeTimelineSilence): before a downbeat (every 8 beats, for 2: beats 6..8) nothing
        //      new starts in a window that won its draw, on any track that is not immune; what sounds rings on.
        {
            WaveProbe audio;
            band.addWaveAudioProvider(&audio);
            const auto wave = band.createWaveTrack("Hits");
            const auto before = band.createClip(wave, "Long", 5, 2), inside = band.createClip(wave, "Hit", 6.5, 1);
            hitsEvery(1.0f);
            // The lead: a note before the window, one begun before it that sounds through it, one that starts inside.
            leadPart().pianoNotes = {{2, 0.5, 60, 1.0f, 1.0f}, {5, 2.5, 62, 1.0f, 1.0f}, {6.5, 0.5, 64, 1.0f, 1.0f}};
            auto silence = [&](float chance, std::vector<std::string> immune = {}, int seed = 0, double every = 8.0, double length = 2.0) {
                ofxOceanodeTimelineSilence q;
                q.chance = chance; q.every = every; q.length = length; q.immune = immune; q.seed = seed;
                assert(band.setSilence(tune, q));
            };
            auto waveShown = [&](const std::string& clip, bool* bySilence = nullptr) {
                return band.clipPlaysInPass(tune, *band.getTrack(wave), *band.getClip(wave, clip), nullptr, bySilence);
            };
            // Off (a chance of 0, whatever the rest): as without it.
            for(int i = 0; i < 20; ++i) {
                newPass();
                assert(band.setSilence(tune, ofxOceanodeTimelineSilence()));
                const auto hits = shownHits(); const auto notes = shownLead();
                silence(0.0f, {kit}, 7, 4.0, 3.0);
                assert(shownHits() == hits && shownLead() == notes && count(hits) == 16 && count(notes) == 3 && waveShown(inside));
                assert(!band.drumTrackInDialogue(&tune, *band.getTrack(kit)));
            }
            // Certain: no note, hit or Wave clip starts in the window, and each says Silence; what began before
            // it is still there, and still sounds when played.
            for(int i = 0; i < 20; ++i) {
                newPass();
                silence(1.0f);
                assert((shownLead() == std::vector<int>{1, 1, 0}));
                const auto& notes = band.pianoPassNotes(tune, *band.getTrack(lead), *band.getClip(lead, leadClip), leadPart(), 0);
                assert(notes[2].why == 6);
                const auto& hits = band.drumPassHits(tune, *band.getTrack(kit), *band.getClip(kit, kitClip), grid(), 0);
                for(int n = 0; n < 16; ++n) assert(hits[n].sounds == (n < 12) && (n < 12 || hits[n].why == 6));
                bool bySilence = false;
                assert(!waveShown(inside, &bySilence) && bySilence && waveShown(before, &bySilence) && !bySilence);
                assert(band.silenceInPass(tune, 1));
                // (played inside the window: the long note and the long clip ring on; nothing new opens)
                room.transport->seekToBeat(6.6); leadGates = 0.0f; kitGates = std::vector<float>{0, 0}; room.transport->play(); band.update(); band.applyAutomation();
                assert(leadGates.get() > 0.5f && leadPitches.get() == 62.0f && kitGates.get()[0] < 0.5f && audio.active[before] && !audio.active[inside]);
                room.transport->pause(); band.update();
                // Density at 2 fills nothing there.
                density(2.0f, 2);
                assert((shownLead() == std::vector<int>{1, 1, 0}) && count(shownHits()) == 12 && !waveShown(inside));
                density(1.0f);
                // An immune track keeps starting things.
                silence(1.0f, {lead, wave});
                assert(count(shownLead()) == 3 && count(shownHits()) == 12 && waveShown(inside));
                silence(1.0f, {kit});
                assert(count(shownHits()) == 16 && count(shownLead()) == 2);
            }
            // A coin: about half the passes, and the pass on show is what plays (the hit at beat 6.5).
            {
                int won = 0, agree = 0;
                for(int i = 0; i < 160; ++i) {
                    silence(0.5f);
                    newPass(6.6);
                    kitGates = std::vector<float>{0, 0};
                    const bool happens = band.silenceInPass(tune, 1);
                    assert(count(shownHits()) == (happens ? 12 : 16) && waveShown(inside) == !happens);
                    room.transport->play(); band.update(); band.applyAutomation();
                    agree += (kitGates.get()[0] > 0.5f) == !happens && audio.active[inside] == !happens;
                    room.transport->pause(); band.update();
                    won += happens;
                }
                std::cerr << "SILENCE: the window happens in " << won << " of 160 passes, playback agrees " << agree << "\n";
                assert(agree == 160 && won > 55 && won < 105);
            }
            // A seed: the same windows in every pass (and not the same answer for every window).
            {
                std::vector<int> first;
                for(int i = 0; i < 20; ++i) {
                    newPass();
                    silence(0.5f, {}, 11);
                    std::vector<int> pattern;
                    for(int window = 1; window <= 40; ++window) pattern.push_back(band.silenceInPass(tune, window) ? 1 : 0);
                    if(i == 0) first = pattern;
                    assert(pattern == first);
                }
                assert(count(first) > 8 && count(first) < 32);
            }
            // Saved and loaded; off is not written; an edit undoes.
            assert(band.setSilence(tune, ofxOceanodeTimelineSilence()));
            assert(band.toJson().dump().find("\"silence\"") == std::string::npos);
            silence(0.5f, {kit}, 3, 16.0, 4.0);
            {
                const auto kept = band.toJson();
                assert(kept.dump().find("\"silence\"") != std::string::npos);
                band.removeWaveAudioProvider(&audio);
                band.fromJson(kept);
                auto& loaded = band.editSequence();
                const auto& q = loaded.turns.silence;
                assert(q.chance == 0.5f && q.every == 16.0 && q.length == 4.0 && q.offset == 0.0 && q.seed == 3 && q.immune == std::vector<std::string>{kit});
                band.beginTimelineEdit(loaded);
                auto edited = q; edited.chance = 0.25f;
                assert(band.setSilence(loaded, edited) && band.endTimelineEdit(loaded) && loaded.turns.silence.chance == 0.25f);
                assert(band.undoTimelineEdit(loaded) && loaded.turns.silence.chance == 0.5f);
                assert(band.setSilence(loaded, ofxOceanodeTimelineSilence()));
            }
        }
        // The Dialogue's measure counts the kit.
        {
            const auto stats = band.dialogueStatistics(band.editSequence(), 4);
            assert(std::find(stats.trackIds.begin(), stats.trackIds.end(), kit) != stats.trackIds.end());
        }
    }
    std::cout << "Piano Relation passed: Avoid, Follow, amount, level range, own probability, slides, a source by chance, clip chance, a missing track, persistence, Density (neutral, nesting, immune, one by one, a curve, the pass on show, clips, phrases, filling, Relax, Wave tracks, the scheduler, saved), Drum Grid tracks (as before without settings, Avoid, Answer, Turns, Density, phrases, the scheduler), Silence (off, certain, immune, a coin, a seed, not filled, saved), the track's Relations (several at once, a chain, whole clips, two that hold one with each other, the whole clip, the swell, held notes, a muted track, phrases, Turns, Answer), the scheduler.\n";
    return 0;
}
'''

if __name__ == '__main__':
    fixture.main(cases=CASES)
