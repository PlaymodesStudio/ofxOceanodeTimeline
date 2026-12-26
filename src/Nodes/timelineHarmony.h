//
//  timelineHarmony.h
//  ofxOceanodeTimeline
//
//  Timeline Harmony: a timeline's Harmony track at its playhead, for the patch
//  (docs/harmony-track-design.md, phase 2). Outputs: the chord's root and bass
//  (pitch classes), its notes as pitch classes and voiced from Low, the scale
//  sounding (degrees above the root, as Global Pitch takes them), the key's
//  tonic and mode, how far through the chord the playhead is, and a trigger
//  on each chord change. Graphics, lights and patches follow the song's
//  chords from here; an audio addon may also read it at any beat
//  (notesAt...: ofxOceanodeSuperCollider registers it for the
//  ArpeggiatorBox's chord link). Header only.
//

#pragma once

#include "ofxOceanodeNodeModel.h"
#include "ofxOceanodeContainer.h"
#include "ofxOceanodeTimeline.h"
#include "Timeline/ofxOceanodeTimelineHarmony.h"
#include <functional>

class timelineHarmony : public ofxOceanodeNodeModel {
public:
    timelineHarmony() : ofxOceanodeNodeModel("Timeline Harmony") {}
    ~timelineHarmony() override { if(lifecycle()) lifecycle()(*this, false); }

    // Told when one is set up (true) and before it goes (false).
    static std::function<void(timelineHarmony&, bool)>& lifecycle() {
        static std::function<void(timelineHarmony&, bool)> hook;
        return hook;
    }

    void setup() override {
        color = ofColor(230, 180, 90);
        description = "The selected timeline's Harmony track at its playhead: the chord's root and bass, its notes "
                      "(pitch classes, and voiced from Low), the scale sounding, the key, the chord's phase and a "
                      "trigger on each chord change.";
        names = {"(the first of this canvas)"};
        selectorParam = addParameterDropdown(selector, "Timeline", 0, names,
            ofxOceanodeParameterFlags_DisableSavePreset | ofxOceanodeParameterFlags_DisableSaveProject);
        addParameter(low.set("Low", 48, 0, 120));
        addOutputParameter(root.set("Root", 0, 0, 11));
        addOutputParameter(bass.set("Bass", 0, 0, 11));
        notesParameter = addOutputParameter(chordPcs.set("Chord", {0, 4, 7}, {0}, {11}));
        addOutputParameter(voiced.set("Notes", {48, 52, 55}, {0}, {127}));
        addOutputParameter(scale.set("Scale", {0, 2, 4, 5, 7, 9, 11}, {0}, {11}));
        addOutputParameter(tonic.set("Key", 0, 0, 11));
        addOutputParameter(mode.set("Mode", 0, 0, harmonybox::NUM_MODES - 1));
        addOutputParameter(phase.set("Phase", 0.0f, 0.0f, 1.0f));
        addOutputParameter(change.set("Change"));
        listeners.push(selector.newListener([this](int& index) {
            if(index >= 0 && index < static_cast<int>(refs.size())) selected = refs[index];
        }));
        if(lifecycle()) lifecycle()(*this, true);
    }

    void update(ofEventArgs&) override {
        // (The timelines' list changes rarely: looked at twice a second.)
        if(ofGetFrameNum() - listFrame >= 30 || names.empty()) { refreshList(); listFrame = ofGetFrameNum(); }
        ofxOceanodeTimelineHarmony scratch;
        const auto* harmony = harmonyNow(scratch);
        if(harmony == nullptr) return;
        namespace theory = ofxOceanodeTimelineHarmonyTheory;
        const double beat = beatNow();
        const auto* chord = theory::chordAt(*harmony, beat);
        // What sounds, as values (not where it is kept: an edit rebuilds the list).
        uint64_t sig = 1469598103934665603ULL;
        auto mix = [&sig](uint64_t v) { sig ^= v; sig *= 1099511628211ULL; };
        const auto key = theory::keyAt(*harmony, beat);
        mix(static_cast<uint64_t>(key.tonic * 16 + key.mode));
        mix(static_cast<uint64_t>(low.get() + 1000));
        if(chord != nullptr) {
            mix(static_cast<uint64_t>(std::llround(chord->beat * 960.0)));
            mix(static_cast<uint64_t>(std::llround(chord->length * 960.0)));
            mix(static_cast<uint64_t>(chord->root * 31 + chord->bass + 7));
            for(int v : chord->intervals) mix(static_cast<uint64_t>(v + 101));
            mix(chord->scale ? 2 : 1);
        }
        if(sig != lastSig) {
            setIf(tonic, key.tonic);
            setIf(mode, key.mode);
            int r = 0;
            std::vector<float> degrees;
            theory::scaleAt(*harmony, beat, 1, r, degrees);
            setIf(scale, degrees);
            if(chord != nullptr) {
                const auto c = theory::toChord(*chord);
                setIf(root, c.root);
                setIf(bass, c.bassPc());
                std::vector<float> pcs;
                for(int p : c.pcs()) pcs.push_back(static_cast<float>(p));
                setIf(chordPcs, pcs);
                std::vector<float> notes;
                for(int p : theory::chordStack(*harmony, chord->beat, low.get() + 11)) if(p >= low.get()) notes.push_back(static_cast<float>(p));
                if(notes.empty()) for(int p : theory::chordStack(*harmony, chord->beat, low.get() + 12)) notes.push_back(static_cast<float>(p));
                setIf(voiced, notes);
            }
        }
        setIf(phase, chord == nullptr ? 0.0f : static_cast<float>(ofClamp((beat - chord->beat) / std::max(1e-6, chord->length), 0.0, 1.0)));
        // A new chord (another one, the same changed, or played again after a loop).
        const bool changed = sig != lastSig || (chord != nullptr && beat < lastBeat - 1e-6 && beat < chord->beat + 0.25);
        if(changed && (chord != nullptr || lastHadChord)) change.trigger();
        lastHadChord = chord != nullptr;
        lastSig = sig;
        lastBeat = beat;
    }

    void presetSave(ofJson& json) override { json["timelineRef"] = {selected.canvas, selected.timeline}; }
    void loadBeforeConnections(ofJson& json) override {
        if(json.contains("timelineRef") && json["timelineRef"].is_array() && json["timelineRef"].size() == 2)
            selected = {json["timelineRef"][0].get<std::string>(), json["timelineRef"][1].get<std::string>()};
    }

    // ---- Read at any beat (for an audio addon's chord link) ----
    ofAbstractParameter& notesOutput() { return chordPcs; }
    std::vector<float> notesAt(double beat) {
        std::vector<float> out;
        ofxOceanodeTimelineHarmony scratch;
        if(const auto* h = harmonyNow(scratch))
            if(const auto* chord = ofxOceanodeTimelineHarmonyTheory::chordAt(*h, beat))
                for(int p : ofxOceanodeTimelineHarmonyTheory::chordStack(*h, chord->beat, low.get() + 11))
                    if(p >= low.get()) out.push_back(static_cast<float>(p));
        return out;
    }
    float rootAt(double beat) {
        ofxOceanodeTimelineHarmony scratch;
        if(const auto* h = harmonyNow(scratch))
            if(const auto* chord = ofxOceanodeTimelineHarmonyTheory::chordAt(*h, beat)) return static_cast<float>(harmonybox::pc(chord->root));
        return 0.0f;
    }
    double chordStartAt(double beat) {
        ofxOceanodeTimelineHarmony scratch;
        if(const auto* h = harmonyNow(scratch))
            if(const auto* chord = ofxOceanodeTimelineHarmonyTheory::chordAt(*h, beat)) return chord->beat;
        return 0.0;
    }
    uint64_t revision() {
        uint64_t r = 1469598103934665603ULL;
        ofxOceanodeTimelineHarmony scratch;
        if(const auto* h = harmonyNow(scratch))
            for(const auto& chord : h->chords) {
                r ^= static_cast<uint64_t>(std::llround(chord.beat * 960.0)) + static_cast<uint64_t>(chord.root * 7919 + chord.bass + 13);
                r *= 1099511628211ULL;
                for(int v : chord.intervals) { r ^= static_cast<uint64_t>(v + 101); r *= 1099511628211ULL; }
                r ^= chord.scale ? 0x5ca1eULL : 0;
                r *= 1099511628211ULL;
            }
        return r;
    }

private:
    using TimelineRef = ofxOceanodeTimelineManager::TimelineRef;
    template<typename T, typename V> static void setIf(ofParameter<T>& p, const V& v) { if(p.get() != v) p.set(v); }

    ofxOceanodeTimelineManager* manager() {
        auto* host = getHostContainer();
        return host == nullptr ? nullptr : &host->getTimelineManager();
    }
    // The timeline it reads: the chosen one, else the first of its canvas.
    TimelineRef target() {
        if(!selected.timeline.empty()) return selected;
        auto* m = manager();
        auto* host = getHostContainer();
        if(m == nullptr || host == nullptr) return {};
        const std::string id = host->getCanvasID();
        const std::string canvas = id.empty() || id == "Canvas" || id == "0" ? std::string() : id;
        const auto refs = m->timelinesOfCanvas(canvas);
        return refs.empty() ? TimelineRef{} : refs.front();
    }
    // The harmony as it sounds (its Transpose, Shift... applied: then in
    // `scratch`, the caller's own, as these are read from an arp's engine too).
    const ofxOceanodeTimelineHarmony* harmonyNow(ofxOceanodeTimelineHarmony& scratch) {
        auto* m = manager();
        const auto ref = target();
        const auto* sequence = m == nullptr || ref.timeline.empty() ? nullptr : m->findTimeline(ref);
        return sequence == nullptr ? nullptr
            : &ofxOceanodeTimelineHarmonyTheory::soundingAt(sequence->harmony, scratch,
                                                            ofxOceanodeTimelineHarmonyTheory::rollOf(m->playContextOf(ref)));
    }
    double beatNow() {
        double beat = 0.0;
        if(auto* m = manager(); m == nullptr || !m->timelinePlayheadBeat(target(), beat)) beat = 0.0;
        return beat;
    }
    void refreshList() {
        auto* m = manager();
        if(m == nullptr) return;
        std::vector<TimelineRef> nextRefs{TimelineRef{}};
        std::vector<std::string> nextNames{"(the first of this canvas)"};
        for(const auto& ref : m->allTimelines()) {
            const bool rootCanvas = ref.canvas.empty() || ref.canvas == "Canvas" || ref.canvas == "0";
            nextRefs.push_back(ofxOceanodeTimelineManager::normalizedRef(ref));
            nextNames.push_back((rootCanvas ? std::string() : ref.canvas + " > ") + m->timelineName(ref));
        }
        if(nextNames != names) {
            refs = nextRefs;
            names = nextNames;
            selector.setMax(static_cast<int>(names.size()) - 1);
            if(selectorParam) selectorParam->setDropdownOptions(names);
        }
        const int index = static_cast<int>(std::find(refs.begin(), refs.end(), selected) - refs.begin());
        if(index < static_cast<int>(refs.size()) && selector.get() != index) selector.setWithoutEventNotifications(index);
    }

    ofParameter<int> selector, low, root, bass, tonic, mode;
    std::shared_ptr<ofxOceanodeParameter<int>> selectorParam;
    std::shared_ptr<ofxOceanodeParameter<std::vector<float>>> notesParameter;
    ofParameter<std::vector<float>> chordPcs, voiced, scale;
    ofParameter<float> phase;
    ofParameter<void> change;
    TimelineRef selected;
    std::vector<TimelineRef> refs{TimelineRef{}};
    std::vector<std::string> names;
    ofEventListeners listeners;
    uint64_t lastSig = 0;
    bool lastHadChord = false;
    double lastBeat = 0.0;
    uint64_t listFrame = 0;
};
