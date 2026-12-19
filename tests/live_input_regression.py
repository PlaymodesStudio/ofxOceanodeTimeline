#!/usr/bin/env python3
"""A keyboard plays and records an instrument track (docs/daw-channels-plan.md).

Real node and timeline (core's native headless fixture); notes pushed as a
MIDI port would push them.

- The selected track plays: each note takes a free voice from the top,
  its pitch and velocity set and its gate opened; a release closes it; the
  sustain pedal holds releases until it lifts; the same note again restarts.
- Armed tracks play instead of the selected one.
- Record: an armed track's take goes, when Record goes off, into a new clip
  at the bar where it began (none was there), or into the clip under it;
  each take is one undo step.
"""
import attachment_regression as native

native.fixture.CASES = r'''
#include "ofxOceanodeTimeline.h"
class KeySynth : public ofxOceanodeNodeModel {
public:
    KeySynth() : ofxOceanodeNodeModel("Key Synth") {}
    ofParameter<std::vector<float>> pitch, gate, velocity;
    void setup() override {
        addParameter(pitch.set("Pitch", {60}, {0}, {127}));
        addParameter(gate.set("Gate", {0}, {0}, {1}));
        addParameter(velocity.set("Velocity", {1}, {0}, {1}));
    }
    bool getTimelineInstrument(ofxOceanodeTimelineInstrument& result) override {
        result = {};
        result.pitch = &getOceanodeParameter(pitch);
        result.gate = &getOceanodeParameter(gate);
        result.velocity = &getOceanodeParameter(velocity);
        result.voices = 4;
        return true;
    }
};

static int failures = 0;
static void check(bool condition, const std::string& message) {
    if(!condition) { std::cerr << "FAIL: " << message << "\n"; ++failures; }
}

int main(int, char**) {
    ofDisableDataPath(); ofSeedRandom();
    auto window = std::make_shared<ofAppNoWindow>(); ofGetMainLoop()->setCurrentWindow(window);
    auto registry = std::make_shared<ofxOceanodeNodeRegistry>();
    registry->registerModel<KeySynth>("Test");
    auto types = std::make_shared<ofxOceanodeTypesRegistry>();
    auto owner = std::make_shared<ofxOceanodeContainer>(registry, types); owner->setCanvasID("Canvas");
    auto& model = ofxOceanodeTimeline::attach(*owner);
    const auto ref = model.addTimeline("", "Timeline 1");
    model.setEditTarget(ref);
    model.setSchedulingEnabled(false);
    auto* sequence = model.timelineFor(ref);
    auto& node = owner->createNode(std::make_unique<KeySynth>(), 1);
    auto& synth = static_cast<KeySynth&>(node.getNodeModel());
    auto& other = static_cast<KeySynth&>(owner->createNode(std::make_unique<KeySynth>(), 2).getNodeModel());
    ofxOceanodeTimelineInstrument instrument, otherInstrument;
    synth.getTimelineInstrument(instrument);
    other.getTimelineInstrument(otherInstrument);
    std::string firstClip, firstLane;
    const auto lead = model.createInstrumentTrack(*sequence, "Lead", instrument, 0.0, 4.0, &firstClip, &firstLane);
    const auto pad = model.createInstrumentTrack(*sequence, "Pad", otherInstrument, 0.0, 4.0);
    check(!lead.empty() && !pad.empty(), "Two instrument tracks");
    // The lead is a channel track (the timeline's own); the pad a preset's plain instrument track.
    if(auto* track = model.getTrack(*sequence, lead)) {
        track->channelSource = synth.getParameterGroup().getEscapedName();
        track->channelCanvas = "Canvas";
    }
    check(model.channelNode(*model.getTrack(*sequence, lead)) == &synth, "The lead is a channel track");
    auto note = [&](bool on, int pitch, float velocity = 0.8f) {
        ofxOceanodeTimelineLiveNote n; n.on = on; n.pitch = pitch; n.velocity = velocity;
        model.pushLiveNote(n);
        model.serviceLiveInput();
    };
    auto pedal = [&](bool down) {
        ofxOceanodeTimelineLiveNote n; n.sustain = true; n.on = down;
        model.pushLiveNote(n);
        model.serviceLiveInput();
    };
    auto at = [](const ofParameter<std::vector<float>>& p, size_t i) { return i < p.get().size() ? p.get()[i] : -1.0f; };

    // ---- The selected track plays.
    model.setLiveTrack(ref, lead);
    note(true, 60, 0.8f);
    check(at(synth.gate, 3) == 1.0f && at(synth.pitch, 3) == 60.0f && std::abs(at(synth.velocity, 3) - 0.8f) < 1e-5f,
          "A note takes the top voice: gate, pitch, velocity");
    check(model.isLivePlaying(ref, lead), "It shows as played");
    note(true, 64);
    check(at(synth.gate, 2) == 1.0f && at(synth.pitch, 2) == 64.0f, "The next note the next voice down");
    note(false, 60);
    check(at(synth.gate, 3) == 0.0f && at(synth.gate, 2) == 1.0f, "A release closes its voice only");
    pedal(true);
    note(false, 64);
    check(at(synth.gate, 2) == 1.0f, "The pedal holds a release");
    pedal(false);
    check(at(synth.gate, 2) == 0.0f && !model.isLivePlaying(ref, lead), "Lifted, the held note ends");
    check(other.gate.get().empty() || std::all_of(other.gate.get().begin(), other.gate.get().end(), [](float g) { return g == 0.0f; }),
          "The other track stays silent");
    // A plain instrument track selected: the keyboard leaves it alone (a
    // preset's tracks play only when armed).
    model.setLiveTrack(ref, pad);
    note(true, 50);
    check(other.gate.get().size() < 4 || at(other.gate, 3) == 0.0f, "A plain track selected does not play");
    note(false, 50);
    model.setLiveTrack(ref, lead);

    // ---- Armed tracks play instead of the selected one.
    model.setTrackArmed(ref, pad, true);
    check(model.isTrackArmed(ref, pad) && model.anyTrackArmed(), "Armed");
    note(true, 67);
    check(at(other.gate, 3) == 1.0f && at(other.pitch, 3) == 67.0f && at(synth.gate, 3) == 0.0f, "The armed track plays, not the selected one");
    note(false, 67);
    check(at(other.gate, 3) == 0.0f, "...and its release");

    // ---- Record into a new clip, where none was.
    auto transport = owner->getTransport();
    auto seek = [&](double beat) { transport->seekToBeat(beat); model.update(); };
    transport->play();
    model.setRecording(true);
    seek(8.5);
    double playhead = -1.0;
    check(model.timelinePlayheadBeat(ref, playhead) && std::abs(playhead - 8.5) < 0.05, "The playhead at 8.5: " + ofToString(playhead));
    note(true, 62, 0.5f);
    seek(9.25);
    note(false, 62);
    const size_t clipsBefore = model.getTrack(*sequence, pad)->clips.size();
    model.setRecording(false);
    model.serviceLiveInput();
    const auto* padTrack = model.getTrack(*sequence, pad);
    check(padTrack->clips.size() == clipsBefore + 1, "A new clip for the take");
    const ofxOceanodeTimelineClip* take = nullptr;
    for(const auto& clip : padTrack->clips) if(clip.startBeat > 7.0) take = &clip;
    check(take != nullptr && std::abs(take->startBeat - 8.0) < 1e-9, "At the bar where it began");
    const auto* takeLane = take == nullptr || take->lanes.empty() ? nullptr : &take->lanes.front();
    check(takeLane != nullptr && takeLane->pianoNotes.size() == 1, "With its note");
    if(takeLane != nullptr && takeLane->pianoNotes.size() == 1) {
        const auto& n = takeLane->pianoNotes.front();
        check(n.pitch == 62 && std::abs(n.startBeat - 0.5) < 0.05 && std::abs(n.durationBeats - 0.75) < 0.05 &&
              std::abs(n.velocity - 0.5f) < 1e-5f, "Where and as long as it was played: " + ofToString(n.startBeat) + " " + ofToString(n.durationBeats));
    }
    check(model.endTimelineEdit(*sequence), "The take is a timeline step");
    check(model.undoTimelineEdit(*sequence) && model.getTrack(*sequence, pad)->clips.size() == clipsBefore, "Undo takes it away");

    // ---- A live note held while the timeline plays a clip with notes: it keeps sounding.
    model.setTrackArmed(ref, pad, false);
    model.setPianoLaneNotes(*sequence, lead, firstClip, firstLane, {{0.0, 3.0, 48, 0.9f, 1.0f}});
    seek(0.5);
    model.applyAutomation();
    note(true, 76);
    for(double beat : {0.75, 1.0, 1.25}) { seek(beat); model.applyAutomation(); }
    check(at(synth.gate, 3) == 1.0f && at(synth.pitch, 3) == 76.0f, "Held through playback: its voice stays open (" +
          ofToString(at(synth.gate, 3)) + ")");
    check(at(synth.gate, 0) > 0.0f && at(synth.pitch, 0) == 48.0f, "...beside the clip's note");
    note(false, 76);
    // Released, the voice is the timeline's again: a 4-note chord gets all four.
    model.setPianoLaneNotes(*sequence, lead, firstClip, firstLane,
                            {{1.5, 1.0, 48, 0.9f, 1.0f}, {1.5, 1.0, 52, 0.9f, 1.0f}, {1.5, 1.0, 55, 0.9f, 1.0f}, {1.5, 1.0, 59, 0.9f, 1.0f}});
    for(double beat : {1.5, 1.75, 2.0}) { seek(beat); model.applyAutomation(); }
    std::set<float> chord;
    for(size_t v = 0; v < 4; ++v) if(at(synth.gate, v) > 0.0f) chord.insert(at(synth.pitch, v));
    check(chord == std::set<float>{48.0f, 52.0f, 55.0f, 59.0f}, "After a live note, the clip's chord takes all four voices (" +
          ofToString(chord.size()) + " found)");
    model.setPianoLaneNotes(*sequence, lead, firstClip, firstLane, {});
    transport->stop();
    model.applyAutomation();
    transport->play();

    // ---- Record into the clip under the playhead (the lead's first clip).
    model.setTrackArmed(ref, pad, false);
    model.setTrackArmed(ref, lead, true);
    model.setRecording(true);
    seek(1.0);
    note(true, 72, 1.0f);
    seek(1.5);
    note(false, 72);
    transport->stop();                 // stopping the timeline ends the take too
    model.serviceLiveInput();
    const auto* leadLane = model.getLane(*sequence, lead, firstClip, firstLane);
    check(leadLane != nullptr && leadLane->pianoNotes.size() == 1 && leadLane->pianoNotes.front().pitch == 72 &&
          std::abs(leadLane->pianoNotes.front().startBeat - 1.0) < 0.05, "Into the clip under it, at its place");
    check(model.getTrack(*sequence, lead)->clips.size() == 1, "No new clip");
    model.setRecording(false);

    if(failures > 0) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << "Live input passed: voices, release, pedal, armed tracks, takes into a new clip and into the clip under it, undo.\n";
    return 0;
}
'''

if __name__ == '__main__':
    sources = [str(p) for p in (native.ADDON / 'src').rglob('*.cpp')]
    sources += ['src/Managers/ofxOceanodeScheduling.cpp', 'src/Controls/ofxOceanodeBaseController.cpp']
    includes = [native.ADDON / 'src', *sorted({p.parent for p in (native.ADDON / 'src').rglob('*.h')})]
    native.fixture.main(extra_sources=sources, extra_includes=includes)
