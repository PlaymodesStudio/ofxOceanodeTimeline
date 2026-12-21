#!/usr/bin/env python3
"""Mute tracks (ofxOceanodeTimelineMuteTracks.inl).

Real nodes and timeline (core's native headless fixture), a fake provider and
a fake mixer whose strips each have a mute gate parameter.

- A new Mute track targets every channel track, not the returns; a track can
  be ticked out, a return ticked in; "only the ticked ones" keeps the targets.
- Its clip comes with its one Toggle lane. The saved track has no bindings;
  the played copy drives the target strips' gates (1 inside a block, 0 out).
- The gates open outside its clips, when stopped, when it is muted, and when
  a strip is taken out of its targets or the track is deleted.
- Two Mute tracks on one strip add up as OR.
- The glide reaches the strips; scheduled, both edges go out stamped, the
  glide early (the fade ends on the edge), one block's length apart.
- Saved and loaded with its rule.
"""
import attachment_regression as native

native.fixture.CASES = r'''
#include "ofxOceanodeTimeline.h"
#include <fstream>
class KeySynth : public ofxOceanodeNodeModel {
public:
    KeySynth() : ofxOceanodeNodeModel("Key Synth") {}
    ofParameter<std::vector<float>> pitch, gate;
    void setup() override {
        addParameter(pitch.set("Pitch", {60}, {0}, {127}));
        addParameter(gate.set("Gate", {0}, {0}, {1}));
    }
    bool getTimelineInstrument(ofxOceanodeTimelineInstrument& result) override {
        result = {};
        result.pitch = &getOceanodeParameter(pitch);
        result.gate = &getOceanodeParameter(gate);
        result.voices = 4;
        return true;
    }
};
class Mixer : public ofxOceanodeNodeModel {
public:
    Mixer() : ofxOceanodeNodeModel("Mixer") {}
    std::array<ofParameter<float>, 4> gates, returnGates;
    std::map<std::pair<int, int>, float> glides;
    std::vector<std::string> returns;
    void setup() override {
        for(int i = 0; i < 4; ++i) {
            addParameter(gates[i].set("Mute Gate " + ofToString(i + 1), 0, 0, 1));
            addParameter(returnGates[i].set("Mute Gate R" + ofToString(i + 1), 0, 0, 1));
        }
    }
};

struct FakeProvider : ofxOceanodeTimelineAudioGraphProvider {
    Mixer* mixer = nullptr;
    std::map<const ofxOceanodeNodeModel*, int> strips;
    std::vector<ofxOceanodeTimelineAudioModel> audioModels(ofxOceanodeContainer&) override { return {}; }
    ofxOceanodeNodeModel* createChannel(ofxOceanodeContainer& canvas, const std::string& model, const std::string&,
                                        const ofColor&, int, std::string&) override {
        canvas.beginCanvasEdit();
        auto* node = canvas.createNodeFromName(model);
        canvas.endCanvasEdit();
        strips[&node->getNodeModel()] = (int)strips.size();
        return &node->getNodeModel();
    }
    bool setChannelStrip(ofxOceanodeNodeModel&, const std::string&, const ofColor&) override { return true; }
    ofxOceanodeNodeModel* channelMixer(ofxOceanodeNodeModel&) override { return mixer; }
    int channelStrip(ofxOceanodeNodeModel& source) override { auto f = strips.find(&source); return f == strips.end() ? -1 : f->second; }
    ofxOceanodeNodeModel* songMixer(ofxOceanodeContainer&, bool, int) override { return mixer; }
    int addMixerStrip(ofxOceanodeNodeModel&, int kind, const std::string& name, const ofColor&) override {
        if(kind != 2) return -1;
        mixer->returns.push_back(name);
        return (int)mixer->returns.size() - 1;
    }
    int mixerStripCount(ofxOceanodeNodeModel&, int kind) override { return kind == 2 ? (int)mixer->returns.size() : 0; }
    bool setMixerStripLook(ofxOceanodeNodeModel&, int, int, const std::string&, const ofColor&) override { return true; }
    ofxOceanodeAbstractParameter* stripMuteGate(ofxOceanodeNodeModel&, int kind, int index) override {
        if(index < 0 || index >= 4) return nullptr;
        if(kind == 0) return &mixer->getOceanodeParameter(mixer->gates[index]);
        if(kind == 2) return &mixer->getOceanodeParameter(mixer->returnGates[index]);
        return nullptr;
    }
    bool setStripMuteGlide(ofxOceanodeNodeModel&, int kind, int index, float ms) override {
        mixer->glides[{kind, index}] = ms;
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
    registry->registerModel<Mixer>("Test");
    auto types = std::make_shared<ofxOceanodeTypesRegistry>();
    auto owner = std::make_shared<ofxOceanodeContainer>(registry, types); owner->setCanvasID("Canvas");
    auto& model = ofxOceanodeTimeline::attach(*owner);
    const auto ref = model.addTimeline("", "Timeline 1");
    model.setEditTarget(ref);
    model.setSchedulingEnabled(false);
    FakeProvider provider;
    owner->beginCanvasEdit();
    provider.mixer = static_cast<Mixer*>(&owner->createNodeFromName("Mixer")->getNodeModel());
    owner->endCanvasEdit();
    ofxOceanodeTimelineAudioGraph::setProvider(&provider);
    auto* sequence = model.timelineFor(ref);
    auto& mixer = *provider.mixer;
    ofxOceanodeTimelineManager::CreatedChannel created;

    for(const char* name : {"Kick", "Hats", "Swells"}) model.requestChannel(ref, "Key Synth", name, ofColor::white, 0.0);
    model.requestMixerTrack(ref, "return");
    model.serviceChannelRequests();
    std::vector<std::string> ids;
    while(model.consumeCreatedChannel(created)) if(!created.trackId.empty()) ids.push_back(created.trackId);
    check(ids.size() == 4, "Three channel tracks and a return");
    model.endTimelineEdit(*sequence);
    auto named = [&](const std::string& name) {
        for(const auto& track : sequence->tracks) if(track.name == name || (name == "return" && track.mixerRole == "return")) return track.id;
        return std::string();
    };
    const std::string kick = named("Kick"), hats = named("Hats"), swells = named("Swells"), hall = named("return");

    // ---- A new Mute track: every channel track, no return.
    const auto mute = model.createMuteTrack(*sequence);

    auto rule = [&]() { return model.getTrack(*sequence, mute); };
    auto targets = [&](const std::string& id) { return ofxOceanodeTimelineManager::muteTrackTargets(*sequence, *rule(), *model.getTrack(*sequence, id)); };
    check(rule() != nullptr && rule()->isMuteTrack && rule()->muteAll, "A Mute track, on every channel track");
    check(targets(kick) && targets(hats) && targets(swells) && !targets(hall), "Every channel track; the return rings on");
    check(model.setMuteTrackTarget(*sequence, mute, swells, false) && !targets(swells) && targets(kick), "Swells ticked out");
    check(model.setMuteTrackTarget(*sequence, mute, hall, true) && targets(hall), "The return ticked in");
    check(model.setMuteTrackTarget(*sequence, mute, hall, false) && !targets(hall), "...and out again");
    check(model.setMuteTrackAll(*sequence, mute, false) && targets(kick) && targets(hats) && !targets(swells),
          "Only the ticked ones: the same targets");
    check(model.setMuteTrackAll(*sequence, mute, true) && targets(kick) && targets(hats) && !targets(swells), "...and back");
    check(model.addBinding(*sequence, mute, mixer.getOceanodeParameter(mixer.gates[0])).empty(), "No parameter binds to it by hand");

    // ---- Its clip: one Toggle lane, a block at beats 1..1.25.
    const auto clip = model.createClip(*sequence, mute, "Mute", 0.0, 4.0);
    auto* lane = model.getClip(*sequence, mute, clip) == nullptr || model.getClip(*sequence, mute, clip)->lanes.empty()
        ? nullptr : &model.getClip(*sequence, mute, clip)->lanes.front();
    check(lane != nullptr && lane->type == ofxOceanodeTimelineLaneType::MultiGate && lane->multiGateRows.size() == 1,
          "The clip comes with its Toggle lane");
    if(lane == nullptr) { std::cerr << "no lane\n"; return 1; }
    lane->multiGateRows[0] = {{1.0, 0.25, 1.0f}};
    check(rule()->bindings.empty(), "The saved track holds no bindings");

    auto transport = owner->getTransport();
    auto at = [&](double beat) { transport->seekToBeat(beat); model.update(); model.applyAutomation(); };
    auto g = [&](int strip) { return mixer.gates[strip].get(); };
    transport->play();
    at(0.5);
    check(g(0) == 0.0f && g(1) == 0.0f && g(2) == 0.0f, "Before the block: open");
    at(1.1);
    check(g(0) == 1.0f && g(1) == 1.0f, "In the block: Kick and Hats silenced");
    check(g(2) == 0.0f, "Swells not");
    check(mixer.glides[{0, 0}] == 10.0f && mixer.glides[{0, 1}] == 10.0f && mixer.glides.count({0, 2}) == 0, "The strips take the glide");
    at(1.3);
    check(g(0) == 0.0f && g(1) == 0.0f, "After it: open again");
    at(4.5);
    check(g(0) == 0.0f, "Outside its clip: open");

    // ---- Never left closed.
    at(1.1);
    transport->stop(); model.update(); model.applyAutomation();
    check(g(0) == 0.0f && g(1) == 0.0f, "Stopped in the block: open");
    transport->play(); at(1.1);
    check(g(0) == 1.0f, "Playing again: closed");
    model.setTrackMuted(*sequence, mute, true); model.update(); model.applyAutomation();
    check(g(0) == 0.0f && g(1) == 0.0f, "The Mute track muted: open");
    model.setTrackMuted(*sequence, mute, false); at(1.1);
    check(g(0) == 1.0f, "Unmuted: closed");
    model.setMuteTrackTarget(*sequence, mute, kick, false); model.update(); model.applyAutomation();
    check(g(0) == 0.0f && g(1) == 1.0f, "Kick ticked out in the block: its strip opens, Hats stays");
    model.setMuteTrackTarget(*sequence, mute, kick, true); at(1.1);
    check(g(0) == 1.0f, "Ticked in again");
    model.setTrackSolo(*sequence, swells, true); at(1.1);
    check(g(0) == 0.0f && g(1) == 0.0f, "Another track soloed: the Mute track is silenced, its strips open");
    model.setTrackSolo(*sequence, swells, false); at(1.1);
    check(g(0) == 1.0f && g(1) == 1.0f, "Solo off: it cuts again");
    check(!model.setTrackSolo(*sequence, mute, true), "A Mute track has no solo");

    // ---- Two Mute tracks on one strip: OR.
    const auto second = model.createMuteTrack(*sequence, "Mute 2");
    model.setMuteTrackAll(*sequence, second, false);   // (the same targets: every channel track)
    model.setMuteTrackTarget(*sequence, second, hats, false);
    model.setMuteTrackTarget(*sequence, second, swells, false);
    const auto secondClip = model.createClip(*sequence, second, "Mute", 0.0, 4.0);
    model.getClip(*sequence, second, secondClip)->lanes.front().multiGateRows[0] = {{1.0, 1.0, 1.0f}};
    at(1.1);
    check(g(0) == 1.0f, "Both closed: closed");
    at(1.5);
    check(g(0) == 1.0f && g(1) == 0.0f, "Only the second closed: Kick closed, Hats open");
    at(2.5);
    check(g(0) == 0.0f, "Neither: open");

    // ---- Saved and loaded.
    const auto saved = model.toJson();
    bool savedRule = false;
    for(const auto& track : saved["timelines"][0]["tracks"])
        if(track.value("id", std::string()) == mute)
            savedRule = track.value("isMuteTrack", false) && track.value("muteAll", false) &&
                        track["muteTracks"].size() == 1 && track["bindings"].empty();
    check(savedRule, "Saved with its rule and no bindings");
    model.clear();
    model.fromJson(saved);
    sequence = model.timelineFor(model.timelinesOfCanvas("").front());
    check(model.getTrack(*sequence, mute) != nullptr && model.getTrack(*sequence, mute)->isMuteTrack &&
          model.getTrack(*sequence, mute)->muteTracks == std::vector<std::string>{swells}, "Loaded with its rule");
    transport->play(); at(0.5); at(1.1);
    check(g(0) == 1.0f && g(1) == 1.0f && g(2) == 0.0f, "Loaded, it silences the same strips: " +
          ofToString(g(0)) + " " + ofToString(g(1)) + " " + ofToString(g(2)));

    // ---- Deleted in a block: its strips open (Kick stays with the second).
    model.removeTrack(*sequence, mute); model.update(); model.applyAutomation();
    check(g(1) == 0.0f && g(0) == 1.0f, "Deleted: Hats opens, Kick keeps the second track's gate: " + ofToString(g(0)) + " " + ofToString(g(1)));
    model.removeTrack(*sequence, second); model.update(); model.applyAutomation();
    check(g(0) == 0.0f, "The last one deleted: every gate open");

    // ---- Scheduled: both edges stamped, the glide early, a block apart.
    const auto third = model.createMuteTrack(*sequence, "Mute 3");
    model.setMuteTrackGlide(*sequence, third, 20.0f);
    const auto thirdClip = model.createClip(*sequence, third, "Mute", 0.0, 4.0);
    model.getClip(*sequence, third, thirdClip)->lanes.front().multiGateRows[0] = {{1.0, 0.25, 1.0f}};
    transport->stop(); model.update(); model.applyAutomation();
    std::vector<ofxOceanodeScheduledParameterEvent> sent;
    ofxOceanodeScheduling::registerParameterTarget(&mixer.getOceanodeParameter(mixer.gates[0]), &provider,
        [&](const ofxOceanodeScheduledParameterEvent& e) { sent.push_back(e); return true; });
    model.setSchedulingEnabled(true); model.setSchedulingLookaheadAdaptive(false); model.setSchedulingLookaheadMs(900);
    transport->seekToBeat(0.5); transport->play();
    model.update(); model.applyAutomation();   // (joins the scheduler)
    const auto state = transport->getState();
    const uint64_t nowUs = state.steadyTimeUs != 0 ? state.steadyTimeUs : ofxOceanodeScheduling::steadyNowUs();
    const double secondsPerBeat = 60.0 / std::max(1.0f, state.bpm);
    for(int i = 0; i < 3; ++i) { model.update(); model.applyAutomation(); }
    std::vector<ofxOceanodeScheduledParameterEvent> on, off;
    for(const auto& e : sent) if(!e.isCorrection) (ofToFloat(e.value) > 0.5f ? on : off).push_back(e);
    check(on.size() == 1 && off.size() == 1, "One closing and one opening edge sent ahead (" + ofToString(on.size()) + ", " + ofToString(off.size()) + ")");
    if(on.size() == 1 && off.size() == 1) {
        const double gap = (double(off[0].dueSteadyTimeUs) - double(on[0].dueSteadyTimeUs)) / 1e6;
        check(std::abs(gap - 0.25 * secondsPerBeat) < 0.0005, "A block apart: " + ofToString(gap));
        const double lead = (double(nowUs) + (1.0 - state.beatPosition) * secondsPerBeat * 1e6 - double(on[0].dueSteadyTimeUs)) / 1000.0;
        check(std::abs(lead - 20.0) < 3.0, "The glide early: " + ofToString(lead) + " ms");
    }
    // A block ending on the loop end: it closes before the wrap and opens on
    // it, both the glide early (the opening one across the wrap).
    model.getClip(*sequence, third, thirdClip)->lanes.front().multiGateRows[0] = {{3.75, 0.25, 1.0f}};
    {
        auto play = *model.playSettings(ref);
        play.loopEnabled = true; play.loopStartBeat = 0.0; play.loopEndBeat = 4.0;
        model.setPlaySettings(ref, play);
    }
    transport->stop(); model.update(); model.applyAutomation();
    sent.clear();
    transport->seekToBeat(3.25); transport->play();
    model.update(); model.applyAutomation();
    const auto loopState = transport->getState();
    const uint64_t loopNowUs = loopState.steadyTimeUs != 0 ? loopState.steadyTimeUs : ofxOceanodeScheduling::steadyNowUs();
    for(int i = 0; i < 3; ++i) { model.update(); model.applyAutomation(); }
    on.clear(); off.clear();
    for(const auto& e : sent) if(!e.isCorrection) (ofToFloat(e.value) > 0.5f ? on : off).push_back(e);
    check(on.size() == 1 && off.size() == 1, "Loop end: one closing, one opening edge (" + ofToString(on.size()) + ", " + ofToString(off.size()) + ")");
    if(on.size() == 1 && off.size() == 1) {
        const double closeMs = (double(on[0].dueSteadyTimeUs) - double(loopNowUs)) / 1000.0;
        const double openMs = (double(off[0].dueSteadyTimeUs) - double(loopNowUs)) / 1000.0;
        const double toEdge = (3.75 - loopState.beatPosition) * secondsPerBeat * 1000.0, toWrap = (4.0 - loopState.beatPosition) * secondsPerBeat * 1000.0;
        check(std::abs(closeMs - (toEdge - 20.0)) < 3.0 && std::abs(openMs - (toWrap - 20.0)) < 3.0,
              "Loop end: closes " + ofToString(closeMs) + " ms (want " + ofToString(toEdge - 20.0) + "), opens " + ofToString(openMs) +
              " ms (want " + ofToString(toWrap - 20.0) + ")");
    }
    ofxOceanodeScheduling::unregisterOwner(&provider);
    transport->stop(); model.update();

    // ---- The demo preset (DEBUG/56): its Mute track loads with its rule and its six gaps.
    {
        const std::string demo = "/Users/santiagovilanova/Documents/OF/of_playmodes/openFrameworks/apps/Playmodes/OceanAudio/bin/data/Presets/DEBUG/56--FUTURE_GARAGE_mute_track/timeline.json";
        std::ifstream file(demo);
        if(file.good()) {
            ofJson document; file >> document;
            model.fromJson(document);
            const auto* demoSequence = model.timelineFor(model.timelinesOfCanvas("").front());
            const auto* demoMute = demoSequence == nullptr ? nullptr : demoSequence->findTrack("timeline_track_mute");
            check(demoMute != nullptr && demoMute->isMuteTrack && demoMute->muteAll &&
                  demoMute->muteTracks == std::vector<std::string>{"timeline_track_swells"} && demoMute->bindings.empty() &&
                  std::abs(demoMute->muteGlideMs - 10.0f) < 1e-4f, "Demo: the rule");
            check(demoMute != nullptr && demoMute->clips.size() == 1 && demoMute->clips[0].lanes.size() == 1 &&
                  demoMute->clips[0].lanes[0].type == ofxOceanodeTimelineLaneType::MultiGate &&
                  demoMute->clips[0].lanes[0].multiGateRows.size() == 1 && demoMute->clips[0].lanes[0].multiGateRows[0].size() == 6,
                  "Demo: one Toggle lane with six gaps");
            int targeted = 0;
            if(demoMute != nullptr)
                for(const auto& track : demoSequence->tracks) targeted += ofxOceanodeTimelineManager::muteTrackTargets(*demoSequence, *demoMute, track);
            check(targeted == 8, "Demo: eight channel tracks targeted (all but Swells): " + ofToString(targeted));
        } else std::cerr << "(demo preset not found: skipped)\n";
    }

    ofxOceanodeTimelineAudioGraph::setProvider(nullptr);
    if(failures > 0) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << "Mute tracks passed: targets (all / ticked, returns, rewrite), one Toggle lane, no saved bindings, gates in and out of blocks, "
                 "open when stopped / muted / untargeted / deleted, OR of two tracks, glide to strips, scheduled edges (lead, length), save/load.\n";
    return 0;
}
'''

if __name__ == '__main__':
    sources = [str(p) for p in (native.ADDON / 'src').rglob('*.cpp')]
    sources += ['src/Managers/ofxOceanodeScheduling.cpp', 'src/Controls/ofxOceanodeBaseController.cpp']
    includes = [native.ADDON / 'src', *sorted({p.parent for p in (native.ADDON / 'src').rglob('*.h')})]
    native.fixture.main(extra_sources=sources, extra_includes=includes)
