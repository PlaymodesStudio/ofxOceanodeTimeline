#!/usr/bin/env python3
"""The Harmony track's live knobs: Transpose, Shift, Inversion, Negative.

Real timeline and nodes (core's native headless fixture).

- The chords stay as written; theory::sounding() is how they play, chord i
  of it how chord i sounds, and with no knob turned it is the harmony itself.
- Shift moves each tone along the key's scale (I -> ii, V7 -> vi7), Negative
  mirrors around the key's axis (C -> Cm, G7 -> Dm7b5), Transpose moves chords
  and keys, Inversion puts a chord tone in the bass (a written slash stays).
- What follows plays it: a Global Pitch follower takes the transposed chord,
  a Follow lane's notes move with a knob and back.
- Saved and loaded; a knob is undone with the timeline, the fold (a view)
  is not, and folding never costs the timeline its undo.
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
    ofParameter<float> shiftGlide;
    void setup() override {
        addParameter(shiftGlide.set("Shift Glide", 0.25f, 0.0f, 10.0f));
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
static std::string named(const theory::Data& h, size_t i) {
    return i < h.chords.size() ? theory::symbol(h.chords[i], theory::keyAt(h, h.chords[i].beat)) : std::string("(none)");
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

    // ---- The theory: C F G7 Am in C major.
    theory::Data h;
    h.shown = true;
    h.keys = {{0.0, 0, 0}};
    h.chords = {chordOf("C", 0, 4), chordOf("F", 4, 4), chordOf("G7", 8, 4), chordOf("Am", 12, 4)};
    {
        theory::Data scratch;
        check(&theory::sounding(h, scratch) == &h, "No knob turned: the harmony itself");
    }
    auto heard = [&]() { return theory::soundingCopy(h); };

    h.degreeShift = 1;
    {
        const auto s = heard();
        check(named(s, 0) == "Dm" && named(s, 1) == "G" && named(s, 2) == "Am7" && named(s, 3) == "Bdim",
              "Shift +1: Dm G Am7 Bdim (" + named(s, 0) + " " + named(s, 1) + " " + named(s, 2) + " " + named(s, 3) + ")");
        check(s.chords.size() == h.chords.size() && s.chords[2].beat == 8.0 && s.chords[2].length == 4.0, "Same chords, same beats");
        check(s.keys.size() == 1 && s.keys[0].tonic == 0 && s.keys[0].mode == 0, "Shift leaves the key");
        check(named(h, 0) == "C", "Written stays C");
    }
    h.degreeShift = -1;
    check(named(heard(), 0) == "Bdim", "Shift -1: C becomes Bdim (" + named(heard(), 0) + ")");
    h.degreeShift = 7;
    check(named(heard(), 0) == "C" && named(heard(), 2) == "G7", "Shift 7: an octave, the same chords");
    h.degreeShift = 0;

    h.negative = true;
    {
        const auto s = heard();
        check(named(s, 0) == "Cm", "Negative: C becomes Cm (" + named(s, 0) + ")");
        check(theory::toChord(s.chords[2]).mask() == theory::toChord(chordOf("Dm7b5", 0, 4)).mask() && harmonybox::pc(s.chords[2].root) == 2,
              "Negative: G7 becomes Dm7b5 (" + named(s, 2) + ")");
        check(named(s, 1) == "Gm", "Negative: F becomes Gm (" + named(s, 1) + ")");
        check(s.keys[0].tonic == 0 && s.keys[0].mode == harmonybox::MODE_MINOR, "Negative: C major's key becomes C minor");
    }
    h.negative = false;

    h.transpose = 2;
    {
        const auto s = heard();
        check(named(s, 0) == "D" && named(s, 2) == "A7", "Transpose +2: D, A7 (" + named(s, 0) + " " + named(s, 2) + ")");
        check(s.keys[0].tonic == 2, "Transpose moves the key");
        check(theory::roman(s.chords[2], theory::keyAt(s, 8.0)) == theory::roman(h.chords[2], theory::keyAt(h, 8.0)), "Same numerals in the moved key");
    }
    // Transposed with no key set: the moved C major from 0.
    {
        theory::Data bare = h;
        bare.keys.clear();
        const auto s = theory::soundingCopy(bare);
        check(!s.keys.empty() && s.keys[0].beat == 0.0 && s.keys[0].tonic == 2, "No key, transposed: D major from 0");
    }
    h.transpose = 0;

    h.inversion = 1;
    {
        const auto s = heard();
        check(s.chords[0].bass == 4 && named(s, 0) == "C/E", "Inversion 1: C/E (" + named(s, 0) + ")");
        check(s.chords[2].bass == 11, "Inversion 1: G7 over B");
        const auto stack = theory::chordStack(s, 0.0, 60);
        check(!stack.empty() && stack.front() % 12 == 4, "Voiced from its new bass");
        theory::Data slash = h;
        slash.chords[0] = chordOf("C/G", 0, 4);
        check(theory::soundingCopy(slash).chords[0].bass == 7, "A written slash bass stays");
    }
    h.inversion = 3;
    check(heard().chords[0].bass == -1 || heard().chords[0].bass == 0, "Inversion 3 of a triad: back to the root");
    h.inversion = 0;

    // A scale region: shifted along the key, it is the next mode.
    {
        theory::Data sh = h;
        sh.chords = {theory::fromScale(0, {0, 2, 4, 5, 7, 9, 11}, 0.0, 4.0)};
        sh.degreeShift = 1;
        const auto s = theory::soundingCopy(sh);
        check(s.chords[0].scale && s.chords[0].root == 2 && theory::scaleName(theory::scaleSteps(s.chords[0])) == "dorian",
              "C major scale shifted +1: D dorian (" + named(s, 0) + ")");
    }

    // ---- What follows plays it.
    auto* sequence = model.timelineFor(ref);
    sequence->harmony = h;
    auto& node = owner->createNode(std::make_unique<FakeGlobalPitch>(), 1);
    auto& gp = static_cast<FakeGlobalPitch&>(node.getNodeModel());
    const auto nodes = model.globalPitchNodes();
    check(nodes.size() == 1, "A Global Pitch node");
    if(nodes.size() == 1) {
        sequence->harmony.followers = {nodes.front().first};
        sequence->harmony.follow = 2;
        owner->getTransport()->seekToBeat(1.0);
        model.update();
        model.applyHarmonyFollowers();
        check(gp.root.get() == 0, "Following C");
        sequence->harmony.transpose = 3;
        model.applyHarmonyFollowers();
        check(gp.root.get() == 3 && gp.scale.get() == std::vector<float>({0, 4, 7}), "Transposed +3: it takes Eb (" + ofToString(gp.root.get()) + ")");
        sequence->harmony.transpose = 0;
        sequence->harmony.degreeShift = 1;
        model.applyHarmonyFollowers();
        check(gp.root.get() == 2 && gp.scale.get() == std::vector<float>({0, 3, 7}), "Shifted +1: it takes Dm");
        sequence->harmony.degreeShift = 0;
        // The chord-change glide: their Shift Glide, in seconds at the tempo.
        model.applyHarmonyFollowers();
        check(std::abs(gp.shiftGlide.get() - 0.25f) < 1e-4f, "Glide off: the follower keeps its own");
        owner->getTransport()->setBpm(120.0f);
        sequence->harmony.glide = 1.0f;
        model.applyHarmonyFollowers();
        check(std::abs(gp.shiftGlide.get() - 0.5f) < 1e-3f, "Glide 1 beat at 120 BPM: 0.5 s (" + ofToString(gp.shiftGlide.get()) + ")");
        owner->getTransport()->setBpm(60.0f);
        model.update();
        model.applyHarmonyFollowers();
        check(std::abs(gp.shiftGlide.get() - 1.0f) < 1e-3f, "The tempo halved: 1 s (" + ofToString(gp.shiftGlide.get()) + ")");
        sequence->harmony.glide = 40.0f;
        model.applyHarmonyFollowers();
        check(gp.shiftGlide.get() <= 10.0f, "Never past Global Pitch's range");
        sequence->harmony.glide = -1.0f;
        gp.shiftGlide = 0.3f;
        model.applyHarmonyFollowers();
        check(std::abs(gp.shiftGlide.get() - 0.3f) < 1e-4f, "Off again: a hand value stays");
        owner->getTransport()->setBpm(120.0f);
        sequence->harmony.followers.clear();
    }
    // A Follow lane: its notes move with a knob, and back.
    {
        ofxOceanodeTimelineInstrument instrument;
        instrument.pitch = &static_cast<ofxOceanodeAbstractParameter&>(gp.getParameterGroup().get("Scale"));
        instrument.gate = &static_cast<ofxOceanodeAbstractParameter&>(gp.getParameterGroup().get("Scale"));
        instrument.voices = 3;
        std::string clip, laneId;
        const auto pad = model.createInstrumentTrack(*sequence, "Pad", instrument, 0.0, 4.0, &clip, &laneId);
        auto lane = [&]() { return model.getLane(*sequence, pad, clip, laneId); };
        lane()->pianoHarmony = 3;
        lane()->pianoNotes = {{0.0, 4.0, 60, 0.8f, 1.0f}, {0.0, 4.0, 64, 0.8f, 1.0f}, {0.0, 4.0, 67, 0.8f, 1.0f}};
        model.reharmonize(*sequence);
        auto pitches = [&]() { std::vector<int> p; for(const auto& n : lane()->pianoNotes) p.push_back(n.pitch); return p; };
        check(pitches() == std::vector<int>({60, 64, 67}), "Placed over C");
        sequence->harmony.transpose = 2;
        check(model.reharmonize(*sequence, false) > 0, "A knob turned: the lane has work (its gate sees the knob)");
        model.reharmonize(*sequence);
        check(pitches() == std::vector<int>({62, 66, 69}), "Transposed +2: D F# A (" + ofToString(pitches()[0]) + ")");
        sequence->harmony.transpose = 0;
        sequence->harmony.degreeShift = 1;
        model.reharmonize(*sequence);
        check(pitches() == std::vector<int>({62, 65, 69}), "Shifted +1: D F A (" + ofToString(pitches()[1]) + ")");
        sequence->harmony.degreeShift = 0;
        model.reharmonize(*sequence);
        check(pitches() == std::vector<int>({60, 64, 67}), "Knobs back at 0: C E G again");
        model.endTimelineEdit(*sequence);
        // One undo: the knob and the notes it moved together.
        model.beginTimelineEdit(*sequence);
        sequence->harmony.transpose = 5;
        model.reharmonize(*sequence);
        check(pitches() == std::vector<int>({65, 69, 72}), "Transposed +5 in an edit: F A C");
        check(model.endTimelineEdit(*sequence), "The knob's edit is a step");
        check(model.undoTimelineEdit(*sequence), "Undone");
        check(sequence->harmony.transpose == 0 && pitches() == std::vector<int>({60, 64, 67}), "Undo: the knob and the notes back at once");
        check(model.reharmonize(*sequence, false) == 0, "Nothing left to re-place after the undo");
        // The cache: the same knobs again give the same chords, another value its own.
        sequence->harmony.transpose = 2;
        theory::Data a, b;
        const auto& first = theory::sounding(sequence->harmony, a);
        const auto& again = theory::sounding(sequence->harmony, b);
        check(named(first, 0) == "D" && named(again, 0) == "D", "Cached: the same");
        sequence->harmony.transpose = 4;
        check(named(theory::sounding(sequence->harmony, a), 0) == "E", "Cached by value: another knob, another copy");
        sequence->harmony.transpose = 0;
        model.reharmonize(*sequence);
        model.endTimelineEdit(*sequence);
    }

    // ---- Saved and loaded; undone with the timeline (the fold is a view).
    model.beginTimelineEdit(*sequence);
    sequence->harmony.transpose = -5;
    sequence->harmony.degreeShift = 2;
    sequence->harmony.inversion = 1;
    sequence->harmony.negative = true;
    sequence->harmony.glide = 0.5f;
    model.endTimelineEdit(*sequence);
    model.getViewState().harmonyUnfolded = true;
    const auto saved = model.toJson();
    model.clear();
    model.fromJson(saved);
    sequence = model.timelineFor(model.timelinesOfCanvas("").front());
    const auto& l = sequence->harmony;
    check(l.transpose == -5 && l.degreeShift == 2 && l.inversion == 1 && l.negative && l.glide == 0.5f && model.getViewState().harmonyUnfolded, "Knobs and fold saved and loaded");
    model.beginTimelineEdit(*sequence);
    sequence->harmony.transpose = 4;
    model.endTimelineEdit(*sequence);
    model.getViewState().harmonyUnfolded = false;   // (folded between: a view, the undo still works)
    check(model.undoTimelineEdit(*sequence) && sequence->harmony.transpose == -5, "Transpose undone");
    check(!model.getViewState().harmonyUnfolded, "Undo leaves the fold as it is");
    {
        theory::Data plain;
        plain.chords = {chordOf("C", 0, 4)};
        ofxOceanodeTimelineSequence fresh;
        fresh.harmony = plain;
        fresh.harmony.shown = true;
        check(!fresh.harmony.transformed(), "A new harmony is not transformed");
    }

    if(failures > 0) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << "Harmony live knobs passed: shift, negative, transpose, inversion, scale regions, Global Pitch and Follow lanes play them, save/load, undo.\n";
    return 0;
}
'''

if __name__ == '__main__':
    sources = [str(p) for p in (native.ADDON / 'src').rglob('*.cpp')]
    sources += ['src/Managers/ofxOceanodeScheduling.cpp', 'src/Controls/ofxOceanodeBaseController.cpp']
    includes = [native.ADDON / 'src', *sorted({p.parent for p in (native.ADDON / 'src').rglob('*.h')})]
    native.fixture.main(extra_sources=sources, extra_includes=includes)
