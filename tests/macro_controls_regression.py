#!/usr/bin/env python3
"""Macro controls of a channel track's graph (docs/daw-channels-plan.md).

Real nodes, routers, macros and the core's encapsulation (native headless
fixture), with a fake audio-graph provider: a synth and an effect loose
beside a mixer, as tracks were made before they had macros.

- "Add to macro controls" wraps the loose graph into a macro first (the
  track follows its node in), then makes a router of the parameter's type
  with its name, range and value, cabled to it; its automation moves to the
  new pin.
- A name already taken gets the node's in front.
- The pin drives the parameter.
- Rename: the automation follows.
- Remove: the parameter keeps its value and takes its automation back.
- "Save track graph as macro" writes a library macro whose routers are the
  controls.
"""
import attachment_regression as native
# The core's encapsulation, spliced in by the encapsulation test (imported
# first: it sets its own cases, replaced below).
import encapsulate_timeline_regression  # noqa: F401

native.fixture.CASES = r'''
#include "ofxOceanodeTimeline.h"
#include "Nodes/ofxOceanodeNodeMacro.h"
#include <filesystem>
#include <fstream>
class KeySynth : public ofxOceanodeNodeModel {
public:
    KeySynth() : ofxOceanodeNodeModel("Key Synth") {}
    ofParameter<std::vector<float>> pitch, gate, velocity;
    ofParameter<float> cutoff, out;
    ofParameter<bool> sub;
    void setup() override {
        addParameter(pitch.set("Pitch", {60}, {0}, {127}));
        addParameter(gate.set("Gate", {0}, {0}, {1}));
        addParameter(velocity.set("Velocity", {1}, {0}, {1}));
        addParameter(cutoff.set("Cutoff", 3.0f, 0.0f, 10.0f));
        addParameter(sub.set("Sub", false));
        addOutputParameter(out.set("Out", 0.0f, 0.0f, 1.0f));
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
class Effect : public ofxOceanodeNodeModel {
public:
    Effect() : ofxOceanodeNodeModel("Effect") {}
    ofParameter<float> in, cutoff, mix, out;
    void setup() override {
        addParameter(in.set("In", 0.0f, 0.0f, 1.0f));
        addParameter(cutoff.set("Cutoff", 0.5f, 0.0f, 1.0f));
        addParameter(mix.set("Mix", 0.25f, 0.0f, 1.0f));
        addOutputParameter(out.set("Out", 0.0f, 0.0f, 1.0f));
    }
};
// What a provider makes beside a wrapped instrument to feed it its notes (a Timeline Piano Roll, in the app).
class NotesNode : public ofxOceanodeNodeModel {
public:
    NotesNode() : ofxOceanodeNodeModel("Notes Node") {}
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
class Mixer : public ofxOceanodeNodeModel {
public:
    Mixer() : ofxOceanodeNodeModel("Mixer") {}
    ofParameter<float> in;
    void setup() override { addParameter(in.set("In", 0.0f, 0.0f, 1.0f)); }
};

// The synth and the effect after it, in its canvas; the mixer wherever it is.
struct FakeProvider : ofxOceanodeTimelineAudioGraphProvider {
    ofxOceanodeContainer* root = nullptr;
    std::vector<ofxOceanodeTimelineAudioModel> audioModels(ofxOceanodeContainer&) override { return {}; }
    ofxOceanodeNodeModel* createChannel(ofxOceanodeContainer& canvas, const std::string& model, const std::string&,
                                        const ofColor&, int, std::string& error) override {
        canvas.beginCanvasEdit();
        auto* synth = canvas.createNodeFromName(model);
        auto* effect = canvas.createNodeFromName("Effect");
        auto* mixer = canvas.createNodeFromName("Mixer");
        canvas.createConnection(synth->getNodeModel().getOceanodeParameter(static_cast<KeySynth&>(synth->getNodeModel()).out),
                                effect->getNodeModel().getOceanodeParameter(static_cast<Effect&>(effect->getNodeModel()).in));
        canvas.createConnection(effect->getNodeModel().getOceanodeParameter(static_cast<Effect&>(effect->getNodeModel()).out),
                                mixer->getNodeModel().getOceanodeParameter(static_cast<Mixer&>(mixer->getNodeModel()).in));
        canvas.endCanvasEdit();
        if(synth == nullptr) { error = "Unknown."; return nullptr; }
        return &synth->getNodeModel();
    }
    bool setChannelStrip(ofxOceanodeNodeModel&, const std::string&, const ofColor&) override { return true; }
    std::vector<ofxOceanodeNodeModel*> channelChain(ofxOceanodeNodeModel& source) override {
        std::vector<ofxOceanodeNodeModel*> chain{&source};
        if(auto* host = source.getHostContainer())
            for(auto* node : host->getAllModules())
                if(dynamic_cast<Effect*>(&node->getNodeModel())) chain.push_back(&node->getNodeModel());
        return chain;
    }
    ofxOceanodeNodeModel* feedNotesThroughNode(ofxOceanodeNodeModel& instrument, std::string& error) override {
        auto* graph = instrument.getHostContainer();
        ofxOceanodeNodeMacro* macro = nullptr;
        for(auto* node : root->getAllModules())
            if(auto* candidate = dynamic_cast<ofxOceanodeNodeMacro*>(&node->getNodeModel()); candidate != nullptr && candidate->getContainer().get() == graph) macro = candidate;
        if(macro == nullptr) { error = "its instrument is not in a macro of its own."; return nullptr; }
        root->beginCanvasEdit();
        auto* notes = root->createNodeFromName("Notes Node");
        root->endCanvasEdit();
        return notes == nullptr ? nullptr : &notes->getNodeModel();
    }
    ofxOceanodeNodeModel* channelMixer(ofxOceanodeNodeModel&) override {
        for(auto* node : root->getAllModules())
            if(dynamic_cast<Mixer*>(&node->getNodeModel())) return &node->getNodeModel();
        return nullptr;
    }
};

static int failures = 0;
static void check(bool condition, const std::string& message) {
    if(!condition) { std::cerr << "FAIL: " << message << "\n"; ++failures; }
}

int main(int, char**) {
    ofDisableDataPath(); ofSeedRandom();
    // Encapsulation copies through a clipboard folder, and saving writes a
    // library macro: both under a scratch folder.
    const auto workFolder = std::filesystem::temp_directory_path() / "oceanode-macro-controls";
    std::filesystem::remove_all(workFolder);
    std::filesystem::create_directories(workFolder);
    std::filesystem::current_path(workFolder);
    auto window = std::make_shared<ofAppNoWindow>(); ofGetMainLoop()->setCurrentWindow(window);
    auto registry = std::make_shared<ofxOceanodeNodeRegistry>();
    registry->registerModel<KeySynth>("Test");
    registry->registerModel<Effect>("Test");
    registry->registerModel<Mixer>("Test");
    registry->registerModel<NotesNode>("Test");
    registry->registerModel<ofxOceanodeNodeMacro>("Macro");
    registry->registerModel<router<float>>("Router", "f", 0.f, 0.f, 1.f);
    registry->registerModel<router<bool>>("Router", "b", false);
    registry->registerModel<router<std::vector<float>>>("Router", "v_f", 0.f, 0.f, 1.f);
    auto types = std::make_shared<ofxOceanodeTypesRegistry>();
    types->registerType<float>("f");
    types->registerType<bool>("b");
    types->registerType<std::vector<float>>("v_f");
    // (Pins are made through the shared registry, routers through the canvas's.)
    ofxOceanodeTypesRegistry::getInstance()->registerType<float>("f");
    ofxOceanodeTypesRegistry::getInstance()->registerType<bool>("b");
    ofxOceanodeTypesRegistry::getInstance()->registerType<std::vector<float>>("v_f");
    auto owner = std::make_shared<ofxOceanodeContainer>(registry, types); owner->setCanvasID("Canvas");
    auto& model = ofxOceanodeTimeline::attach(*owner);
    const auto ref = model.addTimeline("", "Timeline 1");
    model.setEditTarget(ref);
    model.setSchedulingEnabled(false);
    FakeProvider provider;
    provider.root = owner.get();
    ofxOceanodeTimelineAudioGraph::setProvider(&provider);
    auto* sequence = model.timelineFor(ref);

    model.requestChannel(ref, "Key Synth", "Lead", ofColor(200, 50, 50), 0.0);
    model.serviceChannelRequests();
    ofxOceanodeTimelineManager::CreatedChannel created;
    check(model.consumeCreatedChannel(created) && created.error.empty(), "Channel made");
    model.endTimelineEdit(*sequence);
    const std::string trackId = created.trackId;
    auto track = [&]() { return model.getTrack(*sequence, trackId); };
    auto* synth = dynamic_cast<KeySynth*>(model.channelNode(*track()));
    check(synth != nullptr, "The track's synth");
    if(synth == nullptr) return 1;
    check(model.trackMacro(*track()) == nullptr, "Loose beside its mixer: no macro of its own yet");
    // Automation on Cutoff, to follow it.
    const auto cutoffBinding = model.addBinding(*sequence, trackId, synth->getOceanodeParameter(synth->cutoff));
    synth->cutoff = 7.5f;
    auto bindingPath = [&](const std::string& id) {
        for(const auto& binding : track()->bindings) if(binding.id == id) return binding.parameterPath;
        return std::string();
    };
    const std::string loosePath = bindingPath(cutoffBinding);
    check(loosePath == "Key_Synth_1/Cutoff", "Bound to the loose synth: " + loosePath);

    // ---- Wrap on its own (an adopted track given the shape of one made here): the graph into a macro, and the notes
    // through a node beside it, with the track's note targets moved there. One undo puts it all back.
    {
        auto gatePath = [&]() {
            for(const auto& binding : track()->bindings)
                if(!track()->noteGroups.empty() && binding.id == track()->noteGroups.front().gateBindingId) return binding.parameterPath;
            return std::string();
        };
        const std::string looseGate = gatePath();
        check(looseGate == "Key_Synth_1/Gate", "The timeline plays the loose synth directly: " + looseGate);
        model.requestWrapTrack(ref, trackId);
        model.serviceChannelRequests();
        std::string wrapError;
        while(model.consumeChannelError(wrapError)) check(false, "No error: " + wrapError);
        auto* wrapped = model.trackMacro(*track());
        check(wrapped != nullptr, "Wrap: the graph is in a macro of its own");
        auto* moved = dynamic_cast<KeySynth*>(model.channelNode(*track()));
        check(wrapped != nullptr && moved != nullptr && moved->getHostContainer() == wrapped->getContainer().get(), "The track follows its synth into it");
        check(gatePath() == "Notes_Node_1/Gate", "Its notes go to the node beside the macro now: " + gatePath());
        check(bindingPath(cutoffBinding) != loosePath && !bindingPath(cutoffBinding).empty(), "Its automation followed the synth into the macro: " + bindingPath(cutoffBinding));
        model.requestWrapTrack(ref, trackId);   // again: nothing left to do
        model.serviceChannelRequests();
        while(model.consumeChannelError(wrapError)) check(false, "No error the second time: " + wrapError);
        check(gatePath() == "Notes_Node_1/Gate" && model.trackMacro(*track()) == wrapped, "Wrapping again changes nothing");
        model.endTimelineEdit(*sequence);
        check(model.undoTimelineEdit(*sequence), "Undo the wrap");
        check(model.trackMacro(*track()) == nullptr && gatePath() == looseGate && bindingPath(cutoffBinding) == loosePath && model.channelNode(*track()) != nullptr,
              "Undo: loose again, notes and automation on the synth: " + gatePath() + ", " + bindingPath(cutoffBinding));
        synth = dynamic_cast<KeySynth*>(model.channelNode(*track()));
        if(synth == nullptr) return 1;
    }

    // ---- Add: wraps, then the control.
    model.requestMacroControl(ref, trackId, synth->getOceanodeParameter(synth->cutoff));
    check(model.trackMacro(*track()) == nullptr, "Waits for the update");
    model.serviceChannelRequests();
    std::string error;
    while(model.consumeChannelError(error)) check(false, "No error: " + error);
    auto* macro = model.trackMacro(*track());
    check(macro != nullptr, "The graph is in a macro of its own now");
    if(macro == nullptr) return 1;
    auto* inner = dynamic_cast<KeySynth*>(model.channelNode(*track()));
    check(inner != nullptr && inner->getHostContainer() == macro->getContainer().get(), "The track follows its synth into it");
    check(inner != nullptr && std::abs(inner->cutoff.get() - 7.5f) < 1e-5f, "...with its value");
    auto controls = model.macroControls(*macro);
    check(controls.size() == 1, "One macro control");
    if(controls.size() != 1 || inner == nullptr) return 1;
    auto* pin = controls[0].pin;
    check(pin->getName() == "Cutoff", "Named after the parameter: " + pin->getName());
    check(controls[0].drives.size() == 1 && controls[0].drives[0] == &inner->getOceanodeParameter(inner->cutoff), "It drives Cutoff");
    auto& pinValue = pin->cast<float>().getParameter();
    check(std::abs(pinValue.get() - 7.5f) < 1e-5f && pinValue.getMin() == 0.0f && pinValue.getMax() == 10.0f,
          "Its value and range: " + ofToString(pinValue.get()) + " " + ofToString(pinValue.getMin()) + ".." + ofToString(pinValue.getMax()));
    const std::string pinPath = owner->getTimelineParameterPath(*pin);
    check(bindingPath(cutoffBinding) == pinPath, "The automation moved to the pin: " + bindingPath(cutoffBinding));
    check(model.endTimelineEdit(*sequence), "The move is a timeline step");
    // One undo: the control and the wrap; the automation back on the loose synth.
    check(model.undoTimelineEdit(*sequence), "Undo the macro control");
    check(model.trackMacro(*track()) == nullptr && bindingPath(cutoffBinding) == loosePath && model.channelNode(*track()) != nullptr,
          "Undo: no macro, the track and its automation on the loose synth: " + bindingPath(cutoffBinding));
    check(model.redoTimelineEdit(*sequence), "Redo it");
    macro = model.trackMacro(*track());
    check(macro != nullptr, "Redo: wrapped again");
    if(macro == nullptr) return 1;
    inner = dynamic_cast<KeySynth*>(model.channelNode(*track()));
    controls = model.macroControls(*macro);
    check(controls.size() == 1 && inner != nullptr && bindingPath(cutoffBinding) == owner->getTimelineParameterPath(*controls[0].pin),
          "Redo: the control and its automation again: " + ofToString(controls.size()) + " controls, inner " + ofToString(inner != nullptr) +
          ", binding " + bindingPath(cutoffBinding) + (controls.empty() ? std::string() : ", pin " + owner->getTimelineParameterPath(*controls[0].pin)));
    if(controls.size() != 1 || inner == nullptr) return 1;
    pin = controls[0].pin;
    pin->cast<float>().getParameter() = 2.0f;
    check(std::abs(inner->cutoff.get() - 2.0f) < 1e-5f, "The pin drives the parameter");
    check(inner->getOceanodeParameter(inner->cutoff).hasInConnection(), "Cabled from its router");

    // ---- A second one, its name taken: the node's name in front. A switch too.
    auto* effect = [&]() -> Effect* {
        for(auto* node : macro->getContainer()->getAllModules())
            if(auto* e = dynamic_cast<Effect*>(&node->getNodeModel())) return e;
        return nullptr;
    }();
    check(effect != nullptr, "The effect went in too");
    if(effect == nullptr) return 1;
    model.requestMacroControl(ref, trackId, effect->getOceanodeParameter(effect->cutoff));
    model.requestMacroControl(ref, trackId, inner->getOceanodeParameter(inner->sub));
    // Already cabled: refused.
    model.requestMacroControl(ref, trackId, inner->getOceanodeParameter(inner->cutoff));
    model.serviceChannelRequests();
    check(model.consumeChannelError(error) && error.find("cable") != std::string::npos, "A cabled parameter is refused: " + error);
    check(!model.consumeChannelError(error), "Only that one: " + error);
    controls = model.macroControls(*macro);
    std::set<std::string> names;
    for(const auto& control : controls) names.insert(control.pin->getName());
    check(controls.size() == 3 && names.count("Effect Cutoff") == 1 && names.count("Sub") == 1,
          "Three controls, the taken name with the node's in front: " + ofJoinString(std::vector<std::string>(names.begin(), names.end()), ", "));
    check(model.reservedControlName("Gate") && model.reservedControlName("N Chan") && model.reservedControlName("pitch[]") &&
          !model.reservedControlName("Cutoff"), "Reserved names");

    // ---- Rename: the automation follows.
    model.requestRenameMacroControl(*pin, "Gate");
    model.serviceChannelRequests();
    check(model.consumeChannelError(error), "A reserved name is refused");
    model.requestRenameMacroControl(*pin, "Brightness");
    model.serviceChannelRequests();
    check(!model.consumeChannelError(error), "Renamed: " + error);
    ofxOceanodeAbstractParameter* renamed = nullptr;
    for(const auto& control : model.macroControls(*macro)) if(control.pin->getName() == "Brightness") renamed = control.pin;
    check(renamed != nullptr, "Its pin has the new name");
    check(renamed != nullptr && bindingPath(cutoffBinding) == owner->getTimelineParameterPath(*renamed),
          "The automation follows the rename: " + bindingPath(cutoffBinding));
    check(model.endTimelineEdit(*sequence), "The rename is a timeline step");
    // One undo: the old name and the automation on it; redo: the new again.
    auto named = [&](const std::string& name) -> ofxOceanodeAbstractParameter* {
        for(const auto& control : model.macroControls(*macro)) if(control.pin->getName() == name) return control.pin;
        return nullptr;
    };
    check(model.undoTimelineEdit(*sequence) && named("Cutoff") != nullptr && named("Brightness") == nullptr &&
          bindingPath(cutoffBinding) == owner->getTimelineParameterPath(*named("Cutoff")), "Undo the rename: name and automation back");
    check(model.redoTimelineEdit(*sequence) && named("Brightness") != nullptr &&
          bindingPath(cutoffBinding) == owner->getTimelineParameterPath(*named("Brightness")), "Redo it");
    renamed = named("Brightness");

    // ---- Save as a library macro: its routers are the controls.
    model.requestSaveTrackMacro(ref, trackId, "Lead Macro", false);
    model.serviceChannelRequests();
    check(!model.consumeChannelError(error), "Saved: " + error);
    const std::string saved = ofxOceanodeTimelineManager::trackMacroLibraryPath("Lead Macro");
    check(std::filesystem::exists(saved + "/modules.json"), "A library macro at " + saved);
    std::set<std::string> savedNames;
    if(std::filesystem::exists(saved))
        for(const auto& file : std::filesystem::directory_iterator(saved)) {
            const std::string stem = file.path().stem().string();
            if(stem.rfind("Router_", 0) != 0 || file.path().extension() != ".json") continue;
            const ofJson json = ofLoadJson(file.path().string());
            if(json.contains("Name") && json["Name"].is_string()) savedNames.insert(json["Name"].get<std::string>());
        }
    check(savedNames.count("Brightness") == 1 && savedNames.count("Effect Cutoff") == 1 && savedNames.count("Sub") == 1,
          "Its routers are the controls: " + ofJoinString(std::vector<std::string>(savedNames.begin(), savedNames.end()), ", "));
    model.requestSaveTrackMacro(ref, trackId, "Lead Macro", false);
    model.serviceChannelRequests();
    check(model.consumeChannelError(error) && error.find("already") != std::string::npos, "The same name again is refused");

    // ---- Remove: the parameter keeps its value and its automation.
    if(renamed != nullptr) {
        renamed->cast<float>().getParameter() = 4.25f;
        check(std::abs(inner->cutoff.get() - 4.25f) < 1e-5f, "After saving, the pin still drives Cutoff: " + ofToString(inner->cutoff.get()) +
              " router " + ofToString(static_cast<router<float>*>(model.macroControls(*macro)[0].router)->getValue().get()) +
              " node alive " + ofToString(model.channelNode(*track()) == inner));
        model.requestRemoveMacroControl(*renamed);
        model.serviceChannelRequests();
        check(!model.consumeChannelError(error), "Removed: " + error);
        check(model.macroControls(*macro).size() == 2, "Two controls left");
        check(!inner->getOceanodeParameter(inner->cutoff).hasInConnection(), "Its cable is gone");
        check(std::abs(inner->cutoff.get() - 4.25f) < 1e-5f, "Cutoff keeps its value: " + ofToString(inner->cutoff.get()));
        check(bindingPath(cutoffBinding) == owner->getTimelineParameterPath(inner->getOceanodeParameter(inner->cutoff)),
              "Cutoff takes its automation back: " + bindingPath(cutoffBinding));
        check(model.endTimelineEdit(*sequence), "The removal is a timeline step");
        check(model.undoTimelineEdit(*sequence), "Undo the removal");
        auto* back = named("Brightness");
        check(back != nullptr && model.macroControls(*macro).size() == 3 && bindingPath(cutoffBinding) == owner->getTimelineParameterPath(*back),
              "Undo: the control, its cable and its automation are back");
    }

    ofxOceanodeTimelineAudioGraph::setProvider(nullptr);
    if(failures > 0) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << "Macro controls passed: wrap on its own (notes through a node, one undo), wrap a loose graph, add (name, range, value, cable, automation), "
                 "taken and reserved names, rename, save as a library macro, remove.\n";
    return 0;
}
'''

if __name__ == '__main__':
    sources = [str(p) for p in (native.ADDON / 'src').rglob('*.cpp')]
    sources += ['src/Managers/ofxOceanodeScheduling.cpp', 'src/Controls/ofxOceanodeBaseController.cpp']
    includes = [native.ADDON / 'src', *sorted({p.parent for p in (native.ADDON / 'src').rglob('*.h')})]
    native.fixture.main(extra_sources=sources, extra_includes=includes)
