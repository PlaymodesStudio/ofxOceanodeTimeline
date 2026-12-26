#!/usr/bin/env python3
"""The Harmony track drawn as it plays: Markov regions and Variation.

Real timeline and nodes (core's native headless fixture).

- A Markov region draws its chords from its states (a chord, a numeral in the
  key, a scale, or a function: Ton / Sub / Dom), each for its length or the
  region's step, the next drawn from the state's weights; numerals follow the
  key, chords stay; a state may be moved (steps along the key for a numeral,
  semitones for a chord) or inverted by chance. Its first chord keeps the
  region's index in the sounding copy, the rest come after the written ones.
- Variation over the chords as they play: random transpose, random inversion
  and a transposition sequencer, each every N chords, beats or loop passes; a
  chromatic move takes the keys with it.
- The seed: above 0 the same draws every pass; 0 anew each pass (and each
  generation). sounding() is the reference draw (pass 0 of generation 0).
- Saved, loaded and undone with the timeline.
- What follows plays the pass: a Follow lane is re-pitched as it plays (its
  stored notes stay), a Global Pitch follower takes the drawn chord.
"""
import attachment_regression as native

native.fixture.CASES = r'''
#include "ofxOceanodeTimeline.h"
#include "Timeline/ofxOceanodeTimelineHarmony.h"
class FakeGlobalPitch : public ofxOceanodeNodeModel {
public:
    FakeGlobalPitch() : ofxOceanodeNodeModel("Global Pitch") {}
    ofParameter<int> root;
    ofParameter<std::vector<float>> scale;
    ofParameter<bool> bypass;
    void setup() override {
        addParameterDropdown(root, "Scale Root", 0, {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"});
        addParameter(scale.set("Scale", {0, 2, 4, 5, 7, 9, 11}, {0}, {11}));
        addParameter(bypass.set("Scale Bypass", true));
    }
};

static int failures = 0;
static void check(bool condition, const std::string& message) {
    if(!condition) { std::cerr << "FAIL: " << message << "\n"; ++failures; }
}
namespace theory = ofxOceanodeTimelineHarmonyTheory;
static theory::ChordData chordOf(const char* text, double beat, double length) {
    harmonybox::Chord c;
    harmonybox::parseChord(text, c);
    return theory::fromChord(c, beat, length);
}
static theory::ChordData markovOf(double beat, double length, double step, std::vector<std::string> texts, bool inOrder) {
    theory::ChordData region;
    region.beat = beat; region.length = length;
    ofxOceanodeTimelineHarmonyMarkov m;
    m.step = step;
    const size_t n = texts.size();
    for(size_t a = 0; a < n; ++a) {
        ofxOceanodeTimelineHarmonyMarkovState st;
        st.text = texts[a];
        st.start = a == 0 ? 1.0f : 0.0f;
        st.weights.assign(n, inOrder ? 0.0f : 1.0f);
        if(inOrder) st.weights[(a + 1) % n] = 1.0f;
        m.states.push_back(st);
    }
    region.markov = {m};
    return region;
}
// The chords as they sound, in beat order, named in the key there.
static std::vector<std::string> names(const theory::Data& s) {
    std::vector<size_t> order;
    for(size_t i = 0; i < s.chords.size(); ++i) if(s.chords[i].length > 1e-9) order.push_back(i);
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return s.chords[a].beat < s.chords[b].beat; });
    std::vector<std::string> out;
    for(size_t i : order) out.push_back(theory::symbol(s.chords[i], theory::keyAt(s, s.chords[i].beat)));
    return out;
}
static std::string joined(const std::vector<std::string>& v) {
    std::string out;
    for(const auto& x : v) out += (out.empty() ? "" : " ") + x;
    return out;
}
static theory::Data drawn(const theory::Data& h, theory::Roll roll = {}) {
    theory::Data scratch;
    return theory::soundingAt(h, scratch, roll);
}

int main(int, char**) {
    ofDisableDataPath(); ofSeedRandom();
    auto window = std::make_shared<ofAppNoWindow>(); ofGetMainLoop()->setCurrentWindow(window);
    auto registry = std::make_shared<ofxOceanodeNodeRegistry>();
    registry->registerModel<FakeGlobalPitch>("Test");
    auto types = std::make_shared<ofxOceanodeTypesRegistry>();
    auto owner = std::make_shared<ofxOceanodeContainer>(registry, types); owner->setCanvasID("Canvas");
    auto& model = ofxOceanodeTimeline::attach(*owner);
    const auto ref = model.addTimeline("", "Timeline 1");
    model.setEditTarget(ref);
    model.setSchedulingEnabled(false);

    // ---- Markov regions.
    {
        theory::Data h;
        h.keys = {{0.0, 0, 0}};   // C major
        h.chords = {chordOf("Am", 16.0, 4.0), markovOf(0.0, 16.0, 4.0, {"I", "IV", "V"}, true)};
        check(h.live() && !h.transformed(), "A Markov region: drawn as it plays");
        const auto s = drawn(h);
        check(joined(names(s)) == "C F G C Am", "In order from the first state: I IV V I (then the written Am): " + joined(names(s)));
        check(s.chords.size() == 5 && s.chords[1].drawnFrom == 1 && s.chords[1].beat == 0.0 && theory::symbol(s.chords[0], theory::keyAt(s, 16.0)) == "Am",
              "Its first chord keeps the region's index; the written one keeps its own");
        bool appended = s.chords.size() == 5;
        for(size_t i = 2; i < s.chords.size(); ++i) appended &= s.chords[i].drawnFrom == 1;
        check(appended, "The rest of the drawn chords come after the written ones");
        check(theory::chordAt(s, 9.0) != nullptr && theory::symbol(*theory::chordAt(s, 9.0), theory::keyAt(s, 9.0)) == "G", "The chord at a beat: drawn");
        // Numerals follow the key; chords stay.
        auto g = h;
        theory::putKey(g, 0.0, 7, 0);
        check(joined(names(drawn(g))) == "G C D G Am", "Numerals follow the key (G major): " + joined(names(drawn(g))));
        auto a = h;
        a.chords[1].markov.front().states[1].text = "Dm7";
        theory::putKey(a, 0.0, 7, 0);
        check(joined(names(drawn(a))) == "G Dm7 D G Am", "A chord stays as written: " + joined(names(drawn(a))));
        // Lengths: a state's own, else the step; the last cut at the region's end.
        auto l = h;
        l.chords[1].markov.front().states[1].length = 8.0;
        auto ls = drawn(l);
        check(joined(names(ls)) == "C F G Am", "A state's own length (IV for 8 beats): " + joined(names(ls)));
        auto t = h;
        t.chords[1].length = 10.0;
        auto ts = drawn(t);
        bool cut = false;
        for(const auto& c : ts.chords) if(c.drawnFrom == 1 && std::abs(c.beat - 8.0) < 1e-9) cut = std::abs(c.length - 2.0) < 1e-9;
        check(cut && joined(names(ts)) == "C F G Am", "The last chord cut at the region's end");
        // A row of zeros: to the next state.
        auto z = h;
        for(auto& st : z.chords[1].markov.front().states) st.weights.assign(3, 0.0f);
        check(joined(names(drawn(z))) == "C F G C Am", "No weights: the next state");
        // Functions of the key.
        auto f = h;
        f.chords[1] = markovOf(0.0, 64.0, 4.0, {"Dom", "Dom7", "Ton", "Sub"}, true);
        bool functions = true;
        for(const auto& c : drawn(f).chords) {
            if(c.drawnFrom != 1) continue;
            const int root = c.root;
            const std::string& q = c.quality;
            const double k = std::fmod(c.beat / 4.0, 4.0);
            if(k < 0.5) functions &= (root == 7 && q.empty()) || (root == 11 && q == "dim");
            else if(k < 1.5) functions &= (root == 7 && q == "7") || (root == 11 && q == "m7b5");
            else if(k < 2.5) functions &= (root == 0 && q.empty()) || (root == 4 && q == "m") || (root == 9 && q == "m");
            else functions &= (root == 2 && q == "m") || (root == 5 && q.empty());
        }
        check(functions, "Ton / Sub / Dom (Dom7): one of the key's chords for it");
        // A state moved: steps along the key for a numeral, semitones for a chord.
        auto mv = h;
        mv.chords[1] = markovOf(0.0, 32.0, 4.0, {"I"}, true);
        mv.chords[1].markov.front().states[0].transposeChance = 1.0f;
        mv.chords[1].markov.front().states[0].transposeRange = 2;
        mv.chords[1].markov.front().states[0].transposeQuantize = 2;
        bool along = true;
        for(const auto& c : drawn(mv).chords) if(c.drawnFrom == 1) along &= c.root == 4 || c.root == 9;   // iii or vi
        check(along, "A numeral moved +-2 steps along the key: Em or Am");
        mv.chords[1].markov.front().states[0].text = "C";
        mv.chords[1].markov.front().states[0].transposeRange = 7;
        mv.chords[1].markov.front().states[0].transposeQuantize = 7;
        bool fifths = true;
        for(const auto& c : drawn(mv).chords) if(c.drawnFrom == 1) fifths &= (c.root == 5 || c.root == 7) && c.quality.empty();
        check(fifths, "A chord moved +-7 semitones by 7: F or G, still major");
        auto inv = h;
        inv.chords[1] = markovOf(0.0, 8.0, 4.0, {"C"}, true);
        inv.chords[1].markov.front().states[0].inversionChance = 1.0f;
        inv.chords[1].markov.front().states[0].inversionRange = 1;
        bool thirds = true;
        for(const auto& c : drawn(inv).chords) if(c.drawnFrom == 1) thirds &= c.bass == 4;
        check(thirds, "Inverted by chance: its third in the bass (C/E)");
        // The seed: above 0 the same every pass; 0 anew each pass.
        auto r = h;
        r.chords[1] = markovOf(0.0, 32.0, 4.0, {"I", "IV", "V", "vi"}, false);
        r.seed = 7;
        const auto fixed = joined(names(drawn(r, {0, 0, 0})));
        check(fixed == joined(names(drawn(r, {5, 3, 99}))), "Seed set: the same draws every pass and generation");
        r.seed = 8;
        bool other = false;
        for(int seed = 8; seed < 20 && !other; ++seed) { r.seed = seed; other = joined(names(drawn(r))) != fixed; }
        check(other, "Another seed: other draws");
        r.seed = 0;
        const auto pass1 = joined(names(drawn(r, {1, 1, 42})));
        check(pass1 == joined(names(drawn(r, {1, 1, 42}))), "Live: the same pass draws the same (the scheduler's look ahead and the frame agree)");
        bool changes = false;
        for(uint64_t pass = 2; pass < 20 && !changes; ++pass) changes = joined(names(drawn(r, {pass, 1, 42}))) != pass1;
        check(changes, "Live: another pass draws anew");
        theory::Data scratchA, scratchB;
        check(joined(names(theory::sounding(r, scratchA))) == joined(names(theory::soundingAt(r, scratchB, theory::Roll{}))),
              "sounding() is the reference draw (pass 0 of generation 0)");
        // Knobs on top of the draw.
        auto k = h;
        k.transpose = 2;
        check(joined(names(drawn(k))) == "D G A D Bm", "Transpose on top of the draw: " + joined(names(drawn(k))));
        // Written over: a chord typed over the region cuts it.
        auto w = h;
        theory::putChord(w, chordOf("Em", 4.0, 4.0));
        bool split = false;
        for(const auto& c : w.chords) if(c.isMarkov() && std::abs(c.beat) < 1e-9) split = std::abs(c.length - 4.0) < 1e-9;
        check(split, "A chord written over a region cuts it, as any region");
    }

    // ---- Variation.
    {
        theory::Data h;
        h.keys = {{0.0, 0, 0}};
        h.chords = {chordOf("C", 0, 4), chordOf("F", 4, 4), chordOf("G7", 8, 4), chordOf("Am", 12, 4)};
        h.variation.sequence = {5};
        h.variation.sequenceUnit = 0;
        h.variation.sequenceEvery = 1.0;
        h.variation.sequenceModulo = 12;
        check(h.live(), "Variation on: drawn as it plays");
        const auto s = drawn(h);
        check(joined(names(s)) == "C Bb F7 Cm", "Sequencer +5 a chord (wraps at 12): C Bb F7 Cm (" + joined(names(s)) + ")");
        check(theory::keyAt(s, 5.0).tonic == 5 && theory::keyAt(s, 13.0).tonic == 3 && theory::keyAt(s, 1.0).tonic == 0,
              "A chromatic move takes the key with it (the numerals stay)");
        check(theory::roman(s.chords[1], theory::keyAt(s, 4.0)) == "IV", "F moved to Bb still reads IV in its moved key");
        auto every2 = h;
        every2.variation.sequenceEvery = 2.0;
        check(joined(names(drawn(every2))) == "C F C7 Dm", "Every 2 chords: " + joined(names(drawn(every2))));
        auto beats = h;
        beats.variation.sequenceUnit = 1;
        beats.variation.sequenceEvery = 8.0;
        check(joined(names(drawn(beats))) == "C F C7 Dm", "Every 8 beats: " + joined(names(drawn(beats))));
        auto passes = h;
        passes.variation.sequence = {7};
        passes.variation.sequenceUnit = 2;
        passes.seed = 3;
        check(joined(names(drawn(passes, {0, 0, 0}))) == "C F G7 Am", "Counting passes: nothing in pass 0");
        check(joined(names(drawn(passes, {2, 0, 0}))) == "D G A7 Bm", "Pass 2: +14, wrapped: +2 (" + joined(names(drawn(passes, {2, 0, 0}))) + ")");
        auto diatonic = h;
        diatonic.variation.sequence = {1};
        diatonic.variation.sequenceDiatonic = true;
        diatonic.variation.sequenceModulo = 0;
        {
            const auto ds = drawn(diatonic);
            check(ds.chords[0].root == 0 && ds.chords[1].root == 7 && ds.chords[1].quality.empty() && ds.chords[2].root == 11 &&
                  ds.chords[2].quality == "m7b5" && ds.chords[3].root == 2 && ds.chords[3].quality == "m",
                  "Along the key: +1 step a chord: C, F->G, G7->Bm7b5, Am->Dm (" + joined(names(ds)) + ")");
        }
        check(theory::keyAt(drawn(diatonic), 13.0).tonic == 0, "Along the key: the key stays");
        // Random transpose: by chance, within the range, by the quantize.
        auto rnd = h;
        rnd.variation.sequence.clear();
        rnd.variation.transposeChance = 1.0f;
        rnd.variation.transposeRange = 7;
        rnd.variation.transposeQuantize = 7;
        rnd.seed = 5;
        const auto rs = drawn(rnd);
        bool byFifths = true;
        const int written[4] = {0, 5, 7, 9};
        for(size_t i = 0; i < 4; ++i) {
            const int d = harmonybox::pc(rs.chords[i].root - written[i]);
            byFifths &= d == 5 || d == 7;
        }
        check(byFifths, "Random transpose +-7 by 7: each chord a fifth up or down");
        check(joined(names(rs)) == joined(names(drawn(rnd, {4, 9, 1}))), "Seed set: the same every pass");
        rnd.variation.transposeChance = 0.0f;
        check(!rnd.live() && joined(names(drawn(rnd))) == "C F G7 Am", "Chance 0: off");
        auto invert = h;
        invert.variation.sequence.clear();
        invert.variation.inversionChance = 1.0f;
        invert.variation.inversionRange = 1;
        const auto is = drawn(invert);
        check(is.chords[0].bass == 4 && is.chords[1].bass == 9, "Random inversion: the third in the bass");
        // On top of a Markov region's draw too.
        auto both = h;
        both.chords = {markovOf(0.0, 8.0, 4.0, {"I", "V"}, true)};
        both.variation.sequence = {2};
        both.variation.sequenceUnit = 0;
        check(joined(names(drawn(both))) == "C A", "Variation over drawn chords: C, G+2 = A (" + joined(names(drawn(both))) + ")");
    }

    // ---- Saved, loaded, undone.
    auto* sequence = model.timelineFor(ref);
    {
        auto& h = sequence->harmony;
        h.shown = true;
        h.keys = {{0.0, 5, 5}};
        h.chords = {markovOf(0.0, 16.0, 4.0, {"i", "iv", "Eb", "Dom7"}, false)};
        auto& st = h.chords[0].markov.front().states[2];
        st.length = 2.0; st.start = 0.5f; st.transposeChance = 0.25f; st.transposeRange = 7; st.transposeQuantize = 7;
        st.inversionChance = 0.5f; st.inversionRange = 2;
        h.seed = 12;
        h.variation.transposeChance = 0.5f; h.variation.transposeRange = 2; h.variation.transposeDiatonic = true;
        h.variation.transposeUnit = 1; h.variation.transposeEvery = 8.0;
        h.variation.inversionChance = 0.3f; h.variation.inversionRange = 1; h.variation.inversionUnit = 2; h.variation.inversionEvery = 2.0;
        h.variation.sequence = {5, -2}; h.variation.sequenceUnit = 0; h.variation.sequenceEvery = 3.0; h.variation.sequenceModulo = 7;
        h.variation.sequenceDiatonic = true;
        const auto before = joined(names(drawn(h)));
        const auto saved = model.toJson();
        model.clear();
        model.fromJson(saved);
        sequence = model.timelineFor(model.timelinesOfCanvas("").front());
        const auto& l = sequence->harmony;
        check(l.chords.size() == 1 && l.chords[0].isMarkov() && l.chords[0].markov.front().states.size() == 4 && l.chords[0].markov.front().step == 4.0,
              "A Markov region saved and loaded");
        if(l.chords.size() == 1 && l.chords[0].isMarkov() && l.chords[0].markov.front().states.size() == 4) {
            const auto& ls = l.chords[0].markov.front().states[2];
            check(ls.text == "Eb" && ls.length == 2.0 && ls.start == 0.5f && ls.transposeChance == 0.25f && ls.transposeRange == 7 &&
                  ls.transposeQuantize == 7 && ls.inversionChance == 0.5f && ls.inversionRange == 2 && ls.weights.size() == 4,
                  "Its states saved and loaded");
        }
        const auto& v = l.variation;
        check(l.seed == 12 && v.transposeChance == 0.5f && v.transposeRange == 2 && v.transposeDiatonic && v.transposeUnit == 1 &&
              v.transposeEvery == 8.0 && v.inversionChance == 0.3f && v.inversionRange == 1 && v.inversionUnit == 2 && v.inversionEvery == 2.0 &&
              v.sequence == std::vector<int>({5, -2}) && v.sequenceUnit == 0 && v.sequenceEvery == 3.0 && v.sequenceModulo == 7 && v.sequenceDiatonic,
              "Variation and the seed saved and loaded");
        check(joined(names(drawn(l))) == before, "Loaded, it draws the same: " + before);
        model.beginTimelineEdit(*sequence);
        sequence->harmony.chords[0].markov.front().states[0].text = "VI";
        sequence->harmony.variation.sequence.clear();
        model.endTimelineEdit(*sequence);
        check(model.undoTimelineEdit(*sequence) && sequence->harmony.chords[0].markov.front().states[0].text == "i" &&
              sequence->harmony.variation.sequence.size() == 2, "Undone with the timeline");
        ofxOceanodeTimelineHarmony fresh;
        check(fresh.empty() && !fresh.live(), "A new harmony: nothing drawn, nothing saved");
        fresh.seed = 3;
        check(!fresh.empty(), "A seed alone is saved");
    }

    // ---- What follows plays the pass.
    {
        auto& h = sequence->harmony;
        h = {};
        h.shown = true;
        h.keys = {{0.0, 0, 0}};
        h.chords = {chordOf("C", 0, 4), chordOf("F", 4, 4)};
        auto& node = owner->createNode(std::make_unique<FakeGlobalPitch>(), 1);
        auto& gp = static_cast<FakeGlobalPitch&>(node.getNodeModel());
        ofxOceanodeTimelineInstrument instrument;
        instrument.pitch = &static_cast<ofxOceanodeAbstractParameter&>(gp.getParameterGroup().get("Scale"));
        instrument.gate = &static_cast<ofxOceanodeAbstractParameter&>(gp.getParameterGroup().get("Scale"));
        instrument.voices = 3;
        std::string clip, laneId;
        const auto pad = model.createInstrumentTrack(*sequence, "Pad", instrument, 0.0, 8.0, &clip, &laneId);
        auto lane = [&]() { return model.getLane(*sequence, pad, clip, laneId); };
        lane()->pianoHarmony = 3;
        lane()->pianoNotes = {{4.0, 4.0, 65, 0.8f, 1.0f}, {4.0, 4.0, 69, 0.8f, 1.0f}, {4.0, 4.0, 72, 0.8f, 1.0f}};
        model.reharmonize(*sequence);
        auto stored = [&]() { std::vector<int> p; for(const auto& n : lane()->pianoNotes) p.push_back(n.pitch); return p; };
        check(stored() == std::vector<int>({65, 69, 72}), "Placed over F");
        std::vector<ofxOceanodeTimelinePianoNote> played;
        check(!model.pianoRepeatNotes(pad, clip, laneId, 0, played), "A written harmony: the lane plays its notes as stored");
        // Variation on: the second chord +2 (G): the lane plays G B D, its notes stay F A C.
        h.seed = 1;
        h.variation.sequence = {2};
        h.variation.sequenceUnit = 0;
        check(model.pianoRepeatNotes(pad, clip, laneId, 0, played) && played.size() == 3, "Drawn as it plays: the lane plays each pass's notes");
        std::vector<int> heard;
        for(const auto& n : played) heard.push_back(n.pitch);
        check(heard == std::vector<int>({67, 71, 74}), "Re-pitched to G B D as it plays (" + ofToString(heard.empty() ? -1 : heard[0]) + ")");
        check(stored() == std::vector<int>({65, 69, 72}), "Its stored notes stay (no edit, no undo step)");
        // Live: the notes the pass plays are those of the harmony drawn for it.
        h.seed = 0;
        h.variation.sequence.clear();
        h.variation.transposeChance = 1.0f;
        h.variation.transposeRange = 7;
        h.variation.transposeQuantize = 7;
        theory::Data scratch;
        const auto& now = theory::soundingAt(h, scratch, theory::rollOf(model.playContextOf(ref)));
        played.clear();
        check(model.pianoRepeatNotes(pad, clip, laneId, 0, played) && played.size() == 3, "Live: played per pass");
        const auto* chord = theory::chordAt(now, 5.0);
        check(chord != nullptr && !played.empty() && harmonybox::pc(played[0].pitch) == harmonybox::pc(chord->root),
              "Live: the lane plays the chord this pass drew");
        h.variation = {};
        h.seed = 0;
        // A Global Pitch follower takes the drawn chord at the playhead.
        h.chords = {markovOf(0.0, 8.0, 4.0, {"V"}, true)};
        const auto nodes = model.globalPitchNodes();
        check(!nodes.empty(), "A Global Pitch node");
        if(!nodes.empty()) {
            h.followers = {nodes.front().first};
            h.follow = 2;
            owner->getTransport()->seekToBeat(1.0);
            model.update();
            model.applyHarmonyFollowers();
            check(gp.root.get() == 7 && gp.scale.get() == std::vector<float>({0, 4, 7}), "The follower takes the drawn chord: G");
            h.followers.clear();
        }
    }

    if(failures > 0) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << "Harmony drawn as it plays passed: Markov regions (states, numerals and chords, lengths, functions, moves, seed), "
                 "Variation (sequencer, random transpose and inversion, units, keys), save/load, undo, a Follow lane and Global Pitch play the pass.\n";
}
'''

if __name__ == '__main__':
    sources = [str(p) for p in (native.ADDON / 'src').rglob('*.cpp')]
    sources += ['src/Managers/ofxOceanodeScheduling.cpp', 'src/Controls/ofxOceanodeBaseController.cpp']
    includes = [native.ADDON / 'src', *sorted({p.parent for p in (native.ADDON / 'src').rglob('*.h')})]
    native.fixture.main(extra_sources=sources, extra_includes=includes)
