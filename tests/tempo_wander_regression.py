#!/usr/bin/env python3
"""Tempo lane Wander: the BPM lane's points drawn at random.

Real timeline (core's native headless fixture).

- A point every N beats from 0 to the length, each between Low and High; with
  the Dip chance a period ends between the Dip floor and Low instead.
- The same seed draws the same points; the next seed others. Closed (a loop):
  the last point takes the first's tempo.
- The points are the lane's ordinary points: the tempo map reads them as any.
- The settings are saved with the lane once points were drawn from them, and
  not at all before.
"""
import attachment_regression as native

native.fixture.CASES = r'''

#include "ofxOceanodeTimeline.h"
#include "ofxOceanodeChordNames.h"
#include "Timeline/ofxOceanodeTimelineHarmony.h"
#include "Timeline/ofxOceanodeTimelineRandomNotes.h"
#include "Timeline/ofxOceanodeTimelineTempoWander.h"
class FakeSynth : public ofxOceanodeNodeModel {
public:
    FakeSynth() : ofxOceanodeNodeModel("Fake Synth") {}
    ofParameter<std::vector<float>> pitch, gate;
    void setup() override {
        addParameter(pitch.set("Pitch", {60}, {0}, {127}));
        addParameter(gate.set("Gate", {0}, {0}, {1}));
    }
};
static int failures = 0;
static void check(bool condition, const std::string& message) {
    if(!condition) { std::cerr << "FAIL: " << message << "\n"; ++failures; }
}
namespace theory = ofxOceanodeTimelineHarmonyTheory;
using Ints = std::vector<int>;
static std::string text(const Ints& v) { std::string out; for(int x : v) out += (out.empty() ? "" : " ") + std::to_string(x); return out; }
static theory::ChordData chordOf(const char* name, double beat, double length) {
    harmonybox::Chord c;
    harmonybox::parseChord(name, c);
    return theory::fromChord(c, beat, length);
}
static theory::ChordData region(const char* typed, const harmonybox::Key& key, double beat, double length) {
    theory::ChordData c;
    if(!theory::parseRegion(typed, key, beat, length, c)) { std::cerr << "FAIL: \"" << typed << "\" does not read\n"; ++failures; }
    return c;
}
static theory::ChordData markovOf(double beat, double length, double step, std::vector<std::string> texts) {
    theory::ChordData r;
    r.beat = beat; r.length = length;
    ofxOceanodeTimelineHarmonyMarkov m;
    m.step = step;
    for(size_t a = 0; a < texts.size(); ++a) {
        ofxOceanodeTimelineHarmonyMarkovState st;
        st.text = texts[a]; st.typed = true;
        st.weights.assign(texts.size(), 0.0f);
        st.weights[(a + 1) % texts.size()] = 1.0f;
        m.states.push_back(st);
    }
    r.markov = {m};
    return r;
}
// The chords as they sound, in beat order.
static std::vector<theory::ChordData> ordered(const theory::Data& s) {
    std::vector<theory::ChordData> out;
    for(const auto& c : s.chords) if(c.length > 1e-9) out.push_back(c);
    std::stable_sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.beat < b.beat; });
    return out;
}
static theory::Data drawn(const theory::Data& h, theory::Roll roll = {}) {
    theory::Data scratch;
    return theory::soundingAt(h, scratch, roll);
}
static Ints pcsOf(const theory::ChordData& c) {
    Ints out;
    for(int p : theory::toChord(c).pcs()) out.push_back(harmonybox::pc(p));
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

int main(int, char**) {
    ofDisableDataPath(); ofSeedRandom();
    auto window = std::make_shared<ofAppNoWindow>(); ofGetMainLoop()->setCurrentWindow(window);
    auto registry = std::make_shared<ofxOceanodeNodeRegistry>();
    registry->registerModel<FakeSynth>("Test");
    auto types = std::make_shared<ofxOceanodeTypesRegistry>();
    auto owner = std::make_shared<ofxOceanodeContainer>(registry, types); owner->setCanvasID("Canvas");
    auto& model = ofxOceanodeTimeline::attach(*owner);
    const auto ref = model.addTimeline("", "Timeline 1");
    model.setEditTarget(ref);
    model.setSchedulingEnabled(false);
    auto* sequence = model.timelineFor(ref);
    const harmonybox::Key cMajor;   // C major

    namespace wander = ofxOceanodeTimelineTempoWanderTools;
    (void)cMajor;
    (void)sequence;
    {
        wander::Settings w;
        w.every = 16.0; w.low = 100.0f; w.high = 120.0f; w.seed = 4;
        const auto points = wander::points(w, 256.0, false, 20.0f, 300.0f);
        bool inRange = true, spaced = true;
        std::set<int> values;
        for(size_t i = 0; i < points.size(); ++i) {
            inRange &= points[i].value >= 100.0f && points[i].value <= 120.0f;
            spaced &= std::abs(points[i].beat - 16.0 * static_cast<double>(i)) < 1e-9;
            values.insert(static_cast<int>(std::lround(points[i].value * 10.0f)));
        }
        check(points.size() == 17 && spaced, "A point every 16 beats from 0 to the end (" + std::to_string(points.size()) + ")");
        check(inRange && values.size() > 8, "Each its own tempo between Low and High");
        const auto again = wander::points(w, 256.0, false, 20.0f, 300.0f);
        bool same = again.size() == points.size();
        for(size_t i = 0; same && i < points.size(); ++i) same &= again[i].value == points[i].value;
        check(same, "The same seed: the same points");
        auto next = w; next.seed = 5;
        const auto other = wander::points(next, 256.0, false, 20.0f, 300.0f);
        int differ = 0;
        for(size_t i = 0; i < points.size(); ++i) differ += other[i].value != points[i].value ? 1 : 0;
        check(differ > 12, "The next seed: other points");
        const auto closed = wander::points(w, 256.0, true, 20.0f, 300.0f);
        check(closed.size() == 17 && closed.back().value == closed.front().value && closed[5].value == points[5].value, "Closed: the last point is the first's tempo");
        check(wander::points(w, 40.0, false, 20.0f, 300.0f).size() == 4 && std::abs(wander::points(w, 40.0, false, 20.0f, 300.0f).back().beat - 40.0) < 1e-9,
              "A length that is no whole number of periods: the last point at its end");
        // Dips.
        auto dips = w; dips.dipChance = 1.0f; dips.dipFloor = 40.0f;
        bool low = true;
        const auto down = wander::points(dips, 256.0, false, 20.0f, 300.0f);
        for(size_t i = 1; i < down.size(); ++i) low &= down[i].value >= 40.0f && down[i].value <= 100.0f;
        check(low && down[0].value >= 100.0f, "Dip chance 1: every period ends between the floor and Low");
        dips.dipChance = 0.25f;
        int count = 0;
        const auto sometimes = wander::points(dips, 16.0 * 400.0, false, 20.0f, 300.0f);
        for(size_t i = 1; i < sometimes.size(); ++i) count += sometimes[i].value < 100.0f ? 1 : 0;
        check(count > 60 && count < 140, "Dip chance 0.25: about a quarter of the periods (" + std::to_string(count) + " of 400)");
        check(wander::points(dips, 256.0, false, 90.0f, 110.0f).size() == 17, "Within the lane's range");
        bool clamped = true;
        for(const auto& p : wander::points(dips, 256.0, false, 90.0f, 110.0f)) clamped &= p.value >= 90.0f && p.value <= 110.0f;
        check(clamped, "Never outside the lane's range");
        check(wander::span(w, true, 128.0) == 128.0 && wander::span(w, false, 128.0) == 16.0 * 64.0, "It draws over the loop, or 64 periods");
        auto own = w; own.length = 48.0;
        check(wander::span(own, true, 128.0) == 48.0, "Or over its own length");
        wander::Settings wild;
        wild.every = 0.0; wild.low = 500.0f; wild.high = 10.0f; wild.dipFloor = 2000.0f; wild.seed = -4; wild.dipChance = 7.0f;
        wander::clamp(wild);
        check(wild.every >= 0.25 && wild.high >= wild.low && wild.dipFloor <= wild.high && wild.seed >= 1 && wild.dipChance == 1.0f, "Settings are kept sane");
    }
    // ---- On a timeline: ordinary points the tempo map reads; saved once drawn.
    {
        const auto* current = model.playSettings(ref);
        check(current != nullptr, "The timeline's play settings");
        if(current != nullptr) {
            auto settings = *current;
            settings.bpmWander.seed = 8;
            model.setPlaySettings(ref, settings);
            check(model.toJson().dump().find("\"wander\"") == std::string::npos, "Settings nothing was drawn from are not saved");
            settings.bpmWander.every = 8.0; settings.bpmWander.low = 60.0f; settings.bpmWander.high = 90.0f; settings.bpmWander.dipChance = 0.5f;
            settings.bpmWander.dipFloor = 30.0f; settings.bpmWander.length = 64.0;
            settings.bpmPoints = wander::points(settings.bpmWander, wander::span(settings.bpmWander, settings.loopEnabled, settings.loopEndBeat), false,
                                                settings.bpmMinimum, settings.bpmMaximum);
            settings.bpmTensions.assign(settings.bpmPoints.size() - 1, {});
            settings.bpmAutomationEnabled = true;
            settings.bpmWander.drawn = true;
            model.setPlaySettings(ref, settings);
            const auto* drawnNow = model.playSettings(ref);
            check(drawnNow != nullptr && drawnNow->bpmPoints.size() == 9 && drawnNow->bpmWander.drawn, "Drawn: nine points over 64 beats");
            const auto saved = model.toJson();
            check(saved.dump().find("\"wander\"") != std::string::npos, "Saved with the lane");
            model.clear();
            model.fromJson(saved);
            const auto loadedRef = model.timelinesOfCanvas("").front();
            const auto* loaded = model.playSettings(loadedRef);
            check(loaded != nullptr && loaded->bpmWander.drawn && loaded->bpmWander.seed == 8 && loaded->bpmWander.every == 8.0 && loaded->bpmWander.low == 60.0f &&
                  loaded->bpmWander.high == 90.0f && loaded->bpmWander.dipChance == 0.5f && loaded->bpmWander.dipFloor == 30.0f && loaded->bpmWander.length == 64.0,
                  "Loaded: its settings");
            check(loaded != nullptr && loaded->bpmPoints.size() == 9 && loaded->bpmAutomationEnabled, "Loaded: its points");
            check(model.toJson()["tempo"].dump() == saved["tempo"].dump(), "Saved again: the same tempo lane");
        }
    }
    if(failures > 0) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << "Tempo wander passed: points per period, range, seeds, closed loops, dips, the lane's range, saved once drawn.\n";
    return 0;
}
'''

if __name__ == '__main__':
    sources = [str(p) for p in (native.ADDON / 'src').rglob('*.cpp')]
    sources += ['src/Managers/ofxOceanodeScheduling.cpp', 'src/Controls/ofxOceanodeBaseController.cpp']
    includes = [native.ADDON / 'src', *sorted({p.parent for p in (native.ADDON / 'src').rglob('*.h')})]
    native.fixture.main(extra_sources=sources, extra_includes=includes)
