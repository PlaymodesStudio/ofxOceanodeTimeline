#!/usr/bin/env python3
"""A Piano Roll lane's gate delay (ofxOceanodeTimelineLane::pianoGateDelayMs): a note's pitch is set when it starts,
its gate opens the delay later; 0 = together; saved and loaded."""
import timeline_regression as fixture

CASES = fixture.CASES.split('int main()')[0] + r'''
int main() {
    ofSeedRandom();
    ofxOceanodeContainer owner;
    owner.transport->setDriverMode(TransportDriverMode::External);
    ofParameter<float> pitches("Pitch", 20, 0, 127), gates("Gate", 0, 0, 1);
    ofxOceanodeParameter<float> pitch, gate;
    pitch.bindParameter(pitches); gate.bindParameter(gates);
    owner.targets[pitch.getEscapedName()] = &pitch; owner.targets[gate.getEscapedName()] = &gate;
    TestTimeline model(&owner);
    model.setSchedulingEnabled(false);
    const auto t = model.createTrack("Drum");
    const auto pb = model.addBinding(t, pitch), gb = model.addBinding(t, gate);
    const auto group = model.createNoteGroup(t, "Notes", pb, gb, "");
    std::string l;
    const auto c = model.createNoteGroupClip(t, group, "Hits", 0, 8, &l);
    auto lane = [&]() { return model.getLane(t, c, l); };
    lane()->pianoMonophonic = true;
    lane()->pianoNotes = {{1, 1, 40, 1.0f, 1}, {4, 1, 52, 1.0f, 1}};
    owner.transport->play();
    auto at = [&](double beat) { owner.transport->seekToBeat(beat); gates = 0.0f; model.update(); model.applyAutomation(); };
    // No delay: pitch and gate together.
    at(4.0005); assert(std::lround(pitches.get()) == 52 && gates.get() > 0.5f);
    // 50 ms: right after the note starts its pitch is set and its gate still closed; later it is open.
    lane()->pianoGateDelayMs = 50.0f;
    at(4.0005); assert(std::lround(pitches.get()) == 52 && gates.get() < 0.5f);
    at(4.9);    assert(std::lround(pitches.get()) == 52 && gates.get() > 0.5f);
    at(1.0005); assert(std::lround(pitches.get()) == 40 && gates.get() < 0.5f);
    at(1.9);    assert(gates.get() > 0.5f);
    at(2.5);    assert(gates.get() < 0.5f);        // the note's end is where it was
    // Saved and loaded; absent at 0.
    auto saved = model.toJson();
    assert(saved.dump().find("pianoGateDelayMs") != std::string::npos);
    model.fromJson(saved);
    near(lane()->pianoGateDelayMs, 50.0);
    lane()->pianoGateDelayMs = 0.0f;
    assert(model.toJson().dump().find("pianoGateDelayMs") == std::string::npos);
    at(4.0005); assert(gates.get() > 0.5f);
    std::cout << "Piano gate delay passed: the pitch leads the gate, the end stays, persistence.\\n";
    return 0;
}
'''

if __name__ == '__main__':
    fixture.main(cases=CASES)
