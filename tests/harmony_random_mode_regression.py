#!/usr/bin/env python3
"""Harmony track Variation: Random mode, and a random transpose that accumulates.

Real timeline and nodes (core's native headless fixture).

- Random mode: each period (every N chords, bars or passes) the key's mode is
  drawn from a list, on the same tonic; the chords move with it degree by
  degree (written ones, a Markov region's, scale stacks, scale regions) and
  the sounding key carries the mode, so what follows the chord's tones or its
  scale follows. The written chords and keys stay.
- Random transpose: up only or down only; Accumulate adds each move to where
  the moves before it left the harmony, from the start of the pass.
- The seed: above 0 the same every pass; 0 anew each pass.
- Saved only when set, loaded, undone with the timeline.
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

    const int PHRYGIAN = harmonybox::MODE_PHRYGIAN, LYDIAN = harmonybox::MODE_LYDIAN, MINOR = harmonybox::MODE_MINOR;
    // ---- One chord in another mode.
    {
        check(theory::remodePitch(cMajor, PHRYGIAN, 64) == 63 && theory::remodePitch(cMajor, PHRYGIAN, 60) == 60 && theory::remodePitch(cMajor, LYDIAN, 65) == 66,
              "A note is the same degree of the other mode");
        check(theory::remodePitch(cMajor, PHRYGIAN, 61) == 61 && theory::remodePitch(cMajor, PHRYGIAN, 66) == 66, "A borrowed note keeps its distance above its degree");
        const auto iii = theory::remodeChord(chordOf("Em", 0.0, 4.0), cMajor, PHRYGIAN);
        check(iii.root == 3 && pcsOf(iii) == Ints({3, 7, 10}) && iii.quality == "", "C major's Em is C phrygian's Eb (" + theory::symbol(iii, cMajor) + ")");
        const auto v7 = theory::remodeChord(chordOf("G7", 0.0, 4.0), cMajor, MINOR);
        check(theory::symbol(v7, cMajor) == "Gm7", "G7 in C minor: Gm7 (" + theory::symbol(v7, cMajor) + ")");
        const auto slash = theory::remodeChord(chordOf("C/E", 0.0, 4.0), cMajor, MINOR);
        check(slash.root == 0 && slash.bass == 3, "A slash bass moves too: Cm/Eb");
        const auto stack = theory::remodeChord(region("I:stack4x3", cMajor, 0.0, 4.0), cMajor, LYDIAN);
        check(stack.isStack() && stack.root == 0 && stack.intervals == Ints({0, 6, 11, 16}), "A stack stays a stack, in the new mode: C F# B E (" + text(stack.intervals) + ")");
        const auto scale = theory::remodeChord(region("D dorian", cMajor, 0.0, 4.0), cMajor, MINOR);
        check(scale.scale && scale.root == 2 && scale.quality == "locrian", "A scale region takes the mode's notes from its degree: D locrian (" + scale.quality + ")");
        const auto same = theory::remodeChord(chordOf("Am7", 0.0, 4.0), cMajor, harmonybox::MODE_MAJOR);
        check(same.root == 9 && same.quality == "m7", "The same mode: as written");
    }
    // ---- Random mode over the chords as they play.
    theory::Data written;
    written.keys = {{0.0, 0, 0}};
    for(int i = 0; i < 16; ++i) written.chords.push_back(chordOf(i % 4 == 0 ? "C" : i % 4 == 1 ? "F" : i % 4 == 2 ? "G" : "Am", i * 4.0, 4.0));
    {
        auto h = written;
        check(!h.live(), "Written chords: not drawn");
        h.seed = 1;
        h.variation.modes = {PHRYGIAN};
        check(h.live() && h.variation.on() && !h.variation.defaults() && !h.empty(), "A list of modes: drawn as it plays");
        const auto s = drawn(h);
        const auto chords = ordered(s);
        check(chords.size() == 16 && pcsOf(chords[0]) == Ints({0, 3, 7}) && pcsOf(chords[1]) == Ints({0, 5, 8}) && pcsOf(chords[2]) == Ints({1, 7, 10}) &&
              pcsOf(chords[3]) == Ints({0, 3, 8}), "One mode, phrygian: Cm Fm Gdim Ab");
        check(theory::keyAt(s, 1.0).mode == PHRYGIAN && theory::keyAt(s, 1.0).tonic == 0 && theory::keyAt(s, 40.0).mode == PHRYGIAN, "The sounding key carries the mode, on the same tonic");
        int root = -1;
        check(theory::followSteps(s, 1.0, 1, root) == Ints({0, 1, 3, 5, 7, 8, 10}) && root == 0, "A lane following the scale takes C phrygian");
        check(theory::followSteps(s, 1.0, 0, root) == Ints({0, 3, 7}), "One following the chord takes Cm");
        check(h.keys.size() == 1 && h.keys[0].mode == 0 && theory::toChord(h.chords[0]).quality == "" && h.chords.size() == 16, "The written harmony stays");
        h.variation.modes = {harmonybox::MODE_MAJOR};
        check(pcsOf(ordered(drawn(h))[3]) == Ints({0, 4, 9}), "The key's own mode: the chords as written");
    }
    {
        auto h = written;
        h.seed = 5;
        h.variation.modes = {harmonybox::MODE_MAJOR, harmonybox::MODE_DORIAN, PHRYGIAN, LYDIAN, harmonybox::MODE_MIXOLYDIAN, MINOR, harmonybox::MODE_LOCRIAN};
        const auto s = drawn(h);
        const auto chords = ordered(s);
        std::set<int> modes;
        bool inList = true, inScale = true, tonic = true;
        for(const auto& c : chords) {
            const auto key = theory::keyAt(s, c.beat + 0.5);
            modes.insert(key.mode);
            inList &= std::find(h.variation.modes.begin(), h.variation.modes.end(), key.mode) != h.variation.modes.end();
            tonic &= key.tonic == 0;
            const auto scale = key.scale();
            for(int p : pcsOf(c)) inScale &= std::find(scale.begin(), scale.end(), p) != scale.end();
        }
        check(inList && tonic, "Each chord's mode is one of the list, on the same tonic");
        check(inScale, "Each chord's notes are in its mode");
        check(modes.size() >= 3, "Another mode from chord to chord (" + std::to_string(modes.size()) + " in 16)");
        auto again = drawn(h);
        bool same = true;
        for(size_t i = 0; i < chords.size(); ++i) same &= pcsOf(ordered(again)[i]) == pcsOf(chords[i]);
        check(same, "A seed above 0: the same draws again");
        theory::Roll later; later.pass = 3;
        bool samePass = true;
        const auto third = ordered(drawn(h, later));
        for(size_t i = 0; i < chords.size(); ++i) samePass &= pcsOf(third[i]) == pcsOf(chords[i]);
        check(samePass, "And in every pass");
        h.seed = 0;
        theory::Roll a, b; a.salt = 7; b.salt = 7; b.pass = 1;
        std::string first, second;
        for(const auto& c : ordered(drawn(h, a))) first += text(pcsOf(c)) + "|";
        for(const auto& c : ordered(drawn(h, b))) second += text(pcsOf(c)) + "|";
        check(first != second, "Seed 0: another draw each pass");
        h.seed = 5;
        // Every 2 chords, every 2 bars (8 beats), every pass.
        h.variation.modeEvery = 2.0;
        const auto pairs = drawn(h);
        bool paired = true;
        for(int i = 0; i < 16; i += 2) paired &= theory::keyAt(pairs, i * 4.0 + 1.0).mode == theory::keyAt(pairs, i * 4.0 + 5.0).mode;
        check(paired, "Every 2 chords: two chords to a mode");
        h.variation.modeUnit = 1; h.variation.modeEvery = 16.0;
        const auto bars = drawn(h);
        bool fours = true;
        for(int i = 0; i < 16; i += 4) {
            for(int j = 1; j < 4; ++j) fours &= theory::keyAt(bars, i * 4.0 + 1.0).mode == theory::keyAt(bars, (i + j) * 4.0 + 1.0).mode;
        }
        check(fours, "Every 16 beats: four chords to a mode");
        h.variation.modeUnit = 2; h.variation.modeEvery = 1.0;
        check(theory::countsPasses(h), "Counted in passes");
        std::set<int> perPass;
        bool whole = true;
        for(uint64_t pass = 0; pass < 12; ++pass) {
            theory::Roll roll; roll.pass = pass;
            const auto p = drawn(h, roll);
            perPass.insert(theory::keyAt(p, 1.0).mode);
            whole &= theory::keyAt(p, 1.0).mode == theory::keyAt(p, 61.0).mode;
        }
        check(whole && perPass.size() >= 3, "Every pass: one mode for the whole pass, another the next");
    }
    // A Markov region's numerals and stacks, in the drawn mode.
    {
        theory::Data h;
        h.keys = {{0.0, 0, 0}};
        h.chords = {markovOf(0.0, 16.0, 4.0, {"I:stack4x3", "IV"})};
        h.seed = 2;
        h.variation.modes = {MINOR};
        const auto chords = ordered(drawn(h));
        check(chords.size() == 4 && chords[0].isStack() && chords[0].intervals == Ints({0, 5, 10, 15}) && pcsOf(chords[1]) == Ints({0, 5, 8}),
              "A Markov region's steps are drawn, then take the mode: C F Bb Eb, then Fm");
    }
    // ---- Random transpose: its direction, and Accumulate.
    {
        theory::Data h;
        h.keys = {{0.0, 0, 0}};
        for(int i = 0; i < 16; ++i) h.chords.push_back(chordOf("C", i * 4.0, 4.0));
        h.seed = 3;
        auto& v = h.variation;
        v.transposeChance = 1.0f; v.transposeRange = 7; v.transposeQuantize = 7;
        auto roots = [&](const theory::Data& s) { Ints out; for(const auto& c : ordered(s)) out.push_back(c.root); return out; };
        std::set<int> both;
        for(int r : roots(drawn(h))) both.insert(r);
        check(both == std::set<int>({5, 7}), "Up or down: a fifth up or a fifth down");
        v.transposeDirection = 1;
        check(roots(drawn(h)) == Ints(16, 7), "Up only: always G");
        v.transposeDirection = 2;
        check(roots(drawn(h)) == Ints(16, 5), "Down only: always F");
        v.transposeDirection = 1;
        v.transposeAccumulate = true;
        const auto circle = drawn(h);
        Ints expected;
        for(int i = 0; i < 16; ++i) expected.push_back((7 * (i + 1)) % 12);
        check(roots(circle) == expected, "Accumulate: round the circle of fifths (" + text(roots(circle)) + ")");
        bool keys = true;
        for(int i = 0; i < 16; ++i) keys &= theory::keyAt(circle, i * 4.0 + 1.0).tonic == expected[static_cast<size_t>(i)] && theory::keyAt(circle, i * 4.0 + 1.0).mode == 0;
        check(keys, "The keys go with it");
        v.transposeChance = 0.5f;
        const auto some = roots(drawn(h));
        bool steps = true;
        int stays = 0, moves = 0, at = 0;
        for(int r : some) {
            const int step = harmonybox::pc(r - at);
            steps &= step == 0 || step == 7;
            (step == 0 ? stays : moves) += 1;
            at = r;
        }
        check(steps && stays > 0 && moves > 0, "With a chance: it stays where the last move left it, or goes a fifth on (" + text(some) + ")");
        theory::Roll later; later.pass = 5;
        check(roots(drawn(h, later)) == some, "It starts over with each pass (a seed above 0: the same walk)");
        v.transposeUnit = 1; v.transposeEvery = 8.0;
        const auto byBars = roots(drawn(h));
        bool held = true;
        for(int i = 0; i < 16; i += 2) held &= byBars[static_cast<size_t>(i)] == byBars[static_cast<size_t>(i + 1)];
        check(held, "Every 8 beats: two chords share each move");
        v.transposeUnit = 2; v.transposeEvery = 1.0; v.transposeChance = 1.0f;
        bool passes = true;
        for(uint64_t pass = 0; pass < 6; ++pass) {
            theory::Roll roll; roll.pass = pass;
            passes &= roots(drawn(h, roll)) == Ints(16, static_cast<int>((7 * (pass + 1)) % 12));
        }
        check(passes, "Counted in passes: a fifth further each pass");
        // With the mode: both at once.
        v.transposeUnit = 0;
        v.modes = {PHRYGIAN};
        const auto both2 = drawn(h);
        check(theory::keyAt(both2, 1.0).tonic == 7 && theory::keyAt(both2, 1.0).mode == PHRYGIAN && pcsOf(ordered(both2)[0]) == Ints({2, 7, 10}),
              "Mode and move together: C in C major plays as Gm in G phrygian");
    }
    // ---- Saved only when set, loaded, undone.
    {
        auto& h = sequence->harmony;
        h = {};
        h.shown = true;
        h.keys = {{0.0, 0, 0}};
        h.chords = {chordOf("C", 0.0, 4.0), chordOf("F", 4.0, 4.0)};
        h.variation.transposeChance = 0.25f; h.variation.transposeRange = 7; h.variation.transposeQuantize = 7;
        const std::string plain = model.toJson().dump();
        check(plain.find("transposeAccumulate") == std::string::npos && plain.find("transposeDirection") == std::string::npos && plain.find("\"modes\"") == std::string::npos,
              "A Variation without them is saved as before");
        h.variation.transposeAccumulate = true; h.variation.transposeDirection = 1;
        h.variation.modes = {0, 2, 6}; h.variation.modeUnit = 1; h.variation.modeEvery = 32.0;
        h.seed = 9;
        const auto before = drawn(h);
        const auto saved = model.toJson();
        model.clear();
        model.fromJson(saved);
        sequence = model.timelineFor(model.timelinesOfCanvas("").front());
        const auto& v = sequence->harmony.variation;
        check(v.transposeAccumulate && v.transposeDirection == 1 && v.modes == Ints({0, 2, 6}) && v.modeUnit == 1 && v.modeEvery == 32.0, "Saved and loaded");
        {
            const auto again = model.toJson();
            const ofJson* first = nullptr;
            const ofJson* second = nullptr;
            for(const auto& t : saved["timelines"]) if(t.contains("harmony")) first = &t["harmony"];
            for(const auto& t : again["timelines"]) if(t.contains("harmony")) second = &t["harmony"];
            check(first != nullptr && second != nullptr && first->dump() == second->dump(), "Saved again: the same harmony");
        }
        const auto after = drawn(sequence->harmony);
        check(ordered(after).size() == ordered(before).size() && pcsOf(ordered(after)[1]) == pcsOf(ordered(before)[1]) && theory::keyAt(after, 5.0).mode == theory::keyAt(before, 5.0).mode,
              "Loaded, it draws the same");
        ofxOceanodeTimelineHarmony only;
        only.variation.modes = {1};
        check(!only.empty() && only.live(), "Modes alone are a Variation (saved, drawn)");
        model.beginTimelineEdit(*sequence);
        sequence->harmony.variation.modes.clear();
        sequence->harmony.variation.transposeAccumulate = false;
        model.endTimelineEdit(*sequence);
        check(model.undoTimelineEdit(*sequence) && sequence->harmony.variation.modes.size() == 3 && sequence->harmony.variation.transposeAccumulate, "Undone with the timeline");
    }
    // ---- A Follow lane plays the drawn mode.
    {
        auto& h = sequence->harmony;
        h = {};
        h.shown = true;
        h.keys = {{0.0, 0, 0}};
        h.chords = {chordOf("C", 0.0, 8.0)};
        auto& node = owner->createNode(std::make_unique<FakeSynth>(), 1);
        auto& synth = static_cast<FakeSynth&>(node.getNodeModel());
        ofxOceanodeTimelineInstrument instrument;
        instrument.pitch = &static_cast<ofxOceanodeAbstractParameter&>(synth.getParameterGroup().get("Pitch"));
        instrument.gate = &static_cast<ofxOceanodeAbstractParameter&>(synth.getParameterGroup().get("Gate"));
        instrument.voices = 2;
        std::string clip, laneId;
        const auto pad = model.createInstrumentTrack(*sequence, "Pad", instrument, 0.0, 8.0, &clip, &laneId);
        auto lane = [&]() { return model.getLane(*sequence, pad, clip, laneId); };
        lane()->pianoHarmony = 3;
        lane()->pianoNotes = {{0.0, 4.0, 64, 0.8f, 1.0f}, {4.0, 4.0, 67, 0.8f, 1.0f}};
        model.reharmonize(*sequence);
        std::vector<ofxOceanodeTimelinePianoNote> played;
        check(!model.pianoRepeatNotes(pad, clip, laneId, 0, played), "A written harmony: as stored");
        h.seed = 1;
        h.variation.modes = {PHRYGIAN};
        check(model.pianoRepeatNotes(pad, clip, laneId, 0, played) && played.size() == 2 && played[0].pitch == 63 && played[1].pitch == 67,
              "Its third plays the mode's third: Eb (" + std::to_string(played.empty() ? -1 : played[0].pitch) + ")");
        check(lane()->pianoNotes[0].pitch == 64, "Its stored notes stay");
        // (Placed against the written harmony, then the mode drawn again.)
        h.variation.modes.clear();
        lane()->pianoFollowAs = 1;
        for(auto& n : lane()->pianoNotes) n.harmonyRelative = false;
        lane()->pianoNotes[1].pitch = 69;   // (A, the scale's sixth note)
        model.reharmonize(*sequence);
        h.variation.modes = {PHRYGIAN};
        check(model.pianoRepeatNotes(pad, clip, laneId, 0, played) && played.size() == 2 && played[0].pitch == 63 && played[1].pitch == 68,
              "Following the scale: E and A play as Eb and Ab");
    }
    if(failures > 0) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << "Harmony random mode passed: a chord in another mode, Random mode by chords, bars and passes, a Markov region, "
                 "transpose direction and Accumulate, save/load, undo, a Follow lane plays the mode.\n";
    return 0;
}
'''

if __name__ == '__main__':
    sources = [str(p) for p in (native.ADDON / 'src').rglob('*.cpp')]
    sources += ['src/Managers/ofxOceanodeScheduling.cpp', 'src/Controls/ofxOceanodeBaseController.cpp']
    includes = [native.ADDON / 'src', *sorted({p.parent for p in (native.ADDON / 'src').rglob('*.h')})]
    native.fixture.main(extra_sources=sources, extra_includes=includes)
