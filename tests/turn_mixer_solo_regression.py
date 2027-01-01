#!/usr/bin/env python3
"""A Turns region's Mixer solo (ofxOceanodeTimelineTurn::mixerSolo, bindMuteTracks).

The fixture of mute_track_regression.py (real nodes and timeline, a fake
provider, a fake mixer whose strips each have a mute gate).

- On: at every step the listed tracks without the floor have their strip's
  gate closed, the one with the floor open; a track the region does not list
  is left alone; a step whose weights are all 0 silences nobody.
- The gates agree with turnWinners (the draw the notes are held back by).
- Open outside the region, when stopped, and when the option is off.
- Saved only when on, and loaded.
- Scheduled: the change of floor goes out stamped, the fade early.
"""
import attachment_regression as native
import mute_track_regression as mute

HEAD = mute.native.fixture.CASES.split('int main(int, char**)')[0]
native.fixture.CASES = HEAD + r'''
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
    model.serviceChannelRequests();
    while(model.consumeCreatedChannel(created)) {}
    model.endTimelineEdit(*sequence);
    auto named = [&](const std::string& name) {
        for(const auto& track : sequence->tracks) if(track.name == name) return track.id;
        return std::string();
    };
    const std::string kick = named("Kick"), hats = named("Hats"), swells = named("Swells");
    check(!kick.empty() && !hats.empty() && !swells.empty(), "Three channel tracks");

    // A region over beats 0..4, a step a beat: Kick alone, Hats alone, nobody, both.
    const auto turnId = model.addTurn(*sequence, 0.0, 4.0);
    auto turn = [&]() -> ofxOceanodeTimelineTurn& { return sequence->turns.regions.front(); };
    check(!turnId.empty() && sequence->turns.regions.size() == 1, "A Turns region");
    turn().stepBeats = 1.0; turn().seats = 1; turn().seed = 5; turn().hold = false;
    turn().weights = {{kick, {1.0f, 0.0f, 0.0f, 1.0f}}, {hats, {0.0f, 1.0f, 0.0f, 1.0f}}};
    check(!turn().mixerSolo, "Off in a new region");

    auto transport = owner->getTransport();
    auto at = [&](double beat) { transport->seekToBeat(beat); model.update(); model.applyAutomation(); };
    auto g = [&](int strip) { return mixer.gates[strip].get(); };
    transport->play();
    at(0.5);
    check(g(0) == 0.0f && g(1) == 0.0f && g(2) == 0.0f, "Off: no strip is touched");

    turn().mixerSolo = true;
    at(0.5);
    check(g(0) == 0.0f && g(1) == 1.0f, "Step 1: Kick has the floor, Hats is silenced (" + ofToString(g(0)) + " " + ofToString(g(1)) + ")");
    check(g(2) == 0.0f, "Swells, not in the region, is left alone");
    check(mixer.glides.count({0, 0}) == 1 && mixer.glides.count({0, 1}) == 1 && mixer.glides.count({0, 2}) == 0 &&
          mixer.glides[{0, 1}] > 0.0f && mixer.glides[{0, 1}] <= 10.0f, "The listed strips take a short fade");
    at(1.5);
    check(g(0) == 1.0f && g(1) == 0.0f, "Step 2: Hats has the floor, Kick is silenced (" + ofToString(g(0)) + " " + ofToString(g(1)) + ")");
    at(2.5);
    check(g(0) == 0.0f && g(1) == 0.0f, "Step 3, all weights 0: nobody is silenced");
    at(3.5);
    {
        const auto winners = model.turnWinners(*sequence, turn(), 3.5);
        check(winners.size() == 1, "Step 4: one of the two has the floor");
        const bool kickWins = !winners.empty() && winners.front() == kick;
        check(g(0) + g(1) == 1.0f && (g(0) == 0.0f) == kickWins,
              "Step 4: the strip silenced is the one turnWinners leaves out (" + ofToString(g(0)) + " " + ofToString(g(1)) + ")");
    }
    at(4.5);
    check(g(0) == 0.0f && g(1) == 0.0f, "After the region: open");
    at(0.5);
    check(g(1) == 1.0f, "Back in it: closed");
    transport->stop(); model.update(); model.applyAutomation();
    check(g(0) == 0.0f && g(1) == 0.0f, "Stopped: open");
    transport->play(); at(1.5);
    check(g(0) == 1.0f, "Playing again: closed");
    check(sequence->tracks.size() == 3, "The timeline itself gets no track");

    // A Mute track on the same strip adds up as OR.
    const auto muteTrack = model.createMuteTrack(*sequence);
    const auto muteClip = model.createClip(*sequence, muteTrack, "Mute", 0.0, 4.0);
    model.getClip(*sequence, muteTrack, muteClip)->lanes.front().multiGateRows[0] = {{0.25, 0.5, 1.0f}};
    at(0.5);
    check(g(0) == 1.0f && g(1) == 1.0f && g(2) == 1.0f, "With a Mute track's block: all closed");
    at(0.9);
    check(g(0) == 0.0f && g(1) == 1.0f && g(2) == 0.0f, "After the block: the turn alone again");
    model.removeTrack(*sequence, muteTrack); model.update(); model.applyAutomation();

    // Saved only when on; loaded.
    auto saved = model.toJson();
    check(saved["timelines"][0]["turns"]["regions"][0].value("mixerSolo", false), "Saved when on");
    turn().mixerSolo = false;
    check(!model.toJson()["timelines"][0]["turns"]["regions"][0].contains("mixerSolo"), "Not written when off");
    at(0.5);
    check(g(0) == 0.0f && g(1) == 0.0f, "Switched off while playing: the strips open");
    model.clear();
    model.fromJson(saved);
    sequence = model.timelineFor(model.timelinesOfCanvas("").front());
    check(sequence->turns.regions.size() == 1 && sequence->turns.regions.front().mixerSolo, "Loaded on");
    transport->play(); at(0.5); at(1.5);
    check(g(0) == 1.0f && g(1) == 0.0f, "Loaded, it silences the same strips (" + ofToString(g(0)) + " " + ofToString(g(1)) + ")");

    // Scheduled: Hats opens on beat 1 (its turn), stamped, the fade early.
    transport->stop(); model.update(); model.applyAutomation();
    std::vector<ofxOceanodeScheduledParameterEvent> sent;
    ofxOceanodeScheduling::registerParameterTarget(&mixer.getOceanodeParameter(mixer.gates[1]), &provider,
        [&](const ofxOceanodeScheduledParameterEvent& e) { sent.push_back(e); return true; });
    model.setSchedulingEnabled(true); model.setSchedulingLookaheadAdaptive(false); model.setSchedulingLookaheadMs(900);
    transport->seekToBeat(0.5); transport->play();
    model.update(); model.applyAutomation();
    const auto state = transport->getState();
    const uint64_t nowUs = state.steadyTimeUs != 0 ? state.steadyTimeUs : ofxOceanodeScheduling::steadyNowUs();
    const double secondsPerBeat = 60.0 / std::max(1.0f, state.bpm);
    for(int i = 0; i < 3; ++i) { model.update(); model.applyAutomation(); }
    std::vector<ofxOceanodeScheduledParameterEvent> off;
    for(const auto& e : sent) if(!e.isCorrection && ofToFloat(e.value) < 0.5f) off.push_back(e);
    check(!off.empty(), "Scheduled: Hats' strip is opened ahead (" + ofToString(sent.size()) + " events)");
    if(!off.empty()) {
        const double lead = (double(nowUs) + (1.0 - state.beatPosition) * secondsPerBeat * 1e6 - double(off[0].dueSteadyTimeUs)) / 1000.0;
        check(lead > 0.5 && lead < 8.0, "...on beat 1, the fade early: " + ofToString(lead) + " ms");
    }
    ofxOceanodeScheduling::unregisterOwner(&provider);
    transport->stop(); model.update();

    ofxOceanodeTimelineAudioGraph::setProvider(nullptr);
    if(failures > 0) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << "Turns Mixer solo passed: strips follow the floor, unlisted tracks and all-zero steps left alone, open outside / stopped / off, "
                 "OR with a Mute track, save/load, scheduled change of floor.\n";
    return 0;
}
'''

if __name__ == '__main__':
    sources = [str(p) for p in (native.ADDON / 'src').rglob('*.cpp')]
    sources += ['src/Managers/ofxOceanodeScheduling.cpp', 'src/Controls/ofxOceanodeBaseController.cpp']
    includes = [native.ADDON / 'src', *sorted({p.parent for p in (native.ADDON / 'src').rglob('*.h')})]
    native.fixture.main(extra_sources=sources, extra_includes=includes)
