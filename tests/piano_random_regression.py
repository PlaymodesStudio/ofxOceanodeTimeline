#!/usr/bin/env python3
"""Verify the Rndm tab: random octave, pitch, position, duration and velocity deviation of piano notes, directions, persistence."""
import timeline_regression as fixture

CASES = fixture.CASES.split('int main()')[0] + r'''
int main() {
    ofSeedRandom();
    ofxOceanodeContainer owner;
    owner.transport->setDriverMode(TransportDriverMode::External);
    ofParameter<float> pitches("Pitch", 72, 0, 127), gates("Gate", 0, 0, 1);
    ofxOceanodeParameter<float> pitch, gate;
    pitch.bindParameter(pitches); gate.bindParameter(gates);
    owner.targets[pitch.getEscapedName()] = &pitch;
    owner.targets[gate.getEscapedName()] = &gate;
    TestTimeline model(&owner);
    model.setSchedulingEnabled(false);
    const auto t = model.createTrack("Instrument");
    const auto pb = model.addBinding(t, pitch), gb = model.addBinding(t, gate);
    const auto group = model.createNoteGroup(t, "Notes", pb, gb, "");
    std::string l;
    const auto c = model.createNoteGroupClip(t, group, "Phrase", 0, 4, &l);
    auto* lane = model.getLane(t, c, l);
    lane->pianoNotes = {{0, 3, 60, 0.8f, 1}};
    auto playAt = [&](double beat) { owner.transport->seekToBeat(beat); model.update(); model.applyAutomation(); };
    auto heardOver = [&](int starts) {
        std::set<int> heard;
        for(int i = 0; i < starts; ++i) {
            playAt(0.5);
            const int p = static_cast<int>(std::lround(pitches.get()));
            near(gates, 1);
            // Stable while playing through the same start.
            model.update(); model.applyAutomation(); assert(std::lround(pitches.get()) == p);
            heard.insert(p);
        }
        return heard;
    };
    owner.transport->play();
    // Off by default: the note plays as written.
    assert(heardOver(20) == std::set<int>({60}));
    // Octave, always, up to 2 octaves either way.
    lane = model.getLane(t, c, l);
    lane->randomOctave = 1.0f; lane->randomOctaveRange = 2;
    assert(heardOver(120) == std::set<int>({36, 48, 72, 84}));
    // Up only, then down only.
    lane = model.getLane(t, c, l);
    lane->randomOctaveDirection = 1;
    assert(heardOver(60) == std::set<int>({72, 84}));
    lane = model.getLane(t, c, l);
    lane->randomOctaveDirection = 2; lane->randomOctaveRange = 1;
    assert(heardOver(30) == std::set<int>({48}));
    // Half the time: some starts keep the written note.
    lane = model.getLane(t, c, l);
    lane->randomOctave = 0.5f;
    int kept = 0;
    for(int i = 0; i < 200; ++i) { playAt(0.5); kept += std::lround(pitches.get()) == 60; }
    assert(kept > 60 && kept < 140);
    // Pitch, always, up to 2 semitones down; the preview shows the same notes.
    lane = model.getLane(t, c, l);
    lane->randomOctave = 0.0f; lane->randomPitch = 1.0f; lane->randomPitchRange = 2; lane->randomPitchDirection = 2;
    assert(heardOver(60) == std::set<int>({58, 59}));
    std::vector<ofxOceanodeTimelinePianoNote> preview;
    playAt(0.5);
    assert(model.pianoRepeatNotes(t, c, l, 0, preview) && preview.size() == 1);
    assert(preview[0].pitch == std::lround(pitches.get()));
    // Snapping to the lane's scale: only scale keys (C major: 57, 59, 60 + 2 -> 62).
    lane = model.getLane(t, c, l);
    lane->randomPitchRange = 3; lane->randomPitchDirection = 0;
    lane->pianoScaleEnabled = true; lane->pianoScaleSnap = true; lane->pianoScaleMask = 0xAB5;
    assert(heardOver(80) == std::set<int>({57, 59, 62}));
    // Position, duration and velocity: by any amount up to the range, in
    // the direction set; pitch stays as written.
    lane = model.getLane(t, c, l);
    lane->randomPitch = 0.0f; lane->pianoScaleEnabled = false; lane->pianoScaleSnap = false;
    lane->pianoNotes = {{1, 1, 60, 0.5f, 1}};
    const double grid = std::max(1.0 / 96.0, lane->beatsPerStep);
    struct Span { double low = 1e9, high = -1e9; void add(double v) { low = std::min(low, v); high = std::max(high, v); } };
    auto spans = [&](Span& start, Span& length, Span& velocity) {
        start = length = velocity = Span();
        for(int repeat = 0; repeat < 200; ++repeat) {
            assert(model.pianoRepeatNotes(t, c, l, repeat, preview) && preview.size() == 1 && preview[0].pitch == 60);
            start.add(preview[0].startBeat); length.add(preview[0].durationBeats); velocity.add(preview[0].velocity);
        }
    };
    Span start, length, velocity;
    lane->randomOffset = 1.0f; lane->randomOffsetRange = 50; lane->randomOffsetDirection = 1;
    spans(start, length, velocity);
    assert(start.low >= 1.0 && start.high <= 1.0 + 0.5 * grid + 1e-9 && start.high > 1.0 + 0.3 * grid);
    assert(length.low == 1.0 && length.high == 1.0 && velocity.low == 0.5f && velocity.high == 0.5f);
    lane->randomOffsetDirection = 2;
    spans(start, length, velocity);
    assert(start.high <= 1.0 && start.low >= 1.0 - 0.5 * grid - 1e-9 && start.low < 1.0 - 0.3 * grid);
    lane->randomOffsetDirection = 0;
    spans(start, length, velocity);
    assert(start.low < 1.0 - 0.3 * grid && start.high > 1.0 + 0.3 * grid && start.low >= 1.0 - 0.5 * grid - 1e-9);
    // A note at the clip's start cannot play before it.
    lane->pianoNotes = {{0, 1, 60, 0.5f, 1}}; lane->randomOffsetDirection = 2;
    spans(start, length, velocity);
    assert(start.low == 0.0 && start.high == 0.0);
    lane->randomOffset = 0.0f;
    lane->randomLength = 1.0f; lane->randomLengthRange = 100; lane->randomLengthDirection = 2;
    spans(start, length, velocity);
    assert(start.low == 0.0 && start.high == 0.0 && length.high <= 1.0 && length.low < 1.0 - 0.6 * std::min(grid, 1.0) &&
           length.low >= std::max(1.0 / 96.0, 1.0 - grid) - 1e-9);
    lane->randomLengthDirection = 1;
    spans(start, length, velocity);
    assert(length.low >= 1.0 && length.high > 1.0 + 0.6 * grid && length.high <= 1.0 + grid + 1e-9);
    lane->randomLength = 0.0f;
    lane->randomVelocity = 1.0f; lane->randomVelocityRange = 20; lane->randomVelocityDirection = 1;
    spans(start, length, velocity);
    assert(length.low == 1.0 && length.high == 1.0 && velocity.low >= 0.5f && velocity.high > 0.62f && velocity.high <= 0.7f + 1e-6f);
    lane->randomVelocityDirection = 0;
    spans(start, length, velocity);
    assert(velocity.low < 0.38f && velocity.low >= 0.3f - 1e-6f && velocity.high > 0.62f && velocity.high <= 0.7f + 1e-6f);
    // Half the time: some repeats keep the written velocity.
    lane->randomVelocity = 0.5f;
    int plain = 0;
    for(int repeat = 0; repeat < 200; ++repeat) { model.pianoRepeatNotes(t, c, l, repeat, preview); plain += preview[0].velocity == 0.5f; }
    assert(plain > 60 && plain < 140);
    lane->randomVelocity = 0.0f;
    // Saved with the lane; older presets load with no deviation.
    lane = model.getLane(t, c, l);
    lane->randomOffset = 0.4f; lane->randomOffsetRange = 150; lane->randomOffsetDirection = 2;
    lane->randomLength = 0.6f; lane->randomLengthRange = 75; lane->randomLengthDirection = 1;
    lane->randomVelocity = 0.2f; lane->randomVelocityRange = 35; lane->randomVelocityDirection = 2;
    lane->randomOctave = 0.3f; lane->randomOctaveRange = 3; lane->randomOctaveDirection = 1;
    lane->randomPitch = 0.7f; lane->randomPitchRange = 5; lane->randomPitchDirection = 2;
    const auto saved = model.toJson();
    model.fromJson(saved);
    lane = model.getLane(t, c, l);
    assert(std::abs(lane->randomOctave - 0.3f) < 1e-6f && lane->randomOctaveRange == 3 && lane->randomOctaveDirection == 1);
    assert(std::abs(lane->randomPitch - 0.7f) < 1e-6f && lane->randomPitchRange == 5 && lane->randomPitchDirection == 2);
    assert(std::abs(lane->randomOffset - 0.4f) < 1e-6f && lane->randomOffsetRange == 150 && lane->randomOffsetDirection == 2);
    assert(std::abs(lane->randomLength - 0.6f) < 1e-6f && lane->randomLengthRange == 75 && lane->randomLengthDirection == 1);
    assert(std::abs(lane->randomVelocity - 0.2f) < 1e-6f && lane->randomVelocityRange == 35 && lane->randomVelocityDirection == 2);
    auto legacy = saved;
    for(auto& track : legacy["tracks"]) for(auto& clip : track["clips"]) for(auto& laneJson : clip["lanes"])
        laneJson.erase("randomDeviation");
    model.fromJson(legacy);
    lane = model.getLane(t, c, l);
    assert(!lane->randomDeviates() && lane->randomOctave == 0.0f && lane->randomPitch == 0.0f);
    assert(!model.pianoRepeatNotes(t, c, l, 0, preview));
    std::cout << "Piano random deviation passed: octave, pitch, position, duration and velocity, directions, chance, scale snap, preview and persistence.\n";
}
'''

if __name__ == '__main__':
    fixture.main(cases=CASES)
