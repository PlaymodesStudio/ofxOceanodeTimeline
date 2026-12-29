#!/usr/bin/env python3
"""Channel tracks ("+ Track > Instrument", docs/daw-channels-plan.md).

Uses a real node and container (core's native headless fixture) and a fake
audio-graph provider in place of ofxOceanodeSuperCollider: the provider makes
the node, the timeline makes the track at the next update, as one undo step.
The track keeps only its node; saving and loading keep that, an older file
loads as a plain instrument track, and a copy of the track is never a
channel. Renames and colour changes reach the provider at the next update.
"""
import attachment_regression as native

native.fixture.CASES = r'''
#include "ofxOceanodeTimeline.h"
class KeySynth : public ofxOceanodeNodeModel {
public:
    KeySynth() : ofxOceanodeNodeModel("Key Synth") {}
    ofParameter<std::vector<float>> pitch, gate, velocity;
    bool kit = false;
    void setup() override {
        addParameter(pitch.set("Pitch", {60}, {0}, {127}));
        addParameter(gate.set("Gate", {0}, {0}, {1}));
        addParameter(velocity.set("Velocity", {1}, {0}, {1}));
    }
    bool getTimelineInstrument(ofxOceanodeTimelineInstrument& out) override {
        out = {};
        out.pitch = &static_cast<ofxOceanodeAbstractParameter&>(getParameterGroup().get("Pitch"));
        out.gate = &static_cast<ofxOceanodeAbstractParameter&>(getParameterGroup().get("Gate"));
        out.velocity = &static_cast<ofxOceanodeAbstractParameter&>(getParameterGroup().get("Velocity"));
        out.voices = 4; out.kit = kit;
        return true;
    }
};
// The Song macro's control pins, as the provider would hand them over.
class SongPins : public ofxOceanodeNodeModel {
public:
    SongPins() : ofxOceanodeNodeModel("Song Pins") {}
    ofParameter<float> bpm;
    ofParameter<std::vector<int>> trackSwitch;
    void setup() override {
        addParameter(bpm.set("BPM", 120, 20, 300));
        addParameter(trackSwitch.set("Track Switch", {1}, {0}, {1}));
    }
};
class Silent : public ofxOceanodeNodeModel {
public:
    Silent() : ofxOceanodeNodeModel("Silent") {}
};

// Stands in for ofxOceanodeSuperCollider: makes the node on the canvas.
struct FakeProvider : ofxOceanodeTimelineAudioGraphProvider {
    int made = 0;
    bool fail = false;
    std::vector<std::pair<std::string, ofColor>> looks;
    std::vector<ofxOceanodeTimelineAudioModel> audioModels(ofxOceanodeContainer&) override {
        return {{"Key Synth", "Key Synth", "Test", ofxOceanodeTimelineAudioModel::Role::Instrument}};
    }
    int lastChannels = 0;
    SongPins* song = nullptr;
    SongControls songControls(ofxOceanodeContainer&) override {
        SongControls controls;
        if(song == nullptr) return controls;
        controls.bpm = &static_cast<ofxOceanodeAbstractParameter&>(song->getParameterGroup().get("BPM"));
        controls.trackSwitch = &static_cast<ofxOceanodeAbstractParameter&>(song->getParameterGroup().get("Track Switch"));
        return controls;
    }
    ofxOceanodeNodeModel* createChannel(ofxOceanodeContainer& canvas, const std::string& model, const std::string&,
                                        const ofColor&, int channels, std::string& error) override {
        lastChannels = channels;
        if(fail) { error = "Refused."; return nullptr; }
        canvas.beginCanvasEdit();
        auto* node = canvas.createNodeFromName(model);
        canvas.endCanvasEdit();
        if(node == nullptr) { error = "Unknown."; return nullptr; }
        ++made;
        return &node->getNodeModel();
    }
    bool setChannelStrip(ofxOceanodeNodeModel&, const std::string& name, const ofColor& color) override {
        looks.emplace_back(name, color);
        return true;
    }
    // A new node of the model; the note inputs move to it (the old one stays: enough here).
    ofxOceanodeNodeModel* replaceNode(ofxOceanodeNodeModel& node, const std::string& model, int,
            const std::function<void(ofxOceanodeAbstractParameter&, ofxOceanodeAbstractParameter&)>& moved,
            std::string& error) override {
        auto* canvas = node.getHostContainer();
        canvas->beginCanvasEdit();
        auto* made = canvas->createNodeFromName(model);
        canvas->endCanvasEdit();
        if(made == nullptr) { error = "Unknown."; return nullptr; }
        auto& fresh = made->getNodeModel();
        for(const char* name : {"Pitch", "Gate", "Velocity"})
            moved(static_cast<ofxOceanodeAbstractParameter&>(node.getParameterGroup().get(name)),
                  static_cast<ofxOceanodeAbstractParameter&>(fresh.getParameterGroup().get(name)));
        return &fresh;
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
    registry->registerModel<Silent>("Test");
    registry->registerModel<SongPins>("Test");
    auto types = std::make_shared<ofxOceanodeTypesRegistry>();
    auto owner = std::make_shared<ofxOceanodeContainer>(registry, types); owner->setCanvasID("Canvas");
    auto& model = ofxOceanodeTimeline::attach(*owner);
    const auto ref = model.addTimeline("", "Timeline 1");
    model.setEditTarget(ref);
    model.setSchedulingEnabled(false);
    auto* sequence = model.timelineFor(ref);
    ofxOceanodeTimelineManager::CreatedChannel created;

    // No provider: nothing is made, and why is told.
    ofxOceanodeTimelineAudioGraph::setProvider(nullptr);
    model.requestChannel(ref, "Key Synth", "Lead", ofColor(200, 50, 50), 0.0);
    model.serviceChannelRequests();
    check(model.consumeCreatedChannel(created) && created.trackId.empty() && !created.error.empty(), "No provider: an error");
    check(sequence->tracks.empty(), "No provider: no track");

    FakeProvider provider;
    ofxOceanodeTimelineAudioGraph::setProvider(&provider);

    // The project's channel count: 2 at first, saved, and given to the provider.
    check(model.getProjectChannels() == 2, "Two channels by default");
    model.setProjectChannels(4);
    {
        const auto withChannels = model.toJson();
        model.setProjectChannels(2);
        model.fromJson(withChannels);
        check(model.getProjectChannels() == 4, "Saved and loaded");
        model.setEditTarget(model.timelinesOfCanvas("").front());
        sequence = model.timelineFor(model.timelinesOfCanvas("").front());
    }

    // Requested: nothing happens until the update runs the queue.
    model.requestChannel(model.timelinesOfCanvas("").front(), "Key Synth", "Lead", ofColor(200, 50, 50), 4.0);
    check(provider.made == 0 && sequence->tracks.empty(), "Made at the update, not at the request");
    model.serviceChannelRequests();
    check(model.consumeCreatedChannel(created) && created.error.empty() && !created.trackId.empty(), "Channel made");
    check(!model.consumeCreatedChannel(created), "One result per request");
    check(provider.lastChannels == 4, "The provider gets the project's channel count");
    const std::string trackId = created.trackId, clipId = created.clipId;
    const auto* track = model.getTrack(*sequence, trackId);
    check(track != nullptr && track->isChannelTrack() && track->name == "Lead", "A channel track named after it");
    check(track != nullptr && track->color == ofColor(200, 50, 50), "Coloured as asked");
    auto* node = track == nullptr ? nullptr : model.channelNode(*track);
    check(node != nullptr && dynamic_cast<KeySynth*>(node) != nullptr, "The track finds its node");
    check(track != nullptr && node != nullptr && track->channelSource == node->getParameterGroup().getEscapedName() &&
          track->channelCanvas == "Canvas", "It keeps the node's name and canvas, nothing else");
    check(track != nullptr && track->noteGroups.size() == 1 && track->bindings.size() == 3, "A note group on pitch, gate, velocity");
    const auto* clip = model.getClip(*sequence, trackId, clipId);
    check(clip != nullptr && clip->startBeat == 4.0 && clip->durationBeats == model.beatsPerBarOf(*sequence) &&
          clip->lanes.size() == 1 && clip->lanes.front().type == ofxOceanodeTimelineLaneType::PianoRoll,
          "A bar-long piano roll clip at the playhead");

    // One undo step: the editor closes the edit the request opened.
    check(model.endTimelineEdit(*sequence), "The creation is a timeline edit");
    const auto synthsNow = [&]() {
        int count = 0;
        for(auto* n : owner->getAllModules()) if(dynamic_cast<KeySynth*>(&n->getNodeModel())) ++count;
        return count;
    };
    check(model.undoTimelineEdit(*sequence) && sequence->tracks.empty(), "Undo removes the track");
    check(synthsNow() == 0, "...and the node the provider made for it (one step)");
    check(model.redoTimelineEdit(*sequence) && model.getTrack(*sequence, trackId) != nullptr &&
          model.getTrack(*sequence, trackId)->isChannelTrack(), "Redo brings the channel track back");
    // (Its node too: made again, so found again.)
    node = model.channelNode(*model.getTrack(*sequence, trackId));
    check(node != nullptr && synthsNow() == 1, "Redo brings its node back");

    // Saved and loaded: the channel stays.
    auto saved = model.toJson();
    const auto& savedTrack = saved["timelines"][0]["tracks"][0];
    check(savedTrack.contains("channelSource") && savedTrack.contains("channelCanvas"), "Saved with its node");
    model.clear();
    model.fromJson(saved);
    sequence = model.timelineFor(model.timelinesOfCanvas("").front());
    track = sequence == nullptr || sequence->tracks.empty() ? nullptr : &sequence->tracks.front();
    check(track != nullptr && track->isChannelTrack() && model.channelNode(*track) == node, "Loaded, it is a channel again");

    // An older file (no channel keys): a plain instrument track.
    auto older = saved;
    older["timelines"][0]["tracks"][0].erase("channelSource");
    older["timelines"][0]["tracks"][0].erase("channelCanvas");
    model.clear();
    model.fromJson(older);
    sequence = model.timelineFor(model.timelinesOfCanvas("").front());
    check(sequence != nullptr && sequence->tracks.size() == 1 && !sequence->tracks.front().isChannelTrack() &&
          sequence->tracks.front().noteGroups.size() == 1, "An older file: an instrument track");
    // And a plain track saves no channel keys.
    check(!model.toJson()["timelines"][0]["tracks"][0].contains("channelSource"), "Plain tracks save no channel keys");

    // A copy is never the channel (it plays the same node as a plain track).
    model.clear();
    model.fromJson(saved);
    const auto loadedRef = model.timelinesOfCanvas("").front();
    sequence = model.timelineFor(loadedRef);
    const auto copy = model.duplicateTrack(*sequence, sequence->tracks.front().id);
    const auto* copied = model.getTrack(*sequence, copy);
    check(copied != nullptr && !copied->isChannelTrack() && copied->noteGroups.size() == 1, "Duplicate: a plain instrument track");
    check(sequence->tracks.front().isChannelTrack(), "The original stays the channel");

    // Rename and colour: the strip follows at the next update, latest wins.
    auto& lead = sequence->tracks.front();
    model.renameTrack(*sequence, lead.id, "Bass");
    model.syncChannelStrip(lead);
    lead.color = ofColor(10, 20, 30);
    model.syncChannelStrip(lead);
    check(provider.looks.empty(), "The strip waits for the update");
    model.serviceChannelRequests();
    check(provider.looks.size() == 1 && provider.looks.front().first == "Bass" &&
          provider.looks.front().second == ofColor(10, 20, 30), "One strip update, with the latest name and colour");
    model.syncChannelStrip(*copied);
    model.serviceChannelRequests();
    check(provider.looks.size() == 1, "A plain track updates no strip");

    // The provider refuses, or makes something that takes no notes.
    provider.fail = true;
    const size_t before = sequence->tracks.size();
    model.requestChannel(loadedRef, "Key Synth", "Pad", ofColor::white, 0.0);
    model.serviceChannelRequests();
    check(model.consumeCreatedChannel(created) && created.trackId.empty() && created.error == "Refused.", "Refused: its error");
    provider.fail = false;
    model.requestChannel(loadedRef, "Silent", "Quiet", ofColor::white, 0.0);
    model.serviceChannelRequests();
    check(model.consumeCreatedChannel(created) && created.trackId.empty() && !created.error.empty(), "No notes: an error");
    check(sequence->tracks.size() == before, "No track either time");

    // A kit gets a Drum Grid.
    auto& kitNode = owner->createNode(std::make_unique<KeySynth>(), 9);
    auto& kitModel = static_cast<KeySynth&>(kitNode.getNodeModel());
    kitModel.kit = true;
    ofxOceanodeTimelineInstrument instrument;
    kitModel.getTimelineInstrument(instrument);
    std::string kitClip, kitLane;
    const auto kitTrack = model.createInstrumentTrack(*sequence, "Drums", instrument, 0.0, 4.0, &kitClip, &kitLane);
    const auto* kitLanePtr = model.getLane(*sequence, kitTrack, kitClip, kitLane);
    check(kitLanePtr != nullptr && kitLanePtr->type == ofxOceanodeTimelineLaneType::DrumGrid, "A kit: Drum Grid");
    check(model.createInstrumentTrack(*sequence, "None", ofxOceanodeTimelineInstrument{}, 0.0, 4.0).empty(),
          "Nothing to play: no track");

    // Effect edits wait for the update too; a provider that cannot do them says so.
    if(auto* lead = model.channelNode(sequence->tracks.front())) {
        model.requestInsertEffect(*lead, "Key Synth");
        std::string effectError;
        check(!model.consumeChannelError(effectError), "The effect waits for the update");
        model.serviceChannelRequests();
        check(model.consumeChannelError(effectError) && !effectError.empty(), "An effect the provider cannot insert: its error");
    } else check(false, "The channel's node for the effect check");

    // Replace: the track plays the new node, its automation follows, and a
    // track still named after the old node takes the new one's name.
    {
        auto& lead = sequence->tracks.front();
        auto* old = model.channelNode(lead);
        check(old != nullptr, "The channel's node for the replace check");
        if(old != nullptr) {
            model.renameTrack(*sequence, lead.id, "Key Synth");
            model.serviceChannelRequests();
            const std::string oldName = lead.channelSource;
            std::vector<std::string> oldPaths;
            for(const auto& binding : lead.bindings) oldPaths.push_back(binding.parameterPath);
            const size_t looksBefore = provider.looks.size();
            model.requestReplaceNode(*old, "Key Synth", "Fresh Synth");
            check(model.channelNode(sequence->tracks.front()) == old, "The replace waits for the update");
            model.serviceChannelRequests();
            auto& replaced = sequence->tracks.front();
            auto* fresh = model.channelNode(replaced);
            check(fresh != nullptr && fresh != old && replaced.channelSource != oldName, "The track plays the new node");
            bool moved = !replaced.bindings.empty();
            for(const auto& binding : replaced.bindings) {
                auto* parameter = owner->findTimelineParameter(binding.parameterPath);
                moved = moved && parameter != nullptr && parameter->getNodeModel() == fresh;
            }
            check(moved, "Its note bindings point at the new node");
            check(replaced.name == "Fresh Synth", "Named after the new node");
            model.serviceChannelRequests();
            check(provider.looks.size() == looksBefore + 1 && provider.looks.back().first == "Fresh Synth", "Its strip renamed");
            check(model.endTimelineEdit(*sequence), "The replace is a timeline edit");
            check(model.undoTimelineEdit(*sequence) && sequence->tracks.front().channelSource == oldName &&
                  sequence->tracks.front().bindings.front().parameterPath == oldPaths.front(), "Undo brings the old node's paths back");
            std::string replaceError;
            check(!model.consumeChannelError(replaceError), "No error");
        }
    }

    // The Song's controls: Track Switch silences the i-th channel track
    // (playback only: its M and the saved file stay), BPM is the tempo both ways.
    {
        auto* pinsNode = owner->createNodeFromName("Song Pins");
        provider.song = pinsNode == nullptr ? nullptr : dynamic_cast<SongPins*>(&pinsNode->getNodeModel());
        check(provider.song != nullptr, "Song pins made");
        auto& first = sequence->tracks.front();
        check(first.isChannelTrack(), "The first track is a channel");
        if(provider.song != nullptr && first.isChannelTrack()) {
            model.serviceChannelRequests();
            check(model.isTrackAudible(first), "Track Switch {1}: on");
            provider.song->trackSwitch.set({0});
            model.serviceChannelRequests();
            check(!model.isTrackAudible(first) && !first.muted, "Track Switch {0}: off, its M untouched");
            check(model.toJson().dump().find("Track Switch") == std::string::npos, "Not saved by the timeline");
            provider.song->trackSwitch.set({1, 0, 0});
            model.serviceChannelRequests();
            check(model.isTrackAudible(first), "Back on");
            provider.song->trackSwitch.set({});
            model.serviceChannelRequests();
            check(model.isTrackAudible(first), "Past the end: on");

            // BPM: the tempo shown at first sight, then a change of the pin sets the tempo.
            auto* root = ofxOceanodeShared::getRootContainer();
            if(root != nullptr) {
                const float tempo = root->getTransportState().bpm;
                check(std::abs(provider.song->bpm.get() - tempo) < 1e-3f, "BPM shows the tempo at first sight");
                provider.song->bpm.set(97.0f);
                model.serviceChannelRequests();
                check(std::abs(root->getTransportState().bpm - 97.0f) < 1e-3f, "BPM sets the global tempo");
                root->setBpm(133.0f, false);
                model.serviceChannelRequests();
                check(std::abs(provider.song->bpm.get() - 133.0f) < 1e-3f, "A tempo set elsewhere reaches BPM");
                model.serviceChannelRequests();
                check(std::abs(root->getTransportState().bpm - 133.0f) < 1e-3f, "No echo");
            } else std::cout << "(no root container in this fixture: BPM not checked)\n";
        }
        provider.song = nullptr;
        model.serviceChannelRequests();
        check(model.isTrackAudible(sequence->tracks.front()), "No Song controls: nothing switched off");
    }

    ofxOceanodeTimelineAudioGraph::setProvider(nullptr);
    if(failures > 0) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << "Channel tracks passed: queue, track, undo, save/load, older files, copies, strip sync, errors, kits, replace, Song controls.\n";
    return 0;
}
'''

if __name__ == '__main__':
    sources = [str(p) for p in (native.ADDON / 'src').rglob('*.cpp')]
    sources += ['src/Managers/ofxOceanodeScheduling.cpp', 'src/Controls/ofxOceanodeBaseController.cpp']
    includes = [native.ADDON / 'src', *sorted({p.parent for p in (native.ADDON / 'src').rglob('*.h')})]
    native.fixture.main(extra_sources=sources, extra_includes=includes)
