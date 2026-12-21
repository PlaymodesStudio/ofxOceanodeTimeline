#!/usr/bin/env python3
"""FX tracks (ofxOceanodeTimelineFxTracks.inl).

Real nodes and timeline (core's native headless fixture), a fake provider and
a fake mixer whose strips each have a mute gate parameter, and that records
the FX routes and strip roles it is given.

- A new FX track targets every channel track; its return node and dry strip
  are made in the root update (no patching); a track can be ticked out.
- Effects are added from a request: their node and strip made, a repeater's
  Go becomes a value of its blocks. Removed: node gone, weights dropped.
- Its clip comes with its Toggle lane; the pattern helper writes "the last N
  beats of every M bars". The saved track has no bindings.
- Played: the targets' strips are routed to its FX output; outside blocks the
  dry strip is open and the effects' strips closed; a block opens the effect
  it draws and closes the dry one; values take their block value (a ramp, in
  1/32 beat steps) and rest elsewhere; chance 0 keeps it dry; weight 0 leaves
  an effect out.
- Draws: a seed above 0 repeats the same draw after seeks, seed 0 draws anew;
  the weighted draws come out in proportion.
- Muted or stopped: dry. Deleted: routes back to the master.
- Scheduled: the gates go out the glide early, the values on the edge, the
  ramp's steps on their 1/32 beats.
- Saved and loaded with its rule, effects, values and clip draws.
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
// An effect node: a cutoff and a repeater's Go.
class FxNode : public ofxOceanodeNodeModel {
public:
    FxNode() : ofxOceanodeNodeModel("Fx Node") {}
    ofParameter<float> cutoff;
    ofParameter<bool> go;
    void setup() override {
        addParameter(cutoff.set("Cutoff", 1000, 20, 20000));
        addParameter(go.set("Go", false));
    }
};
// A filter: a cutoff only.
class FxFilter : public ofxOceanodeNodeModel {
public:
    FxFilter() : ofxOceanodeNodeModel("Fx Filter") {}
    ofParameter<float> cutoff;
    void setup() override { addParameter(cutoff.set("Cutoff", 1000, 20, 20000)); }
};
class Mixer : public ofxOceanodeNodeModel {
public:
    Mixer() : ofxOceanodeNodeModel("Mixer") {}
    std::array<ofParameter<float>, 16> gates;
    std::map<int, float> glides;
    std::map<int, std::vector<std::pair<int, int>>> routes;
    std::map<int, int> roles;
    void setup() override {
        for(int i = 0; i < 16; ++i) addParameter(gates[i].set("Mute Gate " + ofToString(i + 1), 0, 0, 1));
    }
};

struct FakeProvider : ofxOceanodeTimelineAudioGraphProvider {
    Mixer* mixer = nullptr;
    std::map<const ofxOceanodeNodeModel*, int> strips;
    int nextStrip = 0;
    int removed = 0;
    std::vector<ofxOceanodeTimelineAudioModel> audioModels(ofxOceanodeContainer&) override { return {}; }
    ofxOceanodeNodeModel* createChannel(ofxOceanodeContainer& canvas, const std::string& model, const std::string&,
                                        const ofColor&, int, std::string&) override {
        canvas.beginCanvasEdit();
        auto* node = canvas.createNodeFromName(model);
        canvas.endCanvasEdit();
        strips[&node->getNodeModel()] = nextStrip++;
        return &node->getNodeModel();
    }
    bool setChannelStrip(ofxOceanodeNodeModel&, const std::string&, const ofColor&) override { return true; }
    // (A node made again by a canvas redo is a new object: it gets a strip of its own, as the patch would say.)
    ofxOceanodeNodeModel* channelMixer(ofxOceanodeNodeModel& node) override { return &node == mixer ? nullptr : mixer; }
    int channelStrip(ofxOceanodeNodeModel& source) override {
        if(&source == mixer) return -1;
        auto f = strips.find(&source);
        return f != strips.end() ? f->second : (strips[&source] = nextStrip++);
    }
    ofxOceanodeNodeModel* songMixer(ofxOceanodeContainer&, bool, int) override { return mixer; }
    ofxOceanodeAbstractParameter* stripMuteGate(ofxOceanodeNodeModel&, int kind, int index) override {
        if(kind != 0 || index < 0 || index >= 16) return nullptr;
        return &mixer->getOceanodeParameter(mixer->gates[index]);
    }
    bool setStripMuteGlide(ofxOceanodeNodeModel&, int, int index, float ms) override { mixer->glides[index] = ms; return true; }
    ofxOceanodeNodeModel* createFxReturn(ofxOceanodeNodeModel& m, int, const std::string&, const ofColor&, int, std::string&) override {
        auto* canvas = m.getHostContainer();
        canvas->beginCanvasEdit();
        auto* node = canvas->createNodeFromName("Fx Node");
        canvas->endCanvasEdit();
        strips[&node->getNodeModel()] = nextStrip++;
        return &node->getNodeModel();
    }
    ofxOceanodeNodeModel* addFxEffect(ofxOceanodeNodeModel& bridge, const std::string& model, const std::string&, const ofColor&,
                                      std::string&) override {
        auto* canvas = bridge.getHostContainer();
        canvas->beginCanvasEdit();
        auto* node = canvas->createNodeFromName(model);
        canvas->endCanvasEdit();
        strips[&node->getNodeModel()] = nextStrip++;
        return &node->getNodeModel();
    }
    bool removeFxEffect(ofxOceanodeNodeModel& first, std::string&) override {
        ++removed;
        auto* canvas = first.getHostContainer();
        strips.erase(&first);
        canvas->beginCanvasEdit();
        for(auto* node : canvas->getAllModules()) if(&node->getNodeModel() == &first) { node->deleteSelf(); break; }
        canvas->endCanvasEdit();
        return true;
    }
    bool setFxRoutes(ofxOceanodeNodeModel&, int slot, const std::vector<std::pair<int, int>>& list) override { mixer->routes[slot] = list; return true; }
    bool setFxStripRole(ofxOceanodeNodeModel&, int, int index, int role) override { mixer->roles[index] = role; return true; }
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
    const std::string kick = named("Kick"), hats = named("Hats"), solo = named("Solo");
    check(!kick.empty() && !hats.empty() && !solo.empty(), "Three channel tracks");

    // ---- A new FX track: every channel track; its return made in the update.
    const auto fx = model.createFxTrack(*sequence);
    auto rule = [&]() { return model.getTrack(*sequence, fx); };
    auto targets = [&](const std::string& id) { return ofxOceanodeTimelineManager::fxTrackTargets(*sequence, *rule(), *model.getTrack(*sequence, id)); };
    check(rule() != nullptr && rule()->isFxTrack && rule()->fxAll && rule()->fxSlot == 0, "An FX track on FX output 1, every channel track");
    check(targets(kick) && targets(hats) && targets(solo), "Every channel track");
    model.serviceChannelRequests();
    model.endTimelineEdit(*sequence);
    check(!rule()->fxReturn.empty() && model.fxReturnNode(*rule()) != nullptr, "Its return node made in the update");
    check(model.setFxTrackTarget(*sequence, fx, solo, false) && !targets(solo) && targets(kick), "Solo ticked out");
    check(!ofxOceanodeTimelineManager::fxTrackTargetable(*rule()), "An FX track never targets FX tracks");
    check(model.addBinding(*sequence, fx, mixer.getOceanodeParameter(mixer.gates[0])).empty(), "No parameter binds to it by hand");
    check(!model.setTrackSolo(*sequence, fx, true), "An FX track has no solo");

    // ---- Effects: made from a request.
    auto countModels = [&](const std::string& name) {
        int n = 0;
        for(auto* node : owner->getAllModules()) if(node->getNodeModel().nodeName() == name) ++n;
        return n;
    };
    // One undo step: the effect and its node.
    model.requestFxEffect(*sequence, fx, "Fx Filter", "Filter");
    model.serviceChannelRequests();
    model.endTimelineEdit(*sequence);
    check(rule()->fxEffects.size() == 1 && countModels("Fx Filter") == 1, "An effect added: its node made");
    check(model.undoTimelineEdit(*sequence) && rule()->fxEffects.empty() && countModels("Fx Filter") == 0,
          "Undo: the effect and its node gone (" + ofToString(countModels("Fx Filter")) + " left)");
    check(model.redoTimelineEdit(*sequence) && rule()->fxEffects.size() == 1 && countModels("Fx Filter") == 1, "Redo: back");
    model.requestFxEffect(*sequence, fx, "Fx Node", "Repeat");
    model.serviceChannelRequests();
    model.endTimelineEdit(*sequence);
    check(rule()->fxEffects.size() == 2 && rule()->fxEffects[0].id == "fx1" && rule()->fxEffects[1].id == "fx2", "Two effects");
    check(rule()->fxEffects.size() == 2 && model.fxEffectNode(*rule(), rule()->fxEffects[0]) != nullptr &&
          model.fxEffectNode(*rule(), rule()->fxEffects[1]) != nullptr, "Their nodes made");
    check(rule()->fxEffects.size() == 2 && rule()->fxEffects[1].values.size() == 1 && rule()->fxEffects[1].values[0].parameter == "Go" &&
          rule()->fxEffects[1].values[0].block == 1.0f && rule()->fxEffects[1].values[0].rest == 0.0f, "A repeater's Go: on in its blocks");
    if(rule()->fxEffects.size() != 2) { std::cerr << "no effects\n"; return 1; }
    const auto filterId = rule()->fxEffects[0].id, repeatId = rule()->fxEffects[1].id;
    auto* filterNode = static_cast<FxFilter*>(model.fxEffectNode(*rule(), rule()->fxEffects[0]));
    check(rule()->fxEffects[0].values.empty(), "A filter starts with no values");
    auto* repeatNode = static_cast<FxNode*>(model.fxEffectNode(*rule(), rule()->fxEffects[1]));
    int dryStrip = provider.channelStrip(*model.fxReturnNode(*rule()));
    int filterStrip = provider.channelStrip(*filterNode);
    const int repeatStrip = provider.channelStrip(*repeatNode);
    // A filter sweep: 200 -> 100 over the block, 1000 elsewhere.
    check(model.addFxValue(*sequence, fx, filterId, rule()->fxEffects[0].node, "Cutoff"), "A value of the filter");
    {
        auto& value = model.getFxEffect(*sequence, fx, filterId)->values.front();
        value.block = 200.0f; value.ramp = true; value.end = 100.0f; value.rest = 1000.0f;
    }

    // ---- Its clip: a Toggle lane; the pattern helper.
    const auto clip = model.createClip(*sequence, fx, "FX", 0.0, 8.0);
    check(model.getClip(*sequence, fx, clip) != nullptr && model.getClip(*sequence, fx, clip)->lanes.size() == 1 &&
          model.getClip(*sequence, fx, clip)->lanes[0].type == ofxOceanodeTimelineLaneType::MultiGate, "The clip comes with its Toggle lane");
    check(model.fillFxPattern(*sequence, fx, clip, 2, 2.0), "Pattern: the last 2 beats of every 2 bars");
    {
        const auto& row = model.getClip(*sequence, fx, clip)->lanes[0].multiGateRows[0];
        check(row.size() == 1 && std::abs(row[0].startBeat - 6.0) < 1e-9 && std::abs(row[0].durationBeats - 2.0) < 1e-9,
              "One block at beats 6..8 of the 8-beat clip");
    }
    check(rule()->bindings.empty(), "The saved track holds no bindings");

    auto transport = owner->getTransport();
    auto at = [&](double beat) { transport->seekToBeat(beat); model.update(); model.applyAutomation(); };
    auto g = [&](int strip) { return mixer.gates[strip].get(); };
    transport->play();
    model.setClipFxWeight(*sequence, fx, clip, repeatId, 0.0f);   // the filter only, for now
    at(1.0);
    check(g(dryStrip) == 0.0f && g(filterStrip) == 1.0f && g(repeatStrip) == 1.0f, "Outside blocks: dry open, effects closed");
    check(mixer.roles[dryStrip] == 1 && mixer.roles[filterStrip] == 2 && mixer.roles[repeatStrip] == 2, "The strips' roles");
    check(mixer.glides[dryStrip] == 10.0f && mixer.glides[filterStrip] == 10.0f, "The strips take the glide");
    {
        const auto& routed = mixer.routes[0];
        const int kickStrip = provider.channelStrip(*model.channelNode(*model.getTrack(*sequence, kick)));
        const int hatsStrip = provider.channelStrip(*model.channelNode(*model.getTrack(*sequence, hats)));
        check(routed.size() == 2 && std::count(routed.begin(), routed.end(), std::make_pair(0, kickStrip)) == 1 &&
              std::count(routed.begin(), routed.end(), std::make_pair(0, hatsStrip)) == 1, "Kick and Hats routed to FX output 1, not Solo");
    }
    check(filterNode->cutoff.get() == 1000.0f, "The cutoff at rest: " + ofToString(filterNode->cutoff.get()));
    at(6.5);
    check(g(dryStrip) == 1.0f && g(filterStrip) == 0.0f && g(repeatStrip) == 1.0f, "In the block: the filter open, dry closed");
    check(std::abs(filterNode->cutoff.get() - 175.0f) < 0.01f, "A quarter through the ramp: " + ofToString(filterNode->cutoff.get()));
    at(7.0);
    check(std::abs(filterNode->cutoff.get() - 150.0f) < 0.01f, "Half through: " + ofToString(filterNode->cutoff.get()));
    check(!repeatNode->go.get(), "The repeater rests (not drawn)");
    at(8.5);
    check(g(dryStrip) == 0.0f && g(filterStrip) == 1.0f && filterNode->cutoff.get() == 1000.0f, "After the clip: dry, at rest");
    // Only the repeater: its Go on in the block.
    model.setClipFxWeight(*sequence, fx, clip, repeatId, 1.0f);
    model.setClipFxWeight(*sequence, fx, clip, filterId, 0.0f);
    at(6.5);
    check(g(repeatStrip) == 0.0f && g(filterStrip) == 1.0f && repeatNode->go.get(), "The repeater drawn: its strip open, Go on");
    at(5.0);
    check(!repeatNode->go.get() && g(repeatStrip) == 1.0f, "Before the block: Go off");
    // A value drawn per block from a list (a repeater's length).
    check(model.addFxValue(*sequence, fx, repeatId, rule()->fxEffects[1].node, "Cutoff"), "A drawn value of the repeater");
    model.getFxEffect(*sequence, fx, repeatId)->values.back().choices = {400.0f, 200.0f, 800.0f};
    model.getFxEffect(*sequence, fx, repeatId)->values.back().rest = 1000.0f;
    {
        std::set<float> drawn;
        bool inList = true;
        for(int i = 0; i < 40; ++i) {
            at(6.5);
            const float v = repeatNode->cutoff.get();
            drawn.insert(v);
            inList = inList && (v == 400.0f || v == 200.0f || v == 800.0f);
        }
        { std::string seen; for(float v : drawn) seen += ofToString(v) + " ";
          check(inList && drawn.size() == 3, "Each block draws one of the list (seen: " + seen + ")"); }
        // One draw for the whole block (a seed: seeks don't draw again).
        model.setFxTrackSeed(*sequence, fx, 7);
        at(6.1); const float first = repeatNode->cutoff.get();
        at(7.9);
        check(repeatNode->cutoff.get() == first, "...held for the whole block");
        // Set 1/32 beat before the block (a control read a block late is ready), Go only on it.
        at(5.98);
        check(repeatNode->cutoff.get() == first && !repeatNode->go.get(), "The drawn value set just before the block, Go not yet");
        at(5.9);
        check(repeatNode->cutoff.get() == 1000.0f, "Earlier: at rest");
        model.setFxTrackSeed(*sequence, fx, 0);
        at(5.0);
        check(repeatNode->cutoff.get() == 1000.0f, "Outside: at rest");
    }
    // Chance 0: dry.
    model.setClipFxChance(*sequence, fx, clip, 0.0f);
    at(6.5);
    check(g(dryStrip) == 0.0f && g(repeatStrip) == 1.0f && g(filterStrip) == 1.0f, "Chance 0: the block stays dry");
    model.setClipFxChance(*sequence, fx, clip, 1.0f);

    // ---- Draws: a seed repeats, seed 0 draws anew; weights in proportion.
    model.setClipFxWeight(*sequence, fx, clip, filterId, 1.0f);
    auto drawAt = [&](double beat) { at(beat); return g(filterStrip) == 0.0f ? 1 : g(repeatStrip) == 0.0f ? 2 : 0; };
    model.setFxTrackSeed(*sequence, fx, 5);
    {
        std::set<int> seen;
        for(int i = 0; i < 16; ++i) seen.insert(drawAt(6.5));
        check(seen.size() == 1, "Seed 5: the same draw after every seek");
    }
    model.setFxTrackSeed(*sequence, fx, 0);
    {
        std::set<int> seen;
        for(int i = 0; i < 32; ++i) seen.insert(drawAt(6.5));
        check(seen.count(1) == 1 && seen.count(2) == 1, "Seed 0: both effects come up over 32 plays");
    }
    model.setClipFxWeight(*sequence, fx, clip, filterId, 3.0f);
    model.setClipFxChance(*sequence, fx, clip, 0.8f);
    {
        int counts[3] = {0, 0, 0};
        const int n = 600;
        for(int i = 0; i < n; ++i) ++counts[drawAt(6.5)];
        check(std::abs(counts[0] / double(n) - 0.2) < 0.06 && std::abs(counts[1] / double(n) - 0.6) < 0.07 &&
              std::abs(counts[2] / double(n) - 0.2) < 0.06,
              "Chance 80%, weights 3:1: " + ofToString(counts[0]) + " dry, " + ofToString(counts[1]) + " filter, " + ofToString(counts[2]) + " repeat");
    }
    model.setClipFxChance(*sequence, fx, clip, 1.0f);
    model.setClipFxWeight(*sequence, fx, clip, repeatId, 0.0f);

    // ---- Stopped, muted: dry.
    at(6.5);
    check(g(filterStrip) == 0.0f, "Playing in the block: the filter");
    transport->stop(); model.update(); model.applyAutomation();
    check(g(dryStrip) == 0.0f && g(filterStrip) == 1.0f, "Stopped: dry");
    filterNode->cutoff.set(500.0f); model.update(); model.applyAutomation();
    check(filterNode->cutoff.get() == 500.0f, "Stopped: its values are the node's to set (to hear, and take with Now)");
    transport->play(); at(6.5);
    model.setTrackMuted(*sequence, fx, true); model.update(); model.applyAutomation();
    check(g(dryStrip) == 0.0f && g(filterStrip) == 1.0f, "Muted: dry");
    model.setTrackMuted(*sequence, fx, false); at(6.5);
    check(g(filterStrip) == 0.0f, "Unmuted: the filter again");

    // ---- Saved and loaded.
    const auto saved = model.toJson();
    bool savedRule = false;
    for(const auto& track : saved["timelines"][0]["tracks"])
        if(track.value("id", std::string()) == fx)
            savedRule = track.value("isFxTrack", false) && track["fxTracks"].size() == 1 && track["bindings"].empty() &&
                        track["fxEffects"].size() == 2 && track["fxEffects"][0]["values"].size() == 1 &&
                        track["clips"][0].value("fxWeights", ofJson::object()).size() == 2;
    check(savedRule, "Saved with its rule, effects, values, weights and no bindings");
    model.clear();
    model.fromJson(saved);
    sequence = model.timelineFor(model.timelinesOfCanvas("").front());
    const auto* loaded = model.getTrack(*sequence, fx);
    check(loaded != nullptr && loaded->isFxTrack && loaded->fxTracks == std::vector<std::string>{solo} && loaded->fxEffects.size() == 2 &&
          loaded->fxEffects[0].values.size() == 1 && loaded->fxEffects[0].values[0].ramp && loaded->fxEffects[0].values[0].end == 100.0f &&
          loaded->clips.size() == 1 && loaded->clips[0].fxWeights.size() == 2 && loaded->clips[0].fxWeights.at(repeatId) == 0.0f,
          "Loaded with its rule, effects, values and draws");
    transport->play(); at(1.0); at(6.5);
    check(g(dryStrip) == 1.0f && g(filterStrip) == 0.0f && std::abs(filterNode->cutoff.get() - 175.0f) < 0.01f, "Loaded, it plays the same");

    // ---- A file written by hand (no nodes yet): its return and effects made on the update.
    {
        auto document = model.toJson();
        for(auto& track : document["timelines"][0]["tracks"]) {
            if(!track.value("isFxTrack", false)) continue;
            track["fxReturn"] = ""; track["fxCanvas"] = "";
            for(auto& effect : track["fxEffects"]) {
                effect["node"] = "";
                for(auto& value : effect["values"]) value["node"] = "";
            }
        }
        const int filtersBefore = countModels("Fx Filter");
        model.clear();
        model.fromJson(document);
        sequence = model.timelineFor(model.timelinesOfCanvas("").front());
        model.serviceChannelRequests();
        const auto* made = model.getTrack(*sequence, fx);
        check(made != nullptr && model.fxReturnNode(*made) != nullptr && made->fxEffects.size() == 2 &&
              model.fxEffectNode(*made, made->fxEffects[0]) != nullptr && model.fxEffectNode(*made, made->fxEffects[1]) != nullptr &&
              countModels("Fx Filter") == filtersBefore + 1, "Made from the file: its return and both effects");
        check(made != nullptr && !made->fxEffects.empty() && !made->fxEffects[0].values.empty() &&
              made->fxEffects[0].values[0].node == made->fxEffects[0].node, "Its values point at the new node");
        auto* fresh = made == nullptr || made->fxEffects.empty() ? nullptr : static_cast<FxFilter*>(model.fxEffectNode(*made, made->fxEffects[0]));
        transport->play(); at(1.0); at(6.5);
        check(fresh != nullptr && provider.channelStrip(*fresh) >= 0 && g(provider.channelStrip(*fresh)) == 0.0f &&
              std::abs(fresh->cutoff.get() - 175.0f) < 0.01f, "...and its block plays the new filter");
        model.serviceChannelRequests();
        check(countModels("Fx Filter") == filtersBefore + 1, "Made once (not again on the next update)");
        filterNode = fresh;
        dryStrip = provider.channelStrip(*model.fxReturnNode(*made));
        filterStrip = provider.channelStrip(*fresh);
        transport->stop(); model.update(); model.applyAutomation();
    }

    // ---- Scheduled: gates the glide early, values on the edge, ramp steps on the grid.
    {
        std::vector<std::pair<std::string, ofxOceanodeScheduledParameterEvent>> sent;
        auto record = [&](const std::string& what, ofxOceanodeAbstractParameter& parameter) {
            ofxOceanodeScheduling::registerParameterTarget(&parameter, &provider,
                [&sent, what](const ofxOceanodeScheduledParameterEvent& e) { sent.push_back({what, e}); return true; });
        };
        record("dry", mixer.getOceanodeParameter(mixer.gates[dryStrip]));
        record("filter", mixer.getOceanodeParameter(mixer.gates[filterStrip]));
        record("cutoff", filterNode->getOceanodeParameter(filterNode->cutoff));
        transport->stop(); model.update(); model.applyAutomation();
        model.setSchedulingEnabled(true); model.setSchedulingLookaheadAdaptive(false); model.setSchedulingLookaheadMs(900);
        transport->seekToBeat(5.5); transport->play();
        model.update(); model.applyAutomation();   // (joins the scheduler)
        const auto state = transport->getState();
        const uint64_t nowUs = state.steadyTimeUs != 0 ? state.steadyTimeUs : ofxOceanodeScheduling::steadyNowUs();
        const double secondsPerBeat = 60.0 / std::max(1.0f, state.bpm);
        for(int i = 0; i < 3; ++i) { model.update(); model.applyAutomation(); }
        auto dueMs = [&](const ofxOceanodeScheduledParameterEvent& e) { return (double(e.dueSteadyTimeUs) - double(nowUs)) / 1000.0; };
        const double edgeMs = (6.0 - state.beatPosition) * secondsPerBeat * 1000.0;
        const ofxOceanodeScheduledParameterEvent* dryClose = nullptr;
        const ofxOceanodeScheduledParameterEvent* filterOpen = nullptr;
        std::vector<std::pair<double, float>> cutoffs;
        for(const auto& [what, e] : sent) {
            if(e.isCorrection) continue;
            if(what == "dry" && ofToFloat(e.value) > 0.5f && dryClose == nullptr) dryClose = &e;
            if(what == "filter" && ofToFloat(e.value) < 0.5f && filterOpen == nullptr) filterOpen = &e;
            if(what == "cutoff") cutoffs.push_back({dueMs(e), ofToFloat(e.value)});
        }
        check(dryClose != nullptr && filterOpen != nullptr, "The block's crossfade sent ahead");
        if(dryClose != nullptr && filterOpen != nullptr) {
            check(std::abs(dueMs(*dryClose) - (edgeMs - 10.0)) < 3.0 && std::abs(dueMs(*filterOpen) - (edgeMs - 10.0)) < 3.0,
                  "Both the glide early: " + ofToString(dueMs(*dryClose)) + " / " + ofToString(dueMs(*filterOpen)) + " ms (edge " + ofToString(edgeMs) + ")");
        }
        const double leadMs = secondsPerBeat * 1000.0 / 32.0;
        check(!cutoffs.empty() && std::abs(cutoffs.front().first - (edgeMs - leadMs)) < 3.0 && std::abs(cutoffs.front().second - 200.0f) < 0.01f,
              "The cutoff's block value 1/32 beat before the edge: " + (cutoffs.empty() ? std::string("none") : ofToString(cutoffs.front().first) + " ms, " + ofToString(cutoffs.front().second)) +
              " (edge " + ofToString(edgeMs) + ")");
        const double stepMs = secondsPerBeat * 1000.0 / 64.0;
        check(cutoffs.size() >= 2 && std::abs(cutoffs[1].first - (edgeMs + stepMs)) < 3.0, "The ramp's first step 1/64 beat into the block");
        bool steps = cutoffs.size() >= 5;
        for(size_t i = 2; i < cutoffs.size() && i < 8; ++i)
            steps = steps && std::abs(cutoffs[i].first - cutoffs[i - 1].first - stepMs) < 1.0 && cutoffs[i].second < cutoffs[i - 1].second;
        check(steps, "The ramp in 1/64 beat steps, falling (" + ofToString(cutoffs.size()) + " sent)");
        ofxOceanodeScheduling::unregisterOwner(&provider);
        model.setSchedulingEnabled(false);
        transport->stop(); model.update(); model.applyAutomation();
    }

    // ---- An effect removed: its node goes, the weights forget it.
    model.requestFxEffectRemoval(*sequence, fx, repeatId);
    model.serviceChannelRequests();
    model.endTimelineEdit(*sequence);
    check(provider.removed == 1 && model.getTrack(*sequence, fx)->fxEffects.size() == 1 &&
          model.getTrack(*sequence, fx)->clips[0].fxWeights.count(repeatId) == 0, "The repeater removed");

    // ---- Deleted: the strips play to the master again.
    transport->play(); at(1.0);
    check(!mixer.routes[0].empty(), "Routed while it exists");
    model.removeTrack(*sequence, fx); model.update(); model.applyAutomation();
    check(mixer.routes[0].empty(), "Deleted: routes cleared");
    transport->stop(); model.update();

    // ---- The demo preset (DEBUG/69): its FX track loads with its rule, effects and blocks.
    {
        const std::string demo = "/Users/santiagovilanova/Documents/OF/of_playmodes/openFrameworks/apps/Playmodes/OceanAudio/bin/data/Presets/DEBUG/69--FUTURE_GARAGE_fxtrack/timeline.json";
        std::ifstream file(demo);
        if(file.good()) {
            ofJson document; file >> document;
            model.fromJson(document);
            const auto* demoSequence = model.timelineFor(model.timelinesOfCanvas("").front());
            const ofxOceanodeTimelineTrack* demoFx = nullptr;
            if(demoSequence != nullptr) for(const auto& track : demoSequence->tracks) if(track.isFxTrack) demoFx = &track;
            check(demoFx != nullptr && demoFx->fxAll && demoFx->fxTracks.size() == 1 && demoFx->bindings.empty() && demoFx->fxEffects.size() == 5,
                  "Demo: an FX track on all but one track, five effects");
            if(demoFx != nullptr) {
                int targeted = 0;
                for(const auto& track : demoSequence->tracks) targeted += ofxOceanodeTimelineManager::fxTrackTargets(*demoSequence, *demoFx, track);
                const auto* soloTrack = demoSequence->findTrack(demoFx->fxTracks.front());
                check(soloTrack != nullptr && soloTrack->name == "Solo", "Demo: Solo is the one left dry");
                check(demoFx->clips.size() == 1 && demoFx->clips[0].lanes.size() == 1 && demoFx->clips[0].lanes[0].multiGateRows.size() == 1 &&
                      demoFx->clips[0].lanes[0].multiGateRows[0].size() == 4 && demoFx->clips[0].fxChance < 1.0f,
                      "Demo: one 8-bar clip, a block on the last 2 beats of every 2 bars, with a chance");
                std::cerr << "(demo: " << targeted << " tracks targeted)\n";
            }
        } else std::cerr << "(demo preset not found: skipped)\n";
    }

    ofxOceanodeTimelineAudioGraph::setProvider(nullptr);
    if(failures > 0) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << "FX tracks passed: rule, return made in the update, effects made / removed, Toggle lane + pattern, routes, "
                 "dry / effect gates in and out of blocks, values and ramps, chance and weights, seeds, stopped / muted, "
                 "scheduled crossfade (glide early) and values (on the edge, ramp steps), save/load, deletion.\n";
    return 0;
}
'''

if __name__ == '__main__':
    sources = [str(p) for p in (native.ADDON / 'src').rglob('*.cpp')]
    sources += ['src/Managers/ofxOceanodeScheduling.cpp', 'src/Controls/ofxOceanodeBaseController.cpp']
    includes = [native.ADDON / 'src', *sorted({p.parent for p in (native.ADDON / 'src').rglob('*.h')})]
    native.fixture.main(extra_sources=sources, extra_includes=includes)
