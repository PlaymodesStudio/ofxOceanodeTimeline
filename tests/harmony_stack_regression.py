#!/usr/bin/env python3
"""Harmony track: scale stacks, a lane's own stack, and generators under a harmony drawn as it plays.

Real timeline and nodes (core's native headless fixture).

- A scale stack is a chord built by stacking steps of the key's scale on a
  root: "I:stack4x3" (four notes in fourths), "ii:stack5x2" (a ninth chord in
  thirds), "iii:stack4x3/I" (over the tonic). Typed on the row and in a Markov
  region's steps; its tones, its bass and the places of a Follow lane are its
  own notes (no third or fifth is looked for).
- A lane can follow as a stack of its own on the chord's root (Follow as
  Stack, size and step): the colour over the same harmony.
- Saved only when set, loaded, undone with the timeline.
- Random notes with "Chord tones only" draws on the chord sounding there; a
  generator that draws each repeat (seed 0) draws under the harmony of the
  pass playing, not the one its written take was drawn under.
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

    // ---- The stack itself.
    check(theory::stackIntervals(cMajor, 0, 4, 3) == Ints({0, 5, 11, 16}), "I in fourths: C F B E (" + text(theory::stackIntervals(cMajor, 0, 4, 3)) + ")");
    check(theory::stackIntervals(cMajor, 2, 5, 2) == Ints({0, 3, 7, 10, 14}), "ii in thirds, five notes: D F A C E");
    check(theory::stackIntervals(cMajor, 11, 4, 3) == Ints({0, 5, 10, 15}), "vii in fourths: B E A D");
    {
        const auto one = region("I:stack4x3", cMajor, 0.0, 4.0);
        check(one.isStack() && one.root == 0 && one.bass == -1 && one.intervals == Ints({0, 5, 11, 16}) && one.stackSize == 4 && one.stackStep == 3,
              "\"I:stack4x3\" reads as the fourths chord on C");
        check(theory::symbol(one, cMajor) == "C:stack4x3" && theory::roman(one, cMajor) == "I 4x3", "Named as it is typed: " + theory::symbol(one, cMajor) + ", " + theory::roman(one, cMajor));
        const auto back = region(theory::symbol(one, cMajor).c_str(), cMajor, 0.0, 4.0);
        check(back.isStack() && back.root == one.root && back.intervals == one.intervals, "Its name reads back as itself");
        const auto over = region("iii:stack4x3/I", cMajor, 0.0, 4.0);
        check(over.isStack() && over.root == 4 && over.bass == 0 && over.intervals == Ints({0, 5, 10, 15}), "\"iii:stack4x3/I\": E A D G over C");
        check(theory::symbol(over, cMajor) == "E:stack4x3/C", "Its slash bass is in its name: " + theory::symbol(over, cMajor));
        const auto ninth = region("D:stack5x2", cMajor, 0.0, 4.0);
        check(ninth.isStack() && ninth.root == 2 && ninth.intervals == Ints({0, 3, 7, 10, 14}) && ninth.quality == "m9", "\"D:stack5x2\" is Dm9 (" + ninth.quality + ")");
        theory::ChordData none;
        for(const char* bad : {"I:stack1x3", "I:stack4x9", "stack4x3", "I:stack4", "I:stack4x3/", "I:stackAxB"})
            check(!theory::parseStack(bad, cMajor, 0.0, 4.0, none), std::string("Not a stack: ") + bad);
        const auto plain = region("Dm7", cMajor, 0.0, 4.0);
        const auto scale = region("C dorian", cMajor, 0.0, 4.0);
        check(!plain.isStack() && !scale.isStack() && scale.scale, "Chords and scales read as before");
        harmonybox::Key gMinor; gMinor.tonic = 7; gMinor.mode = harmonybox::MODE_MINOR;
        check(region("I:stack4x3", gMinor, 0.0, 4.0).intervals == Ints({0, 5, 10, 15}) && region("I:stack4x3", gMinor, 0.0, 4.0).root == 7,
              "The key's scale is what it stacks: G C F Bb in G minor");
    }
    // ---- What reads a chord reads it.
    {
        theory::Data h;
        h.keys = {{0.0, 0, 0}};
        h.chords = {region("I:stack4x3", cMajor, 0.0, 4.0), region("V:stack4x3", cMajor, 4.0, 4.0), region("iii:stack4x3/I", cMajor, 8.0, 4.0), chordOf("C", 12.0, 4.0)};
        int root = -1;
        check(theory::followSteps(h, 1.0, 0, root) == Ints({0, 4, 5, 11}) && root == 0, "Its tones: C E F B");
        check(theory::placeSteps(h, 1.0, 0, root) == Ints({0, 4, 5, 11}), "A Follow lane's places are its notes (" + text(theory::placeSteps(h, 1.0, 0, root)) + ")");
        check(theory::placeSteps(h, 13.0, 0, root) == Ints({0, 4, 7}), "A plain chord's places stay root, third, fifth");
        check(theory::placeSteps(h, 5.0, 0, root) == Ints({0, 4, 5, 10}) && root == 7, "V in fourths: G B C F");
        int degree = 0, octave = 0, offset = 0;
        theory::placeOf(h, 1.0, 0, 65, degree, octave, offset);
        check(degree == 2 && offset == 0 && theory::pitchOf(h, 1.0, 0, degree, octave, offset) == 65, "F over it is its third note up");
        check(harmonybox::pc(theory::pitchOf(h, 5.0, 0, degree, octave, offset)) == 0, "The same place over V in fourths: C");
        theory::followSteps(h, 9.0, 2, root);
        check(root == 0, "A bass line takes its slash bass (C under iii)");
        uint16_t tones = 0, scale = 0;
        theory::masksAt(h, 1.0, tones, scale);
        check(tones == ((1u << 0) | (1u << 4) | (1u << 5) | (1u << 11)), "A roll shades its four notes");
        // The knobs.
        auto up = h;
        up.transpose = 2;
        const auto s = drawn(up);
        check(s.chords[0].isStack() && s.chords[0].root == 2 && s.chords[0].intervals == Ints({0, 5, 11, 16}), "Transposed: still the stack, on D");
        auto shifted = h;
        shifted.degreeShift = 1;
        const auto sh = drawn(shifted);
        check(sh.chords[0].isStack() && sh.chords[0].root == 2 && pcsOf(sh.chords[0]) == Ints({0, 2, 5, 7}), "Shifted a degree: D G C F (" + text(pcsOf(sh.chords[0])) + ")");
        check(theory::placeSteps(sh, 1.0, 0, root) == Ints({0, 3, 5, 10}), "And its places are those notes");
        // A Markov region's steps.
        theory::Data m;
        m.keys = {{0.0, 0, 0}};
        m.chords = {markovOf(0.0, 16.0, 4.0, {"I:stack4x3", "V:stack4x3"})};
        m.seed = 1;
        const auto played = ordered(drawn(m));
        check(played.size() == 4 && played[0].isStack() && played[0].root == 0 && played[1].isStack() && played[1].root == 7 && played[1].intervals == Ints({0, 5, 10, 16}),
              "A Markov region's steps can be stacks");
        bool listed = false;
        for(const auto& group : theory::stepChoices(cMajor)) for(const auto& choice : group.second) listed |= choice == "IV:stack4x3";
        theory::ChordData fromList;
        check(listed && theory::stateChord("IV:stack4x3", cMajor, 0.0, 4.0, fromList) && fromList.isStack() && fromList.root == 5, "The steps' dropdown offers the fourths");
    }
    // ---- A lane's own stack on the chord's root.
    {
        ofxOceanodeTimelineLane lane;
        check(lane.followAs() == 0, "A lane follows the chord's tones unless told");
        lane.pianoFollowAs = 3;
        lane.pianoFollowStackSize = 5; lane.pianoFollowStackStep = 2;
        const int as = lane.followAs();
        theory::Data h;
        h.keys = {{0.0, 0, 0}};
        h.chords = {region("I:stack4x3", cMajor, 0.0, 4.0), chordOf("Dm", 4.0, 4.0)};
        int root = -1;
        check(theory::placeSteps(h, 1.0, as, root) == Ints({0, 2, 4, 7, 11}) && root == 0, "Over the fourths chord on C its colour is C E G B D (" + text(theory::placeSteps(h, 1.0, as, root)) + ")");
        check(theory::placeSteps(h, 5.0, as, root) == Ints({0, 2, 3, 7, 10}) && root == 2, "Over Dm: D F A C E");
        check(theory::placeSteps(h, 9.0, as, root) == Ints({0, 2, 4, 7, 11}) && root == 0, "Between chords: on the key's tonic");
        lane.pianoFollowStackSize = 4; lane.pianoFollowStackStep = 3;
        check(theory::placeSteps(h, 5.0, lane.followAs(), root) == Ints({0, 3, 5, 10}), "Another size and step: fourths over Dm (D G C F)");
    }
    // ---- On the timeline: a following lane, save and load, undo.
    {
        auto& h = sequence->harmony;
        h = {};
        h.shown = true;
        h.keys = {{0.0, 0, 0}};
        h.chords = {chordOf("C", 0.0, 4.0), region("IV:stack4x3", cMajor, 4.0, 4.0)};
        auto& node = owner->createNode(std::make_unique<FakeSynth>(), 1);
        auto& synth = static_cast<FakeSynth&>(node.getNodeModel());
        ofxOceanodeTimelineInstrument instrument;
        instrument.pitch = &static_cast<ofxOceanodeAbstractParameter&>(synth.getParameterGroup().get("Pitch"));
        instrument.gate = &static_cast<ofxOceanodeAbstractParameter&>(synth.getParameterGroup().get("Gate"));
        instrument.voices = 5;
        std::string clip, laneId;
        const auto pad = model.createInstrumentTrack(*sequence, "Drone", instrument, 0.0, 8.0, &clip, &laneId);
        auto lane = [&]() { return model.getLane(*sequence, pad, clip, laneId); };
        auto stored = [&]() { Ints p; for(const auto& n : lane()->pianoNotes) p.push_back(n.pitch); return p; };
        lane()->pianoHarmony = 3;
        lane()->pianoFollowAs = 3;
        lane()->pianoFollowStackSize = 5; lane()->pianoFollowStackStep = 2;
        // F A C E G over IV (its ninth chord, while the row's chord is F B E A).
        lane()->pianoNotes = {{4.0, 4.0, 65, 0.8f, 1.0f}, {4.0, 4.0, 69, 0.8f, 1.0f}, {4.0, 4.0, 72, 0.8f, 1.0f}, {4.0, 4.0, 76, 0.8f, 1.0f}, {4.0, 4.0, 79, 0.8f, 1.0f}};
        model.reharmonize(*sequence);
        check(stored() == Ints({65, 69, 72, 76, 79}) && lane()->pianoNotes[3].harmonyRelative && lane()->pianoNotes[3].harmonyDegree == 4 && lane()->pianoNotes[3].harmonyOffset == 0,
              "Placed in the lane's own stack over IV (E is its fifth note: degree " + std::to_string(lane()->pianoNotes[3].harmonyDegree) + ")");
        model.beginTimelineEdit(*sequence);
        h.chords[1] = region("V:stack4x3", cMajor, 4.0, 4.0);
        model.reharmonize(*sequence);
        model.endTimelineEdit(*sequence);
        Ints pcs;
        for(int p : stored()) pcs.push_back(p % 12);
        check(pcs == Ints({7, 11, 2, 5, 9}), "The chord changed to V: the lane plays G B D F A (" + text(stored()) + ")");
        const auto saved = model.toJson();
        const std::string dump = saved.dump();
        check(dump.find("\"stack\":[4,3]") != std::string::npos && dump.find("\"pianoFollowStack\":[5,2]") != std::string::npos, "Saved: the chord's stack and the lane's");
        model.clear();
        model.fromJson(saved);
        sequence = model.timelineFor(model.timelinesOfCanvas("").front());
        const auto& l = sequence->harmony;
        check(l.chords.size() == 2 && !l.chords[0].isStack() && l.chords[1].isStack() && l.chords[1].stackSize == 4 && l.chords[1].stackStep == 3 &&
              l.chords[1].intervals == Ints({0, 5, 10, 16}), "Loaded: the stack");
        const auto* loaded = sequence->tracks.empty() || sequence->tracks.back().clips.empty() ? nullptr : &sequence->tracks.back().clips.front().lanes.front();
        check(loaded != nullptr && loaded->pianoFollowAs == 3 && loaded->pianoFollowStackSize == 5 && loaded->pianoFollowStackStep == 2, "Loaded: the lane's stack");
        {
            // (Saved again it says the same of them; the whole file is not compared: loading places the following notes again.)
            const auto again = model.toJson();
            const ofJson* first = nullptr;
            const ofJson* second = nullptr;
            for(const auto& t : saved["timelines"]) if(t.contains("harmony")) first = &t["harmony"];
            for(const auto& t : again["timelines"]) if(t.contains("harmony")) second = &t["harmony"];
            check(first != nullptr && second != nullptr && first->dump() == second->dump(), "Saved again: the same harmony");
            check(again.dump().find("\"pianoFollowStack\":[5,2]") != std::string::npos, "Saved again: the lane's stack");
        }
        // Nothing of it in a file that has none.
        sequence->harmony.chords[1] = chordOf("G", 4.0, 4.0);
        for(auto& track : sequence->tracks) for(auto& c : track.clips) for(auto& ln : c.lanes) ln.pianoFollowAs = 0;
        const std::string without = model.toJson().dump();
        check(without.find("\"stack\"") == std::string::npos && without.find("pianoFollowStack") == std::string::npos, "A file without stacks says nothing of them");
        model.beginTimelineEdit(*sequence);
        sequence->harmony.chords[1] = region("V:stack4x3", cMajor, 4.0, 4.0);
        model.endTimelineEdit(*sequence);
        check(model.undoTimelineEdit(*sequence) && !sequence->harmony.chords[1].isStack(), "Undone with the timeline");
    }
    // ---- Generators: chord tones, and the harmony of the pass.
    {
        namespace rnd = ofxOceanodeTimelineRandomNotes;
        ofxOceanodeTimelineRegisterPianoTool(rnd::hooks());
        auto& h = sequence->harmony;
        h = {};
        h.shown = true;
        h.keys = {{0.0, 0, 0}};
        h.chords = {chordOf("C", 0.0, 8.0)};
        auto& track = sequence->tracks.back();
        auto& clip = track.clips.front();
        auto& lane = clip.lanes.front();
        lane.pianoHarmony = 0;
        rnd::State st;
        st.on = true;
        st.roll.seed = 0; st.roll.lengthMin = 0.5f; st.roll.lengthMax = 0.5f; st.roll.minPitch = 48; st.roll.maxPitch = 84;
        st.roll.scaleMode = rnd::ScaleHarmony;
        std::set<int> none;
        ofxOceanodeTimelinePianoToolContext context{lane, none, ofxOceanodeTimelineClipTime::sourceDuration(clip)};
        context.harmony = &h;
        context.toTimeline = [&clip](double beat) { return ofxOceanodeTimelineClipTime::sourceToTimelineBeat(clip, beat, 0); };
        rnd::render(st, context);
        std::set<int> scalePcs, chordPcs;
        for(const auto& n : lane.pianoNotes) scalePcs.insert(n.pitch % 12);
        check(lane.pianoNotes.size() == 16 && scalePcs.size() > 3, "Harmony track: the chord's scale (" + std::to_string(scalePcs.size()) + " pitch classes)");
        st.roll.chordTones = 1;
        rnd::render(st, context);
        rnd::store(lane, st);
        for(const auto& n : lane.pianoNotes) chordPcs.insert(n.pitch % 12);
        bool inChord = true;
        for(int p : chordPcs) inChord &= p == 0 || p == 4 || p == 7;
        check(inChord && !chordPcs.empty(), "Chord tones only: C E G");
        check(lane.pianoToolState[rnd::kKey]["settings"].value("chordTones", 0) == 1, "Saved with its settings");
        rnd::Roll plainRoll;
        check(!rnd::settingsToJson(plainRoll).contains("chordTones"), "Not set: not saved");
        rnd::Roll asked;
        rnd::settingsFromJson({{"scale", "harmony chord"}}, asked);
        check(asked.scaleMode == rnd::ScaleHarmony && asked.chordTones == 1, "\"scale\": \"harmony chord\" asks for it");
        // The harmony becomes one drawn as it plays, and another chord (its written take was drawn under C).
        h.chords = {markovOf(0.0, 8.0, 4.0, {"V"})};
        std::vector<ofxOceanodeTimelinePianoNote> played;
        check(model.pianoRepeatNotes(*sequence, track.id, clip.id, lane.id, 0, played) && !played.empty(), "Seed 0: each repeat drawn");
        bool inPass = true;
        for(const auto& n : played) inPass &= n.pitch % 12 == 7 || n.pitch % 12 == 11 || n.pitch % 12 == 2;
        check(inPass, "A repeat draws under the harmony of the pass playing (G B D), not the one its notes were written under");
    }
    if(failures > 0) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << "Harmony stacks passed: stacks typed and drawn, tones, places, bass, a lane's own stack, save/load, undo, generators under the pass's harmony.\n";
    return 0;
}
'''

if __name__ == '__main__':
    sources = [str(p) for p in (native.ADDON / 'src').rglob('*.cpp')]
    sources += ['src/Managers/ofxOceanodeScheduling.cpp', 'src/Controls/ofxOceanodeBaseController.cpp']
    includes = [native.ADDON / 'src', *sorted({p.parent for p in (native.ADDON / 'src').rglob('*.h')})]
    native.fixture.main(extra_sources=sources, extra_includes=includes)
