#!/usr/bin/env python3
"""FX track: muting or soloing other tracks during an effect's block never leaves the effect's strip open.

The user muted instrument tracks while a block played its flanger, and the flanger kept sounding after the
block. A track mute changes the timeline (the engine's played copy is rebuilt) and the track's mixer strip. With
the scheduler on, the gates' closing edges are sent ahead, stamped: after every such edit, the last event each
gate was sent must be the value it holds after the block (effect closed, dry open), and it must also be so on the
frame path.
"""
import fx_track_regression as base
import attachment_regression as native

prefix = base.native.fixture.CASES.split('int main(int, char**) {')[0]

native.fixture.CASES = prefix + r'''
int main(int, char**) {
    ofDisableDataPath(); ofSeedRandom();
    auto window = std::make_shared<ofAppNoWindow>(); ofGetMainLoop()->setCurrentWindow(window);
    auto registry = std::make_shared<ofxOceanodeNodeRegistry>();
    registry->registerModel<KeySynth>("Test");
    registry->registerModel<FxNode>("Test");
    registry->registerModel<FxFilter>("Test");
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
    for(const char* name : {"Kick", "Hats", "Solo"}) model.requestChannel(ref, "Key Synth", name, ofColor::white, 0.0);
    model.serviceChannelRequests();
    while(model.consumeCreatedChannel(created)) {}
    model.endTimelineEdit(*sequence);
    auto named = [&](const std::string& name) {
        for(const auto& track : sequence->tracks) if(track.name == name) return track.id;
        return std::string();
    };
    const std::string kick = named("Kick"), hats = named("Hats");
    const auto fx = model.createFxTrack(*sequence);
    model.serviceChannelRequests();
    model.requestFxEffect(*sequence, fx, "Fx Filter", "Flanger");
    model.serviceChannelRequests();
    model.endTimelineEdit(*sequence);
    const auto* track = model.getTrack(*sequence, fx);
    const int dry = provider.channelStrip(*model.fxReturnNode(*track));
    const int flanger = provider.channelStrip(*model.fxEffectNode(*track, track->fxEffects[0]));
    // As preset 72's bar: a clip 12..16 whose block is the whole clip, another clip before it.
    const auto before = model.createClip(*sequence, fx, "FX", 0.0, 12.0);
    model.fillFxPattern(*sequence, fx, before, 3, 2.0);   // a block at 10..12
    const auto bar = model.createClip(*sequence, fx, "FX bar", 12.0, 4.0);
    model.getClip(*sequence, fx, bar)->lanes[0].multiGateRows[0] = {{0.0, 4.0, 1.0f}};
    {
        auto play = *model.playSettings(ref);
        play.loopEnabled = true; play.loopStartBeat = 0.0; play.loopEndBeat = 16.0;
        model.setPlaySettings(ref, play);
    }
    std::map<int, std::vector<ofxOceanodeScheduledParameterEvent>> sent;
    for(int strip : {dry, flanger})
        ofxOceanodeScheduling::registerParameterTarget(&mixer.getOceanodeParameter(mixer.gates[strip]), &provider,
            [&sent, strip](const ofxOceanodeScheduledParameterEvent& e) { sent[strip].push_back(e); return true; });
    auto transport = owner->getTransport();
    transport->setBpm(400.0f);   // a beat 150 ms: the lookahead (900 ms) reaches the bar's end from inside it
    model.setSchedulingEnabled(true); model.setSchedulingLookaheadAdaptive(false); model.setSchedulingLookaheadMs(900);
    int failures = 0;
    auto check = [&](bool ok, const std::string& text) { if(!ok) { std::cerr << "FAIL: " << text << "\n"; ++failures; } };
    // The value each gate holds after everything sent so far has played (the latest due time wins).
    auto lastSent = [&](int strip) {
        const auto& events = sent[strip];
        if(events.empty()) return std::string("none");
        auto latest = std::max_element(events.begin(), events.end(), [](const auto& a, const auto& b) { return a.dueSteadyTimeUs < b.dueSteadyTimeUs; });
        return latest->value;
    };
    auto frames = [&](int n) { for(int i = 0; i < n; ++i) { model.update(); model.applyAutomation(); } };
    const std::vector<std::pair<std::string, std::function<void()>>> edits = {
        {"nothing", [] {}},
        {"Kick muted", [&] { model.setTrackMuted(*sequence, kick, true); }},
        {"Kick and Hats muted", [&] { model.setTrackMuted(*sequence, kick, true); model.setTrackMuted(*sequence, hats, true); }},
        {"Kick soloed", [&] { model.setTrackSolo(*sequence, kick, true); }},
        {"Kick muted, then unmuted", [&] { model.setTrackMuted(*sequence, kick, true); frames(2); model.setTrackMuted(*sequence, kick, false); }},
    };
    for(const auto& [label, edit] : edits) {
        for(double inside : {12.3, 13.5, 15.6, 15.95}) {
            // Drawn: the flanger plays the bar (its only effect, chance 1).
            sent.clear();
            transport->stop(); frames(1);
            model.setTrackMuted(*sequence, kick, false); model.setTrackMuted(*sequence, hats, false); model.setTrackSolo(*sequence, kick, false);
            frames(1);
            transport->seekToBeat(inside); transport->play();
            frames(3);
            check(mixer.gates[flanger].get() == 0.0f, label + " at " + ofToString(inside) + ": the flanger plays (frame)");
            edit();
            frames(3);
            const bool soloed = label.find("solo") != std::string::npos;
            // After the bar (16, the loop's end: the next pass starts dry at 0..10) the flanger must be closed.
            check(lastSent(flanger) == "1" || (lastSent(flanger) == "none" && mixer.gates[flanger].get() == 1.0f),
                  label + " at " + ofToString(inside) + ": the last event sent to the flanger's strip closes it (" + lastSent(flanger) + ", " +
                  ofToString(sent[flanger].size()) + " events)");
            check(lastSent(dry) == "0" || lastSent(dry) == "none", label + " at " + ofToString(inside) + ": the dry strip ends open (" + lastSent(dry) + ")");
            if(lastSent(flanger) == "0") {
                const auto state = transport->getState();
                const uint64_t nowUs = state.steadyTimeUs != 0 ? state.steadyTimeUs : ofxOceanodeScheduling::steadyNowUs();
                for(const auto& e : sent[flanger])
                    std::cerr << "   flanger " << e.value << " due " << (double(e.dueSteadyTimeUs) - double(nowUs)) / 1000.0
                              << " ms" << (e.isCorrection ? " (correction)" : "") << " gen " << e.generation << "\n";
                std::cerr << "   now beat " << state.beatPosition << " gen " << state.generation << " loops " << state.loopCount << "\n";
            }
            (void)soloed;
        }
    }
    transport->stop(); frames(1);
    ofxOceanodeScheduling::unregisterOwner(&provider);
    ofxOceanodeTimelineAudioGraph::setProvider(nullptr);
    if(failures > 0) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << "FX track mute/solo passed: the effect's strip always ends closed after its block, whatever is muted or soloed in it.\n";
    return 0;
}
'''

if __name__ == '__main__':
    sources = [str(p) for p in (native.ADDON / 'src').rglob('*.cpp')]
    sources += ['src/Managers/ofxOceanodeScheduling.cpp', 'src/Controls/ofxOceanodeBaseController.cpp']
    includes = [native.ADDON / 'src', *sorted({p.parent for p in (native.ADDON / 'src').rglob('*.h')})]
    native.fixture.main(extra_sources=sources, extra_includes=includes)
