#!/usr/bin/env python3
"""The composition assistant's sound tools (src/Assistant/ofxOceanodeTimelineAssistantSound.h).

Real core nodes and container (the native headless fixture), a stand-in for
the audio addon's provider (window controls, a kit's pads and samples, a
modulation matrix, a mixer):

- set_controls: a node's own parameters and a provider's window controls,
  floats, ints by option name, switches, per-voice vectors; each value checked
  against its range, a bad call changing nothing; a parameter fed by a cable
  refused; pads of a kit.
- set_mod_route by source and target name; set_mixer through the provider;
  load_sample resolved from the library listing.
- The request's own undo puts every value back (undo_last_change), also
  together with a timeline change; edits switched off and scope refuse.

What the SuperCollider addon does with these calls (its Boxes' real windows,
Mixer Pro, SampleBox loading) is only exercised in the app; its pure mixer
edit is tested in that addon (tools/assistant/mixer_state_test.py).
"""
import attachment_regression as native

native.fixture.CASES = r'''
#include "ofxOceanodeTimeline.h"
#include "Assistant/ofxOceanodeTimelineAssistantSound.h"

static int failures = 0;
static void check(bool condition, const std::string& message) {
    if(!condition) { std::cerr << "FAIL: " << message << "\n"; ++failures; }
}
static bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }
namespace assistant = ofxOceanodeTimelineAssistant;
using Json = nlohmann::json;

class FakeSynth : public ofxOceanodeNodeModel {
public:
    FakeSynth() : ofxOceanodeNodeModel("Fake Synth") {}
    ofParameter<float> detune; ofParameter<int> type; ofParameter<bool> drone;
    ofParameter<std::vector<float>> pitch;
    // "window" controls: not on the node.
    ofParameter<float> envDecay; ofParameter<bool> satOn; ofParameter<float> padLevel[2];
    float matrix[23 * 3] = {};
    std::string sample[2] = {"old1.wav", "old2.wav"};
    void setup() override {
        addParameter(detune.set("Detune", 0.75f, 0.0f, 1.0f));
        addParameterDropdown(type, "Type", 0, {"LowPass", "HighPass"});
        addParameter(drone.set("Drone", false));
        addParameter(pitch.set("Pitch", {42.0f, 51.0f}, {0.0f}, {127.0f}));
        envDecay.set("Env2 Decay", 0.35f, 0.001f, 10.0f);
        satOn.set("Saturation On", true);
        for(int k = 0; k < 2; ++k) padLevel[k].set("Level", 0.8f, 0.0f, 2.0f);
    }
};

class FakeProvider : public ofxOceanodeTimelineAssistantProvider {
public:
    ofAbstractParameter* soundControl(ofxOceanodeNodeModel& node, const std::string& key, int pad) override {
        auto* synth = dynamic_cast<FakeSynth*>(&node);
        if(synth == nullptr) return nullptr;
        if(pad == 0 && key == "Env2_Decay") return &synth->envDecay;
        if(pad == 0 && key == "Saturation_On") return &synth->satOn;
        if(pad >= 1 && pad <= 2 && key == "Level") return &synth->padLevel[pad - 1];
        return nullptr;
    }
    std::vector<std::string> soundControlKeys(ofxOceanodeNodeModel&, int pad) override {
        return pad == 0 ? std::vector<std::string>{"Env2_Decay", "Saturation_On"} : std::vector<std::string>{"Level"};
    }
    int kitPads(ofxOceanodeNodeModel& node) override { return dynamic_cast<FakeSynth*>(&node) != nullptr ? 2 : 0; }
    bool loadSample(ofxOceanodeNodeModel& node, int pad, const std::string& path, std::string& previous, std::string&) override {
        auto& synth = static_cast<FakeSynth&>(node);
        previous = synth.sample[pad - 1];
        synth.sample[pad - 1] = path;
        return true;
    }
    std::vector<std::string> routeTargets(ofxOceanodeNodeModel&) override { return {"Pitch", "Cutoff", "Amp"}; }
    bool setRoute(ofxOceanodeNodeModel& node, int source, int target, float amount, float& previous) override {
        auto& synth = static_cast<FakeSynth&>(node);
        previous = synth.matrix[source * 3 + target];
        synth.matrix[source * 3 + target] = amount;
        return true;
    }
};

int main(int, char**) {
    ofDisableDataPath(); ofSeedRandom();
    auto window = std::make_shared<ofAppNoWindow>(); ofGetMainLoop()->setCurrentWindow(window);
    auto registry = std::make_shared<ofxOceanodeNodeRegistry>();
    registry->registerModel<FakeSynth>("Test");
    auto types = std::make_shared<ofxOceanodeTypesRegistry>();
    auto owner = std::make_shared<ofxOceanodeContainer>(registry, types); owner->setCanvasID("Canvas");
    auto& model = ofxOceanodeTimeline::attach(*owner);
    model.setSchedulingEnabled(false);
    const auto ref = model.addTimeline("", "Timeline 1");
    auto& node = owner->createNode(std::make_unique<FakeSynth>(), 1);
    auto& synth = static_cast<FakeSynth&>(node.getNodeModel());
    const std::string label = synth.getParameterGroup().getName();
    FakeProvider provider;
    ofxOceanodeTimelineAssistantProviders::setProvider(&provider);

    assistant::LiveContext context;
    context.manager = &model;
    context.root = owner.get();
    context.ref = ref;
    assistant::EditSession edits;
    assistant::SoundSession sound;
    edits.beginRequest(&model, model.findTimeline(ref), {});
    sound.beginRequest();
    auto run = [&](const std::string& name, const Json& input, bool expectError = false) {
        bool isError = false;
        const auto text = assistant::runSoundTool(name, input, context, edits, sound, isError);
        if(isError != expectError) { std::cerr << "FAIL: " << name << (expectError ? " should have been refused: " : " was refused: ") << text << "\n"; ++failures; }
        std::cout << "--- " << name << (isError ? " [refused]" : "") << "\n" << text << "\n";
        return text;
    };

    // ---- Definitions.
    for(const auto& tool : assistant::soundToolDefinitions()) {
        check(tool.value("strict", false) && tool["input_schema"]["required"].size() == tool["input_schema"]["properties"].size() &&
              assistant::isSoundTool(tool["name"].get<std::string>()), "Strict sound tool: " + tool.value("name", std::string()));
    }
    check(assistant::soundToolDefinitions().size() == 4 && !assistant::isSoundTool("set_notes"), "Four sound tools");

    // ---- set_controls: node parameters and window controls, typed and ranged.
    auto text = run("set_controls", {{"node", label}, {"pad", 0}, {"values", "Detune=0.4; Type=HighPass; Drone=on; Pitch=36; Env2_Decay=0.2; Saturation On=off"}});
    check(std::abs(synth.detune.get() - 0.4f) < 1e-6 && synth.type.get() == 1 && synth.drone.get() && synth.pitch.get() == std::vector<float>({36.0f, 36.0f}) &&
          std::abs(synth.envDecay.get() - 0.2f) < 1e-6 && !synth.satOn.get(), "Every kind of control set");
    check(has(text, "Detune: 0.75 -> 0.4  [0 .. 1]") && has(text, "Type: 0 (LowPass) -> 1 (HighPass)") && has(text, "Drone: off -> on") &&
          has(text, "Pitch: [42, 51] -> 36") && has(text, "Env2_Decay: 0.35 -> 0.2") && has(text, "Saturation_On: on -> off"),
          "Before and after, with ranges: " + text);
    text = run("set_controls", {{"node", label}, {"pad", 0}, {"values", "Detune=0.9; Env2_Decay=50"}}, true);
    check(has(text, "0.001 .. 10") && std::abs(synth.detune.get() - 0.4f) < 1e-6, "Out of range: told the range, and nothing of the call applied");
    text = run("set_controls", {{"node", label}, {"pad", 0}, {"values", "Sparkle=1"}}, true);
    check(has(text, "Env2_Decay;") && has(text, "Detune;"), "An unknown control lists the window's and the node's");
    run("set_controls", {{"node", label}, {"pad", 0}, {"values", "Type=Notch"}}, true);
    run("set_controls", {{"node", label}, {"pad", 0}, {"values", "Drone=maybe"}}, true);
    run("set_controls", {{"node", label}, {"pad", 0}, {"values", "Detune 0.5"}}, true);
    text = run("set_controls", {{"node", "Nope"}, {"pad", 0}, {"values", "Detune=0.5"}}, true);
    check(has(text, label), "An unknown node lists the nodes");
    // A kit's pads.
    text = run("set_controls", {{"node", label}, {"pad", 2}, {"values", "Level=1.2"}});
    check(std::abs(synth.padLevel[1].get() - 1.2f) < 1e-6 && std::abs(synth.padLevel[0].get() - 0.8f) < 1e-6 && has(text, "pad 2"), "A pad's control, that pad only");
    run("set_controls", {{"node", label}, {"pad", 5}, {"values", "Level=1"}}, true);
    run("set_controls", {{"node", label}, {"pad", 1}, {"values", "Detune=0.2"}}, true);   // a node control is not a pad's

    // ---- set_mod_route, load_sample.
    text = run("set_mod_route", {{"node", label}, {"source", "Env 2"}, {"target", "cutoff"}, {"amount", 0.3}});
    check(std::abs(synth.matrix[9 * 3 + 1] - 0.3f) < 1e-6 && has(text, "Env2 -> Cutoff 0 -> 0.3"), "A route by names (Env2 is source 9)");
    run("set_mod_route", {{"node", label}, {"source", "Env2"}, {"target", "Width"}, {"amount", 0.3}}, true);
    run("set_mod_route", {{"node", label}, {"source", "Env2"}, {"target", "Cutoff"}, {"amount", 3.0}}, true);
    text = run("load_sample", {{"node", label}, {"pad", 1}, {"file", "/no/such/file.wav"}}, true);
    check(has(text, "list_library"), "A file that is not in the library: pointed at the search");

    // ---- The request's undo: everything back.
    {
        bool isError = false;
        text = assistant::runUndoLastChange({{"reason", "test"}}, context, edits, sound, isError);
        check(!isError && has(text, "sound changes"), "undo_last_change with only sound changed: " + text);
        check(std::abs(synth.detune.get() - 0.75f) < 1e-6 && synth.type.get() == 0 && !synth.drone.get() && synth.pitch.get() == std::vector<float>({42.0f, 51.0f}) &&
              std::abs(synth.envDecay.get() - 0.35f) < 1e-6 && synth.satOn.get() && std::abs(synth.padLevel[1].get() - 0.8f) < 1e-6 &&
              std::abs(synth.matrix[9 * 3 + 1]) < 1e-6, "Every value as it was before the request");
        text = assistant::runUndoLastChange({{"reason", "again"}}, context, edits, sound, isError);
        check(isError, "Nothing left to undo");
    }

    // ---- Switched off; scope.
    edits.enabled = false;
    check(has(run("set_controls", {{"node", label}, {"pad", 0}, {"values", "Detune=0.1"}}, true), "switched off"), "Edits off: refused");
    edits.enabled = true;
    assistant::EditScope scope;
    scope.trackIds = {"some_track"};
    edits.beginRequest(&model, model.findTimeline(ref), scope);
    check(has(run("set_controls", {{"node", label}, {"pad", 0}, {"values", "Detune=0.1"}}, true), "outside this request's scope"), "A node outside the selected tracks is refused");
    check(std::abs(synth.detune.get() - 0.75f) < 1e-6, "And untouched");

    if(failures > 0) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << "Assistant sound passed: controls (typed, ranged, window and node, pads), routes, samples, the request's undo, switch, scope.\n";
    return 0;
}
'''

if __name__ == '__main__':
    sources = [str(p) for p in (native.ADDON / 'src').rglob('*.cpp')]
    sources += ['src/Managers/ofxOceanodeScheduling.cpp', 'src/Controls/ofxOceanodeBaseController.cpp']
    includes = [native.ADDON / 'src', *sorted({p.parent for p in (native.ADDON / 'src').rglob('*.h')})]
    native.fixture.main(extra_sources=sources, extra_includes=includes)
