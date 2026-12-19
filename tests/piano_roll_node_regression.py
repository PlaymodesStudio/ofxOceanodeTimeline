#!/usr/bin/env python3
"""The Piano Roll node (ofxOceanodeSuperCollider's scPianoRollNode.h) between a
piano roll and its synth: timestamped notes pass through it to the synth
exactly as if the timeline bound the synth, once, never also untimed; it
reports the synth's voices. A track bound to a synth directly (presets from
before) is scheduled as before, beside it.

Uses a real container (core's native headless fixture) and a stand-in synth
that registers for scheduled events as the SuperCollider nodes do. Skipped
when ofxOceanodeSuperCollider is not beside this addon.
"""
import sys
import attachment_regression as native

ROLL = native.ADDON.parent / "ofxOceanodeSuperCollider/src/nodes/timeline/scPianoRollNode.h"

native.fixture.CASES = r'''
#include "ofxOceanodeTimeline.h"
#include "scPianoRollNode.h"
#include "Nodes/ofxOceanodeNodeMacro.h"
// A synth as the SuperCollider nodes are: note inputs that schedule
// timestamped events, and that send on their own unless suppressed.
class FakeSynth : public ofxOceanodeNodeModel {
public:
    explicit FakeSynth() : ofxOceanodeNodeModel("Fake Synth") {}
    ofParameter<std::vector<float>> pitch, gate;
    std::vector<ofxOceanodeScheduledParameterEvent> scheduled;   // gate events, as received
    std::vector<ofxOceanodeScheduledParameterEvent> scheduledPitch;   // pitch events, as received
    int untimedSends = 0;                                        // gate sends outside a suppression
    bool ready = true;                                           // false: can't schedule (no synth yet)
    ofEventListeners listeners;
    void setup() override {
        auto p = addParameter(pitch.set("Pitch", {60, 60, 60, 60}, {0}, {127}));
        auto g = addParameter(gate.set("Gate", {0, 0, 0, 0}, {0}, {1}));
        ofxOceanodeScheduling::registerParameterTarget(p.get(), this, [this](const ofxOceanodeScheduledParameterEvent& e) {
            if(!ready) return false;
            scheduledPitch.push_back(e);
            return true;
        });
        ofxOceanodeScheduling::registerParameterTarget(g.get(), this, [this](const ofxOceanodeScheduledParameterEvent& e) {
            if(!ready) return false;
            scheduled.push_back(e);
            return true;
        });
        listeners.push(gate.newListener([this](std::vector<float>&) {
            if(!ofxOceanodeScheduling::isBackendSendSuppressed()) ++untimedSends;
        }));
    }
    ~FakeSynth() override { ofxOceanodeScheduling::unregisterOwner(this); }
    bool getTimelineInstrument(ofxOceanodeTimelineInstrument& out) override {
        out = {};
        out.pitch = &static_cast<ofxOceanodeAbstractParameter&>(getParameterGroup().get("Pitch"));
        out.gate = &static_cast<ofxOceanodeAbstractParameter&>(getParameterGroup().get("Gate"));
        out.voices = 4;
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
    registry->registerModel<FakeSynth>("Test");
    registry->registerModel<scPianoRollNode>("Test");
    registry->registerModel<router<std::vector<float>>>("Router", "v_f", 0, 0, 1);
    auto types = std::make_shared<ofxOceanodeTypesRegistry>();
    // (Cables of vectors of floats, as the app registers them.)
    types->registerType<std::vector<float>>("vf");
    ofxOceanodeTypesRegistry::getInstance()->registerType<std::vector<float>>("vf");
    auto owner = std::make_shared<ofxOceanodeContainer>(registry, types); owner->setCanvasID("Canvas");
    auto& model = ofxOceanodeTimeline::attach(*owner);
    const auto ref = model.addTimeline("", "Timeline 1");
    model.setEditTarget(ref);

    auto& synthNode = *owner->createNodeFromName("Fake Synth");
    auto& synth = static_cast<FakeSynth&>(synthNode.getNodeModel());
    auto& rollNode = *owner->createNodeFromName("Timeline Piano Roll");
    auto& roll = static_cast<scPianoRollNode&>(rollNode.getNodeModel());
    ofxOceanodeTimelineInstrument notes;
    synth.getTimelineInstrument(notes);

    // Not cabled: nothing takes its events (the timeline then sets the value on its frame).
    ofxOceanodeScheduledParameterEvent event;
    event.value = "1, 0, 0, 0"; event.dueSteadyTimeUs = 123456; event.generation = 7;
    check(!ofxOceanodeScheduling::dispatch(roll.gateOutput(), event), "No cable: not scheduled");
    check(owner->createConnection(*roll.pitchOutput(), *notes.pitch) != nullptr &&
          owner->createConnection(*roll.gateOutput(), *notes.gate) != nullptr, "Cables made");
    roll.followTargets();   // (what its update does every frame)
    check(ofxOceanodeScheduling::hasParameterTarget(roll.gateOutput()), "Cabled to a synth that schedules: it takes events");

    // Cabled: the event reaches the synth once, as it was.
    check(ofxOceanodeScheduling::dispatch(roll.gateOutput(), event), "Cabled: scheduled through");
    check(synth.scheduled.size() == 1 && synth.scheduled[0].value == event.value &&
          synth.scheduled[0].dueSteadyTimeUs == 123456 && synth.scheduled[0].generation == 7, "The same event, once");
    // A synth that can't schedule yet: not taken (the frame path then plays it).
    synth.ready = false;
    check(!ofxOceanodeScheduling::dispatch(roll.gateOutput(), event), "Synth not ready: not scheduled");
    synth.ready = true;

    // The frame write, as the timeline does it for a scheduled path: the
    // cable carries it on, and the synth does not send it again.
    synth.untimedSends = 0;
    {
        ofxOceanodeScheduling::ScopedBackendSuppression suppression(true);
        roll.gateOutput()->cast<std::vector<float>>().getParameter().set(std::vector<float>{1, 0, 0, 0});
    }
    check(synth.gate.get().size() == 4 && synth.gate.get()[0] == 1.0f, "The value reaches the synth on the frame");
    check(synth.untimedSends == 0, "No second, untimed send");

    // A synth input that can't take timestamped events (a voice SynthDef's
    // own Gate): the output doesn't either, so the timeline sends the gate on
    // the frame, unsuppressed, as when bound directly.
    ofxOceanodeScheduling::unregisterParameterTarget(notes.gate);
    roll.followTargets();
    check(!ofxOceanodeScheduling::hasParameterTarget(roll.gateOutput()), "Behind it no target: it takes no events");
    synth.untimedSends = 0;
    roll.gateOutput()->cast<std::vector<float>>().getParameter().set(std::vector<float>{0, 1, 0, 0});
    check(synth.untimedSends == 1 && synth.gate.get()[1] == 1.0f, "The gate reaches the synth on the frame");
    ofxOceanodeScheduling::registerParameterTarget(notes.gate, &synth, [&synth](const ofxOceanodeScheduledParameterEvent& e) {
        if(!synth.ready) return false;
        synth.scheduled.push_back(e);
        return true;
    });
    roll.followTargets();
    check(ofxOceanodeScheduling::hasParameterTarget(roll.gateOutput()), "A target again: events again");

    // As an instrument: the synth's voices, no velocity (the synth takes none), its own outputs.
    ofxOceanodeTimelineInstrument played;
    check(roll.getTimelineInstrument(played) && played.voices == 4 && played.velocity == nullptr &&
          played.gate == roll.gateOutput() && played.pitch == roll.pitchOutput(), "Reports the synth behind it");
    check(roll.synthBehind() == &synth, "The synth behind its Gate");

    // Playing: a track bound through the node and one bound to a synth
    // directly (as presets from before) both get their notes scheduled.
    auto& directNode = *owner->createNodeFromName("Fake Synth");
    auto& direct = static_cast<FakeSynth&>(directNode.getNodeModel());
    ofxOceanodeTimelineInstrument directNotes;
    direct.getTimelineInstrument(directNotes);
    auto* sequence = model.timelineFor(ref);
    std::string rollClip, rollLane, directClip, directLane;
    const auto rollTrack = model.createInstrumentTrack(*sequence, "Through", played, 0.0, 4.0, &rollClip, &rollLane);
    const auto directTrack = model.createInstrumentTrack(*sequence, "Direct", directNotes, 0.0, 4.0, &directClip, &directLane);
    model.getLane(*sequence, rollTrack, rollClip, rollLane)->pianoNotes = {{0.05, 0.1, 64, 0.8f, 1}};
    model.getLane(*sequence, directTrack, directClip, directLane)->pianoNotes = {{0.05, 0.1, 48, 0.8f, 1}};
    // (Back to silence first: the frame write above left its gate up.)
    roll.gateOutput()->cast<std::vector<float>>().getParameter().set(std::vector<float>{0, 0, 0, 0});
    synth.scheduled.clear();
    synth.untimedSends = 0;
    direct.untimedSends = 0;
    // (As the app's clock: the real time, so notes are sent ahead, timestamped.)
    owner->getTransport()->setDriverMode(TransportDriverMode::External);
    model.setSchedulingLookaheadAdaptive(false);
    owner->getTransport()->seekToBeat(0.0);
    owner->getTransport()->play();
    // (Within the first lookahead window: the notes start 25 ms in, at 120 BPM.)
    model.update();
    owner->getTransport()->stop();
    check(!synth.scheduled.empty(), "Through the node: notes scheduled to the synth (" + ofToString(synth.scheduled.size()) + ")");
    check(!direct.scheduled.empty(), "Bound directly: notes scheduled as before (" + ofToString(direct.scheduled.size()) + ")");
    check(synth.untimedSends == 0, "Through the node: never also untimed (" + ofToString(synth.untimedSends) + ")");
    check(direct.untimedSends == 0, "Bound directly: never also untimed (" + ofToString(direct.untimedSends) + ")");

    // Through a macro: the synth inside it behind routers named Pitch and
    // Gate, the node outside cabled to the macro's pins (a channel track's
    // graph, scTimelineChannels.h). The same as a direct cable.
    {
        auto& macroNode = owner->createNode(std::make_unique<ofxOceanodeNodeMacro>(), 1);
        auto& macro = static_cast<ofxOceanodeNodeMacro&>(macroNode.getNodeModel());
        auto inside = macro.getContainer();
        check(inside != nullptr, "Macro made");
        auto& innerSynthNode = *inside->createNodeFromName("Fake Synth");
        auto& innerSynth = static_cast<FakeSynth&>(innerSynthNode.getNodeModel());
        ofxOceanodeTimelineInstrument innerNotes;
        innerSynth.getTimelineInstrument(innerNotes);
        auto pinFor = [&](const char* name, ofxOceanodeAbstractParameter* input) -> ofxOceanodeAbstractParameter* {
            auto* node = inside->createNodeFromName("Router v_f");
            auto* r = node == nullptr ? nullptr : dynamic_cast<abstractRouter*>(&node->getNodeModel());
            if(r == nullptr) return nullptr;
            r->getNameParam().set(name);
            // (As scTimelineChannels makes them: as wide as the synth's input.)
            if(auto* wide = dynamic_cast<router<std::vector<float>>*>(r)) {
                auto& range = input->cast<std::vector<float>>().getParameter();
                wide->getMin().set(range.getMin());
                wide->getMax().set(range.getMax());
            }
            inside->createConnection(*scMacroPins::routerValue(*r), *input);
            return scMacroPins::pinNamed(macro, name);
        };
        auto* pitchPin = pinFor("Pitch", innerNotes.pitch);
        auto* gatePin = pinFor("Gate", innerNotes.gate);
        check(pitchPin != nullptr && gatePin != nullptr, "The macro has Pitch and Gate pins");
        auto& outerRollNode = *owner->createNodeFromName("Timeline Piano Roll");
        auto& outerRoll = static_cast<scPianoRollNode&>(outerRollNode.getNodeModel());
        if(pitchPin != nullptr && gatePin != nullptr) {
            owner->createConnection(*outerRoll.pitchOutput(), *pitchPin);
            owner->createConnection(*outerRoll.gateOutput(), *gatePin);
        }
        outerRoll.followTargets();
        check(ofxOceanodeScheduling::hasParameterTarget(outerRoll.gateOutput()), "Through a macro: it takes events");
        check(outerRoll.synthBehind() == &innerSynth, "Through a macro: the synth behind the pins");
        innerSynth.scheduled.clear();
        check(ofxOceanodeScheduling::dispatch(outerRoll.gateOutput(), event), "Through a macro: scheduled through");
        check(innerSynth.scheduled.size() == 1 && innerSynth.scheduled[0].dueSteadyTimeUs == 123456,
              "Through a macro: the same event, once (" + ofToString(innerSynth.scheduled.size()) + ")");
        innerSynth.untimedSends = 0;
        {
            ofxOceanodeScheduling::ScopedBackendSuppression suppression(true);
            outerRoll.gateOutput()->cast<std::vector<float>>().getParameter().set(std::vector<float>{0, 0, 1, 0});
        }
        check(innerSynth.gate.get().size() == 4 && innerSynth.gate.get()[2] == 1.0f, "Through a macro: the frame value reaches the synth");
        check(innerSynth.untimedSends == 0, "Through a macro: no second, untimed send");
        outerRoll.pitchOutput()->cast<std::vector<float>>().getParameter().set(std::vector<float>{64, 60, 72, 48});
        check(innerSynth.pitch.get().size() == 4 && innerSynth.pitch.get()[0] == 64.0f && innerSynth.pitch.get()[2] == 72.0f,
              "Through a macro: pitches arrive unchanged (" + ofToString(innerSynth.pitch.get()) + ")");
    }

    // ---- Arp: held notes become an arpeggio the node schedules itself.
    {
        synth.scheduled.clear();
        synth.scheduledPitch.clear();
        roll.arp = true;
        roll.arpRate = 3;       // 1/16: 125 ms at 120 BPM
        roll.arpPattern = 0;    // Up
        roll.arpOctaves = 1;
        roll.arpGate = 0.5f;
        roll.followTargets();
        const uint64_t t0 = ofxOceanodeScheduling::steadyNowUs() + 2000000;
        ofxOceanodeScheduledParameterEvent p, g, off;
        p.value = "64, 60, 67, 60"; p.dueSteadyTimeUs = t0; p.generation = 9;
        g.value = "1, 1, 1, 0"; g.dueSteadyTimeUs = t0; g.generation = 9;
        off.value = "0, 0, 0, 0"; off.dueSteadyTimeUs = t0 + 500000; off.generation = 9;
        check(ofxOceanodeScheduling::dispatch(roll.pitchOutput(), p) && ofxOceanodeScheduling::dispatch(roll.gateOutput(), g) &&
              ofxOceanodeScheduling::dispatch(roll.gateOutput(), off), "Arp on: the chord is taken");
        check(synth.scheduled.empty(), "The chord itself is not passed on");
        roll.scheduleArp(t0 + 3000000);
        std::vector<uint64_t> ons;
        std::vector<float> onPitches;
        for(const auto& e : synth.scheduled) {
            const auto values = ofSplitString(e.value, ",", true, true);
            if(!values.empty() && ofToFloat(values[0]) > 0.0f) {
                ons.push_back(e.dueSteadyTimeUs);
                for(const auto& q : synth.scheduledPitch)
                    if(q.dueSteadyTimeUs == e.dueSteadyTimeUs) onPitches.push_back(ofToFloat(ofSplitString(q.value, ",", true, true)[0]));
            }
        }
        check(ons.size() == 4, "Four steps of 1/16 in the half second held (" + ofToString(ons.size()) + ")");
        if(ons.size() == 4)
            check(ons[0] == t0 && ons[1] - ons[0] == 125000 && ons[3] - ons[0] == 375000, "On the grid from the chord's start");
        check(onPitches.size() == 4 && onPitches[0] == 60 && onPitches[1] == 64 && onPitches[2] == 67 && onPitches[3] == 60,
              "Up: 60 64 67 60");
        bool closes = false;
        for(const auto& e : synth.scheduled)
            if(e.dueSteadyTimeUs == t0 + 62500 && ofToFloat(ofSplitString(e.value, ",", true, true)[0]) == 0.0f) closes = true;
        check(closes, "Each step closes at its gate length");
        check(!synth.scheduled.empty() && synth.scheduled.front().generation == 9, "The timeline's generation is kept");
        roll.arp = false;
    }
    if(failures > 0) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << "Piano Roll node passed: pass-through, once, no untimed duplicate, voices, direct tracks unchanged.\n";
    return 0;
}
'''

if __name__ == '__main__':
    if not ROLL.is_file():
        print("ofxOceanodeSuperCollider not found: the Piano Roll node was not run")
        sys.exit(0)
    sources = [str(p) for p in (native.ADDON / 'src').rglob('*.cpp')]
    sources += ['src/Managers/ofxOceanodeScheduling.cpp', 'src/Controls/ofxOceanodeBaseController.cpp']
    includes = [native.ADDON / 'src', *sorted({p.parent for p in (native.ADDON / 'src').rglob('*.h')}), ROLL.parent]
    native.fixture.main(extra_sources=sources, extra_includes=includes)
