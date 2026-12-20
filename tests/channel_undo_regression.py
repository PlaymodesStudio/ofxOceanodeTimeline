#!/usr/bin/env python3
"""Channel actions are one undo step: timeline, canvas and mixer strips.

Real nodes, cables and canvas history (core's native headless fixture), a
fake audio-graph provider and a fake mixer whose strips shift as Mixer Pro's
do (a strip taken out moves the later sources up one input).

- Making a channel: undo takes the track, its node and its new strip away;
  redo brings all three back.
- Delete track: its node and strip go, the next track's source moves up;
  undo puts the strip back in its place with its settings, the node and its
  cable; redo deletes again.
- Duplicate track: a new node on a new strip, the copy's automation on it;
  undo takes them away.
- A step whose canvas edits are no longer the next to undo (the patch moved
  on) steps only the timeline.
"""
import attachment_regression as native

native.fixture.CASES = r'''
#include "ofxOceanodeTimeline.h"
class KeySynth : public ofxOceanodeNodeModel {
public:
    KeySynth() : ofxOceanodeNodeModel("Key Synth") {}
    ofParameter<std::vector<float>> pitch, gate;
    ofParameter<float> cutoff, out;
    void setup() override {
        addParameter(pitch.set("Pitch", {60}, {0}, {127}));
        addParameter(gate.set("Gate", {0}, {0}, {1}));
        addParameter(cutoff.set("Cutoff", 0.5f, 0.0f, 1.0f));
        addOutputParameter(out.set("Out", 0.0f, 0.0f, 1.0f));
    }
    bool getTimelineInstrument(ofxOceanodeTimelineInstrument& result) override {
        result = {};
        result.pitch = &getOceanodeParameter(pitch);
        result.gate = &getOceanodeParameter(gate);
        result.voices = 4;
        return true;
    }
};
// Eight inputs; `strips` of them in use, each with its settings.
class Mixer : public ofxOceanodeNodeModel {
public:
    Mixer() : ofxOceanodeNodeModel("Mixer") {}
    ofParameter<float> in[8];
    std::vector<ofJson> strips;
    void setup() override { for(int i = 0; i < 8; i++) addParameter(in[i].set("In " + ofToString(i + 1), 0.0f, 0.0f, 1.0f)); }
    ofxOceanodeAbstractParameter& input(int i) { return getOceanodeParameter(in[i]); }
    // Sources move by position, as Mixer Pro's reorder does (outside any canvas edit).
    void shift(int from, int by) {
        auto* canvas = getHostContainer();
        std::vector<std::pair<ofxOceanodeAbstractParameter*, int>> moving;
        for(int i = from; i < 8; i++)
            if(auto* cable = input(i).getInConnection()) { moving.emplace_back(&cable->getSourceParameter(), i + by); cable->deleteSelf(); }
        for(auto& [source, to] : moving) if(to >= 0 && to < 8) canvas->createConnection(*source, input(to));
    }
};

struct FakeProvider : ofxOceanodeTimelineAudioGraphProvider {
    Mixer* mixer = nullptr;
    std::vector<ofxOceanodeTimelineAudioModel> audioModels(ofxOceanodeContainer&) override { return {}; }
    ofxOceanodeNodeModel* createChannel(ofxOceanodeContainer& canvas, const std::string& model, const std::string& name,
                                        const ofColor&, int, std::string& error) override {
        canvas.beginCanvasEdit();
        auto* node = canvas.createNodeFromName(model);
        const int strip = (int)mixer->strips.size();
        mixer->strips.push_back({{"name", name}});
        canvas.createConnection(node->getNodeModel().getOceanodeParameter(static_cast<KeySynth&>(node->getNodeModel()).out), mixer->input(strip));
        canvas.endCanvasEdit();
        if(node == nullptr) { error = "Unknown."; return nullptr; }
        return &node->getNodeModel();
    }
    bool setChannelStrip(ofxOceanodeNodeModel&, const std::string&, const ofColor&) override { return true; }
    ofxOceanodeNodeModel* channelMixer(ofxOceanodeNodeModel&) override { return mixer; }
    int channelStrip(ofxOceanodeNodeModel& source) override {
        for(auto* cable : static_cast<KeySynth&>(source).getOceanodeParameter(static_cast<KeySynth&>(source).out).getOutConnections())
            for(int i = 0; i < 8; i++) if(&cable->getSinkParameter() == &mixer->input(i)) return i;
        return -1;
    }
    int stripCount(ofxOceanodeNodeModel&) override { return (int)mixer->strips.size(); }
    bool stripState(ofxOceanodeNodeModel&, int index, ofJson& state) override {
        if(index < 0 || index >= (int)mixer->strips.size()) return false;
        state = mixer->strips[index];
        return true;
    }
    bool removeStrip(ofxOceanodeNodeModel&, int index) override {
        if(index < 0 || index >= (int)mixer->strips.size()) return false;
        mixer->strips.erase(mixer->strips.begin() + index);
        mixer->shift(index + 1, -1);
        return true;
    }
    bool insertStrip(ofxOceanodeNodeModel&, int index, const ofJson& state) override {
        if(index < 0 || index > (int)mixer->strips.size()) return false;
        mixer->shift(index, +1);
        mixer->strips.insert(mixer->strips.begin() + index, state);
        return true;
    }
    bool removeChannel(ofxOceanodeNodeModel& source, std::string& error) override {
        auto* canvas = source.getHostContainer();
        const auto found = canvas->getParameterGroupNodesMap().find(source.getParameterGroup().getEscapedName());
        if(found == canvas->getParameterGroupNodesMap().end()) { error = "Gone."; return false; }
        canvas->beginCanvasEdit();
        found->second->deleteSelf();
        canvas->endCanvasEdit();
        return true;
    }
    ofxOceanodeNodeModel* duplicateChannel(ofxOceanodeNodeModel& source, const std::string& name, const ofColor&,
                                           std::vector<std::pair<ofxOceanodeNodeModel*, ofxOceanodeNodeModel*>>& copies,
                                           std::string& error) override {
        auto* canvas = source.getHostContainer();
        canvas->beginCanvasEdit();
        auto* node = canvas->createNodeFromName("Key Synth");
        auto& copy = static_cast<KeySynth&>(node->getNodeModel());
        copy.cutoff = static_cast<KeySynth&>(source).cutoff.get();
        const int strip = (int)mixer->strips.size();
        mixer->strips.push_back({{"name", name}});
        canvas->createConnection(copy.getOceanodeParameter(copy.out), mixer->input(strip));
        canvas->endCanvasEdit();
        copies = {{&source, &copy}};
        return &copy;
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
    types->registerType<float>("f");   // (cables are made through the canvas's registry)
    ofxOceanodeTypesRegistry::getInstance()->registerType<float>("f");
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
    auto sourceOn = [&](int input) -> KeySynth* {
        auto* cable = mixer.input(input).getInConnection();
        return cable == nullptr ? nullptr : dynamic_cast<KeySynth*>(cable->getSourceParameter().getNodeModel());
    };
    auto synths = [&]() {
        int count = 0;
        for(auto* node : owner->getAllModules()) if(dynamic_cast<KeySynth*>(&node->getNodeModel())) ++count;
        return count;
    };
    ofxOceanodeTimelineManager::CreatedChannel created;
    auto make = [&](const std::string& name) {
        model.requestChannel(ref, "Key Synth", name, ofColor::white, 0.0);
        model.serviceChannelRequests();
        check(model.consumeCreatedChannel(created) && created.error.empty(), name + " made");
        check(model.endTimelineEdit(*sequence), name + ": one timeline step");
        return created.trackId;
    };
    const auto lead = make("Lead");
    const auto bass = make("Bass");
    check(mixer.strips.size() == 2 && sourceOn(0) != nullptr && sourceOn(1) != nullptr && synths() == 2,
          "Two channels, two strips: " + ofToString(mixer.strips.size()) + " strips, " + ofToString(synths()) + " synths, on0 " +
          ofToString(sourceOn(0) != nullptr) + " on1 " + ofToString(sourceOn(1) != nullptr) + " cables " + ofToString(owner->getAllConnections().size()));

    // ---- Making a channel: one undo for track, node and strip.
    check(model.undoTimelineEdit(*sequence), "Undo the second channel");
    check(model.getTrack(*sequence, bass) == nullptr && synths() == 1 && mixer.strips.size() == 1 && sourceOn(1) == nullptr,
          "Undo: its track, node and strip are gone (" + ofToString(synths()) + " synths, " + ofToString(mixer.strips.size()) + " strips)");
    check(model.redoTimelineEdit(*sequence), "Redo it");
    const auto* bassTrack = model.getTrack(*sequence, bass);
    check(bassTrack != nullptr && model.channelNode(*bassTrack) != nullptr && mixer.strips.size() == 2 &&
          sourceOn(1) == model.channelNode(*bassTrack), "Redo: track, node and strip, cabled again");

    // ---- Delete track: graph and strip go, the next one moves up.
    const auto* leadTrack = model.getTrack(*sequence, lead);
    auto* leadSynth = leadTrack == nullptr ? nullptr : model.channelNode(*leadTrack);
    auto* bassSynth = bassTrack == nullptr ? nullptr : dynamic_cast<KeySynth*>(model.channelNode(*bassTrack));
    mixer.strips[0]["fader"] = 0.25;
    model.requestDeleteChannelTrack(ref, lead);
    check(model.getTrack(*sequence, lead) != nullptr, "Deleted at the update");
    model.serviceChannelRequests();
    std::string error;
    check(!model.consumeChannelError(error), "Deleted: " + error);
    check(model.getTrack(*sequence, lead) == nullptr && synths() == 1 && mixer.strips.size() == 1, "Track, node and strip gone");
    check(sourceOn(0) == bassSynth && sourceOn(1) == nullptr, "The next track's source moved up one strip");
    check(model.endTimelineEdit(*sequence), "Delete: one timeline step");
    check(model.undoTimelineEdit(*sequence), "Undo the delete");
    leadTrack = model.getTrack(*sequence, lead);
    check(leadTrack != nullptr && model.channelNode(*leadTrack) != nullptr, "Undo: the track plays its node again");
    check(mixer.strips.size() == 2 && mixer.strips[0].value("fader", 0.0) == 0.25 && mixer.strips[0].value("name", "") == "Lead",
          "Undo: the strip is back in its place with its settings");
    check(leadTrack != nullptr && sourceOn(0) == model.channelNode(*leadTrack) && sourceOn(1) == bassSynth,
          "Undo: each source on its own strip again");
    check(model.redoTimelineEdit(*sequence), "Redo the delete");
    check(model.getTrack(*sequence, lead) == nullptr && synths() == 1 && mixer.strips.size() == 1 && sourceOn(0) == bassSynth,
          "Redo: deleted again");
    check(model.undoTimelineEdit(*sequence) && model.getTrack(*sequence, lead) != nullptr && mixer.strips.size() == 2, "Back for the next checks");
    (void)leadSynth;

    // ---- Duplicate: a new node on a new strip; the copy's automation on it.
    bassTrack = model.getTrack(*sequence, bass);
    bassSynth = static_cast<KeySynth*>(model.channelNode(*bassTrack));
    const auto cutoff = model.addBinding(*sequence, bass, bassSynth->getOceanodeParameter(static_cast<KeySynth*>(bassSynth)->cutoff));
    model.endTimelineEdit(*sequence);
    model.requestDuplicateChannelTrack(ref, bass);
    model.serviceChannelRequests();
    check(!model.consumeChannelError(error), "Duplicated: " + error);
    check(model.consumeCreatedChannel(created) && !created.trackId.empty(), "The copy is reported, to be selected");
    const std::string copyId = created.trackId;
    const auto* copy = model.getTrack(*sequence, copyId);
    auto* copySynth = copy == nullptr ? nullptr : dynamic_cast<KeySynth*>(model.channelNode(*copy));
    check(copy != nullptr && copy->isChannelTrack() && copySynth != nullptr && copySynth != bassSynth, "The copy plays a node of its own");
    check(mixer.strips.size() == 3 && sourceOn(2) == copySynth, "...on a new strip");
    bool pointed = copy != nullptr;
    if(copy != nullptr)
        for(const auto& binding : copy->bindings) {
            auto* parameter = owner->findTimelineParameter(binding.parameterPath);
            pointed = pointed && parameter != nullptr && parameter->getNodeModel() == copySynth;
        }
    check(pointed, "Its automation points at its own node");
    const auto* original = model.getTrack(*sequence, bass);
    bool kept = original != nullptr;
    if(original != nullptr) for(const auto& binding : original->bindings) {
        auto* parameter = owner->findTimelineParameter(binding.parameterPath);
        kept = kept && parameter != nullptr && parameter->getNodeModel() == bassSynth;
    }
    check(kept && !cutoff.empty(), "The original's automation stays on its node");
    check(model.endTimelineEdit(*sequence), "Duplicate: one timeline step");
    check(model.undoTimelineEdit(*sequence), "Undo the duplicate");
    check(model.getTrack(*sequence, copyId) == nullptr && synths() == 2 && mixer.strips.size() == 2 && sourceOn(2) == nullptr,
          "Undo: the copy's track, node and strip are gone");
    check(model.redoTimelineEdit(*sequence) && model.getTrack(*sequence, copyId) != nullptr && synths() == 3 &&
          mixer.strips.size() == 3, "Redo: the copy again");

    // ---- The patch moved on: only the timeline steps.
    owner->beginCanvasEdit();
    owner->createNodeFromName("Key Synth");
    owner->endCanvasEdit();
    const int before = synths();
    check(model.undoTimelineEdit(*sequence), "Undo with a later canvas edit");
    check(model.getTrack(*sequence, copyId) == nullptr && synths() == before && mixer.strips.size() == 3,
          "The later canvas edit stays, and so do the copy's node and strip");

    // ---- Promote / release, and a node patched by hand as a channel.
    {
        owner->beginCanvasEdit();
        auto* handNode = owner->createNodeFromName("Key Synth");
        auto& hand = static_cast<KeySynth&>(handNode->getNodeModel());
        const int strip = (int)mixer.strips.size();
        mixer.strips.push_back({{"name", "Hand"}});
        owner->createConnection(hand.getOceanodeParameter(hand.out), mixer.input(strip));
        owner->endCanvasEdit();
        ofxOceanodeTimelineInstrument instrument;
        hand.getTimelineInstrument(instrument);
        const auto plain = model.createInstrumentTrack(*sequence, "Plain", instrument, 0.0, 4.0);
        check(!model.getTrack(*sequence, plain)->isChannelTrack(), "A plain instrument track");
        std::string why;
        check(model.setChannelTrack(*sequence, plain, true, why) && model.getTrack(*sequence, plain)->isChannelTrack() &&
              model.channelNode(*model.getTrack(*sequence, plain)) == &hand, "Promoted: a channel track of its synth " + why);
        check(model.setChannelTrack(*sequence, plain, false, why) && !model.getTrack(*sequence, plain)->isChannelTrack(), "Released");
        check(model.canAdoptChannel(hand), "A node reaching a strip can be adopted");
        const auto adopted = model.adoptChannel(ref, hand, why);
        check(!adopted.empty() && model.getTrack(*sequence, adopted)->isChannelTrack(), "Added to the timeline as a channel " + why);
        // The Track graph's pad settings are saved with the track.
        if(auto* t = model.getTrack(*sequence, adopted)) { t->foldedPads = {"Key_Synth_9"}; t->padControls["Key_Synth_9"] = {"Cutoff"}; }
        const auto json = model.toJson();
        model.clear();
        model.fromJson(json);
        sequence = model.timelineFor(model.timelinesOfCanvas("").front());
        const auto* back = model.getTrack(*sequence, adopted);
        check(back != nullptr && back->foldedPads.size() == 1 && back->padControls.count("Key_Synth_9") == 1 &&
              back->padControls.at("Key_Synth_9") == std::vector<std::string>{"Cutoff"}, "Folded pads and chosen controls saved");
    }

    ofxOceanodeTimelineAudioGraph::setProvider(nullptr);
    if(failures > 0) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << "Channel undo passed: make, delete (strips shift and come back), duplicate, a patch that moved on.\n";
    return 0;
}
'''

if __name__ == '__main__':
    sources = [str(p) for p in (native.ADDON / 'src').rglob('*.cpp')]
    sources += ['src/Managers/ofxOceanodeScheduling.cpp', 'src/Controls/ofxOceanodeBaseController.cpp']
    includes = [native.ADDON / 'src', *sorted({p.parent for p in (native.ADDON / 'src').rglob('*.h')})]
    native.fixture.main(extra_sources=sources, extra_includes=includes)
