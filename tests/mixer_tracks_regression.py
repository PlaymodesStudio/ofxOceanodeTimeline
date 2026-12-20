#!/usr/bin/env python3
"""Mixer tracks: returns, groups and the master (docs/daw-channels-plan.md).

Real nodes and timeline (core's native headless fixture), a fake provider
and a fake mixer that keeps its buses, returns and track outputs.

- "+ Track > Return" adds a return to the Song's mixer and a track for it;
  undo takes both away, redo brings them back with the return's settings.
- A Master track: one per timeline.
- A folder made a group gets a bus; the channel tracks inside it play into
  it, and into the master again when they leave it or it stops being one.
- Mixer tracks' names, mute and solo reach their strips.
- Saved and loaded; a copy is a plain track.
"""
import attachment_regression as native

native.fixture.CASES = r'''
#include "ofxOceanodeTimeline.h"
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
    struct Strip { std::string name; bool mute = false, solo = false; float level = 1.0f; ofJson state() const { return {{"name", name}, {"level", level}}; } };
    std::vector<Strip> buses, returns;
    std::map<int, int> outputs;   // track strip -> 0 master, k bus k
    std::map<int, Strip> tracks;  // track strips' mute and solo
    std::vector<int> displayOrder;
    int highlighted = -1, clicked = -1;
};

struct FakeProvider : ofxOceanodeTimelineAudioGraphProvider {
    Mixer* mixer = nullptr;
    std::map<const ofxOceanodeNodeModel*, int> strips;   // channel synth -> its strip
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
    std::vector<Mixer::Strip>* list(int kind) { return kind == 1 ? &mixer->buses : kind == 2 ? &mixer->returns : nullptr; }
    void setStripDisplayOrder(ofxOceanodeNodeModel&, const std::vector<int>& order) override { mixer->displayOrder = order; }
    void setHighlightedStrip(ofxOceanodeNodeModel&, int index) override { mixer->highlighted = index; }
    int takeClickedStrip(ofxOceanodeNodeModel&) override { return std::exchange(mixer->clicked, -1); }
    int addMixerStrip(ofxOceanodeNodeModel&, int kind, const std::string& name, const ofColor&) override {
        auto* l = list(kind); if(l == nullptr) return -1;
        l->push_back({name});
        return (int)l->size() - 1;
    }
    int mixerStripCount(ofxOceanodeNodeModel&, int kind) override { auto* l = list(kind); return l == nullptr ? 0 : (int)l->size(); }
    bool removeLastMixerStrip(ofxOceanodeNodeModel&, int kind) override { auto* l = list(kind); if(!l || l->empty()) return false; l->pop_back(); return true; }
    bool appendMixerStrip(ofxOceanodeNodeModel&, int kind, const ofJson& state) override {
        auto* l = list(kind); if(!l) return false;
        Mixer::Strip strip; strip.name = state.value("name", std::string()); strip.level = state.value("level", 1.0f);
        l->push_back(strip);
        return true;
    }
    bool mixerStripState(ofxOceanodeNodeModel&, int kind, int index, ofJson& state) override {
        auto* l = list(kind); if(!l || index < 0 || index >= (int)l->size()) return false;
        state = (*l)[index].state();
        return true;
    }
    int stripOutput(ofxOceanodeNodeModel&, int strip) override { return mixer->outputs[strip]; }
    bool setStripOutput(ofxOceanodeNodeModel&, int strip, int output) override { mixer->outputs[strip] = output; return true; }
    bool stripControl(ofxOceanodeNodeModel&, int kind, int index, const std::string& control, StripControl& out) override {
        auto* l = list(kind); if(!l || index < 0 || index >= (int)l->size()) return false;
        auto& strip = (*l)[index];
        if(control == "Mute") { out.value = strip.mute; out.toggle = true; return true; }
        if(control == "Solo") { out.value = strip.solo; out.toggle = true; return true; }
        if(control == "Level") { out.value = strip.level; return true; }
        return false;
    }
    bool setStripControl(ofxOceanodeNodeModel&, int kind, int index, const std::string& control, float value) override {
        auto* l = list(kind);
        if(kind == 0) {
            auto& strip = mixer->tracks[index];
            if(control == "Mute") strip.mute = value >= 0.5f; else if(control == "Solo") strip.solo = value >= 0.5f; else return false;
            return true;
        }
        if(!l || index < 0 || index >= (int)l->size()) return false;
        auto& strip = (*l)[index];
        if(control == "Mute") strip.mute = value >= 0.5f;
        else if(control == "Solo") strip.solo = value >= 0.5f;
        else if(control == "Level") strip.level = value;
        else return false;
        return true;
    }
    bool routeToMixer(ofxOceanodeNodeModel& source, const std::string&, const ofColor&, int, std::string&) override {
        auto* canvas = source.getHostContainer();
        canvas->beginCanvasEdit();
        routed = canvas->createNodeFromName("Mixer");   // (the patch the routing changes)
        canvas->endCanvasEdit();
        strips[&source] = (int)strips.size();
        return true;
    }
    ofxOceanodeNode* routed = nullptr;
    bool setMixerStripLook(ofxOceanodeNodeModel&, int kind, int index, const std::string& name, const ofColor&) override {
        auto* l = list(kind); if(!l || index < 0 || index >= (int)l->size()) return false;
        (*l)[index].name = name;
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
    auto update = [&]() { for(int i = 0; i < 16; ++i) model.serviceChannelRequests(); };

    // ---- A return track.
    model.requestMixerTrack(ref, "return");
    model.serviceChannelRequests();
    check(model.consumeCreatedChannel(created) && !created.trackId.empty(), "A return track made");
    const std::string returnId = created.trackId;
    const auto* returnTrack = model.getTrack(*sequence, returnId);
    check(returnTrack != nullptr && returnTrack->mixerRole == "return" && returnTrack->mixerIndex == 0 &&
          model.mixerOf(*returnTrack) == &mixer && mixer.returns.size() == 1, "On the mixer's first return");
    check(model.endTimelineEdit(*sequence), "One step");
    mixer.returns[0].level = 0.5f;
    check(model.undoTimelineEdit(*sequence) && model.getTrack(*sequence, returnId) == nullptr && mixer.returns.empty(),
          "Undo: track and return gone");
    check(model.redoTimelineEdit(*sequence) && model.getTrack(*sequence, returnId) != nullptr && mixer.returns.size() == 1,
          "Redo: both back");

    // Its name, mute and solo reach its strip.
    model.renameTrack(*sequence, returnId, "Hall");
    model.setTrackMuted(*sequence, returnId, true);
    update();
    check(mixer.returns[0].name == "Hall" && mixer.returns[0].mute, "Name and mute reach the return");
    model.setTrackMuted(*sequence, returnId, false);
    update();
    check(!mixer.returns[0].mute, "Unmuted");

    // ---- The master: one per timeline.
    model.requestMixerTrack(ref, "master");
    model.requestMixerTrack(ref, "master");
    model.serviceChannelRequests();
    int masters = 0;
    for(const auto& track : sequence->tracks) masters += track.mixerRole == "master" ? 1 : 0;
    check(masters == 1, "One Master track");
    while(model.consumeCreatedChannel(created)) {}
    model.endTimelineEdit(*sequence);

    // ---- A group: the channel tracks in the folder play into its bus.
    model.requestChannel(ref, "Key Synth", "Lead", ofColor::white, 0.0);
    model.requestChannel(ref, "Key Synth", "Bass", ofColor::white, 0.0);
    model.serviceChannelRequests();
    std::vector<std::string> channels;
    while(model.consumeCreatedChannel(created)) if(!created.trackId.empty()) channels.push_back(created.trackId);
    check(channels.size() == 2, "Two channel tracks");
    model.endTimelineEdit(*sequence);
    const auto folder = model.createFolder(*sequence, "Drums", "");
    model.moveTrack(*sequence, channels[0], folder, 0);
    model.requestGroupFolder(ref, folder, true);
    update();
    const auto* folderTrack = model.getTrack(*sequence, folder);
    check(folderTrack != nullptr && folderTrack->mixerRole == "group" && mixer.buses.size() == 1, "The folder is a group with a bus");
    check(mixer.outputs[0] == 1 && mixer.outputs[1] == 0, "The track in it plays into its bus; the other into the master");
    check(model.endTimelineEdit(*sequence), "Grouping is a step");
    model.moveTrack(*sequence, channels[1], folder, 1);
    update();
    check(mixer.outputs[1] == 1, "A track moved in follows");
    model.moveTrack(*sequence, channels[1], "", 0);
    update();
    check(mixer.outputs[1] == 0, "...and out");
    model.requestGroupFolder(ref, folder, false);
    update();
    check(model.getTrack(*sequence, folder)->mixerRole.empty() && mixer.buses.empty() && mixer.outputs[0] == 0,
          "Ungrouped: the bus goes, its tracks play into the master");
    check(model.endTimelineEdit(*sequence) && model.undoTimelineEdit(*sequence), "Undo the ungrouping");
    update();
    check(model.getTrack(*sequence, folder)->mixerRole == "group" && mixer.buses.size() == 1 && mixer.outputs[0] == 1,
          "Grouped again, the bus back");

    // ---- The strips follow the tracks: their order (the mixer's view), mute and solo.
    model.moveTrack(*sequence, channels[1], "", 0);
    update();
    check(mixer.displayOrder.size() == 2 && mixer.displayOrder[0] == 1, "Bass moved first: its strip shows first");
    model.setTrackMuted(*sequence, channels[1], true);
    model.serviceChannelRequests();   // (at once: no wait for the periodic sync)
    check(mixer.tracks[1].mute && !mixer.tracks[0].mute, "Muting the track mutes its strip");
    model.setTrackSolo(*sequence, channels[0], true);
    model.serviceChannelRequests();
    check(mixer.tracks[0].solo, "Solo too");
    mixer.tracks[1].mute = false;   // by hand, in the mixer
    update();
    check(!mixer.tracks[1].mute, "A mute changed in the mixer stays until the track's changes");

    // ---- Selection both ways.
    check(model.syncStripSelection(*sequence, channels[0], true).empty() && mixer.highlighted == 0,
          "The selected track's strip is outlined");
    mixer.clicked = 1;
    check(model.syncStripSelection(*sequence, channels[0], true) == channels[1], "A strip clicked in the mixer gives its track");
    check(model.syncStripSelection(*sequence, std::string(), true).empty() && mixer.highlighted == -1, "Nothing selected: no outline");

    // ---- Buses and returns added or removed in the mixer's window: the
    // tracks find theirs again by name.
    // (A step recorded before the remap still undoes and redoes.)
    while(model.endTimelineEdit(*sequence)) {}
    model.beginTimelineEdit(*sequence);
    model.renameTrack(*sequence, channels[1], "Bass 2");
    check(model.endTimelineEdit(*sequence), "A step before the remap");
    mixer.buses.insert(mixer.buses.begin(), Mixer::Strip{"Other"});
    update();
    check(model.mixerIndexOf(*model.getTrack(*sequence, folder)) == 1, "Remapped");
    check(model.undoTimelineEdit(*sequence) && model.getTrack(*sequence, channels[1])->name == "Bass", "The earlier step undoes after a remap");
    update();
    check(model.mixerIndexOf(*model.getTrack(*sequence, folder)) == 1, "...and the index is found again");
    check(model.redoTimelineEdit(*sequence) && model.getTrack(*sequence, channels[1])->name == "Bass 2", "...and redoes");
    update();
    mixer.buses.erase(mixer.buses.begin());
    update();
    check(model.mixerIndexOf(*model.getTrack(*sequence, folder)) == 0, "Back");
    while(model.endTimelineEdit(*sequence)) {}
    mixer.buses.insert(mixer.buses.begin(), Mixer::Strip{"Other"});
    mixer.returns.insert(mixer.returns.begin(), Mixer::Strip{"Plate"});
    update();
    check(model.mixerIndexOf(*model.getTrack(*sequence, folder)) == 1 && model.mixerIndexOf(*model.getTrack(*sequence, returnId)) == 1,
          "A bus and a return put before theirs: the group and return tracks follow them");
    check(mixer.outputs[0] == 2 && mixer.buses[0].name == "Other", "The group's tracks play into its bus at its new place; the other bus is left alone");
    mixer.buses.erase(mixer.buses.begin());
    mixer.returns.erase(mixer.returns.begin());
    update();
    check(model.mixerIndexOf(*model.getTrack(*sequence, folder)) == 0 && model.mixerIndexOf(*model.getTrack(*sequence, returnId)) == 0 && mixer.outputs[0] == 1,
          "...and back when they go");
    model.renameTrack(*sequence, folder, "Perc");
    update();
    check(model.mixerIndexOf(*model.getTrack(*sequence, folder)) == 0 && mixer.buses[0].name == "Perc", "A renamed group keeps its bus, which takes the name");
    while(model.endTimelineEdit(*sequence)) {}

    // ---- A node patched by hand, reaching no strip: routed as it is adopted.
    owner->beginCanvasEdit();
    auto* loose = &owner->createNodeFromName("Key Synth")->getNodeModel();
    owner->endCanvasEdit();
    std::string adoptError;
    check(!model.canAdoptChannel(*loose) && model.canRouteChannel(*loose), "A loose synth can't be adopted as it is, but can be routed");
    const size_t tracksBefore = sequence->tracks.size();
    model.requestAdoptChannel(ref, *loose, true);
    check(sequence->tracks.size() == tracksBefore, "At the update, not at once");
    model.serviceChannelRequests();
    while(model.consumeChannelError(adoptError)) {}
    const auto adopted = sequence->tracks.size() > tracksBefore ? sequence->tracks.back().id : std::string();
    const auto* adoptedTrack = model.getTrack(*sequence, adopted);
    check(adoptedTrack != nullptr && adoptedTrack->isChannelTrack() && provider.routed != nullptr, "Routed and adopted: " + adoptError);
    const size_t nodesWithRoute = owner->getAllModules().size();
    check(model.endTimelineEdit(*sequence) && model.undoTimelineEdit(*sequence), "One step");
    check(model.getTrack(*sequence, adopted) == nullptr && owner->getAllModules().size() == nodesWithRoute - 1,
          "Undo: the track and the routing go together");

    // ---- Saved and loaded; copies are plain.
    const auto saved = model.toJson();
    model.clear();
    model.fromJson(saved);
    sequence = model.timelineFor(model.timelinesOfCanvas("").front());
    const auto* loaded = model.getTrack(*sequence, returnId);
    check(loaded != nullptr && loaded->mixerRole == "return" && loaded->mixerIndex == 0 && model.mixerOf(*loaded) == &mixer,
          "Loaded, the return track shows its return again");
    const auto copy = model.duplicateTrack(*sequence, returnId);
    check(model.getTrack(*sequence, copy) != nullptr && !model.getTrack(*sequence, copy)->isMixerTrack(), "A copy is a plain track");

    ofxOceanodeTimelineAudioGraph::setProvider(nullptr);
    if(failures > 0) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << "Mixer tracks passed: return (undo/redo, name, mute), one master, groups (bus, tracks in and out, ungroup, undo), buses and returns found again by name, route on adopt (one step), save/load, copies.\n";
    return 0;
}
'''

if __name__ == '__main__':
    sources = [str(p) for p in (native.ADDON / 'src').rglob('*.cpp')]
    sources += ['src/Managers/ofxOceanodeScheduling.cpp', 'src/Controls/ofxOceanodeBaseController.cpp']
    includes = [native.ADDON / 'src', *sorted({p.parent for p in (native.ADDON / 'src').rglob('*.h')})]
    native.fixture.main(extra_sources=sources, extra_includes=includes)
