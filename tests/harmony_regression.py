#!/usr/bin/env python3
"""The harmony track, phase 1 (docs/harmony-track-design.md).

Real timeline and nodes (core's native headless fixture).

- Typed chords: symbols and numerals, bars split by |, one chord a bar
  without; a chord written over others cuts them.
- The key at a beat, symbols and Roman numerals, the palette's chords.
- What a follower takes: the key's scale, the chord's scale, its tones.
- Saved and loaded (only when there is a harmony), undone with the timeline.
- A Global Pitch node that follows takes Scale Root and Scale at the playhead,
  only when they change (a hand edit in between stays).
"""
import attachment_regression as native

native.fixture.CASES = r'''
#include "ofxOceanodeTimeline.h"
#include "Timeline/ofxOceanodeTimelineHarmony.h"
// Stands in for core's Global Pitch: the two parameters a follower sets.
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
    auto* sequence = model.timelineFor(ref);
    auto& h = sequence->harmony;

    // ---- Typing.
    h.shown = true;
    h.keys = {{0.0, 0, 0}};   // C major
    int unread = 0;
    auto typed = theory::typeChords(h, "Dm7 G7 | Cmaj7", 0.0, 4.0, &unread);
    check(unread == 0 && typed.size() == 3, "Three chords read");
    if(typed.size() == 3) {
        check(typed[0].beat == 0.0 && typed[0].length == 2.0 && typed[1].beat == 2.0 && typed[2].beat == 4.0 && typed[2].length == 4.0,
              "Bars split by |: two in the first bar, one in the second");
        const auto key = theory::keyAt(h, 0.0);
        check(theory::symbol(typed[0], key) == "Dm7" && theory::symbol(typed[1], key) == "G7" && theory::symbol(typed[2], key) == "Cmaj7",
              "Symbols kept: " + theory::symbol(typed[0], key) + " " + theory::symbol(typed[1], key) + " " + theory::symbol(typed[2], key));
        check(theory::roman(typed[0], key) == "ii7" && theory::roman(typed[1], key) == "V7", "Numerals: " + theory::roman(typed[0], key) + " " + theory::roman(typed[1], key));
    }
    auto numerals = theory::typeChords(h, "ii7 V7 I vi", 0.0, 4.0, &unread);
    const auto key = theory::keyAt(h, 0.0);
    check(unread == 0 && numerals.size() == 4 && numerals[1].beat == 4.0 && numerals[3].beat == 12.0, "Numerals, one a bar");
    if(numerals.size() == 4)
        check(theory::symbol(numerals[0], key) == "Dm7" && theory::symbol(numerals[1], key) == "G7" &&
              theory::symbol(numerals[2], key) == "C" && theory::symbol(numerals[3], key) == "Am",
              "Read in the key: " + theory::symbol(numerals[0], key) + " " + theory::symbol(numerals[1], key) + " " +
              theory::symbol(numerals[2], key) + " " + theory::symbol(numerals[3], key));
    theory::typeChords(h, "Xyz Dm", 0.0, 4.0, &unread);
    check(unread == 1, "An unread word is counted");

    // ---- Written over: the others are cut.
    for(const auto& chord : numerals) theory::putChord(h, chord);
    harmonybox::Chord f;
    harmonybox::parseChord("F", f);
    theory::putChord(h, theory::fromChord(f, 2.0, 4.0));   // over the end of ii7 and the start of V7
    check(h.chords.size() == 5 && h.chords[0].length == 2.0 && h.chords[1].beat == 2.0 && h.chords[2].beat == 6.0 &&
          h.chords[2].length == 2.0, "Written over: the chords it covers are cut");
    check(theory::chordAt(h, 3.0) != nullptr && theory::symbol(*theory::chordAt(h, 3.0), key) == "F", "The chord at a beat");
    check(theory::chordAt(h, 100.0) == nullptr, "None past the last");
    theory::putKey(h, 8.0, 7, 0);   // G major from bar 3
    check(theory::keyAt(h, 9.0).tonic == 7 && theory::keyAt(h, 7.0).tonic == 0, "Keys by beat");
    check(theory::diatonicChords(key, false).size() == 7 && theory::diatonicChords(key, false)[4].name(false) == "G",
          "The palette: the key's seven chords");

    // ---- What a follower takes.
    int root = -1;
    std::vector<float> degrees;
    theory::scaleAt(h, 3.0, 0, root, degrees);
    check(root == 0 && degrees.size() == 7, "Key: C major's scale");
    theory::scaleAt(h, 3.0, 2, root, degrees);
    check(root == 5 && degrees == std::vector<float>({0, 4, 7}), "Chord tones: F A C from F");
    theory::scaleAt(h, 3.0, 1, root, degrees);
    check(root == 5 && degrees.size() == 7, "Chord scale: seven notes from F");
    uint16_t tones = 0, scaleMask = 0;
    theory::masksAt(h, 3.0, tones, scaleMask);
    check(tones == ((1 << 5) | (1 << 9) | (1 << 0)) && (scaleMask & tones) == tones, "The roll's masks: tones within the scale");

    // ---- Saved, loaded, undone.
    const auto saved = model.toJson();
    model.clear();
    model.fromJson(saved);
    sequence = model.timelineFor(model.timelinesOfCanvas("").front());
    check(sequence->harmony.shown && sequence->harmony.chords.size() == 5 && sequence->harmony.keys.size() == 2,
          "Saved and loaded");
    model.beginTimelineEdit(*sequence);
    sequence->harmony.chords.clear();
    check(model.endTimelineEdit(*sequence) && model.undoTimelineEdit(*sequence) && sequence->harmony.chords.size() == 5,
          "Undone with the timeline");

    // ---- A Global Pitch that follows.
    auto& node = owner->createNode(std::make_unique<FakeGlobalPitch>(), 1);
    auto& gp = static_cast<FakeGlobalPitch&>(node.getNodeModel());
    const auto nodes = model.globalPitchNodes();
    check(nodes.size() == 1, "The patch's Global Pitch nodes listed");
    if(nodes.size() == 1) {
        sequence->harmony.followers = {nodes.front().first};
        sequence->harmony.follow = 2;
        owner->getTransport()->seekToBeat(3.0);
        model.update();
        model.applyHarmonyFollowers();
        check(gp.root.get() == 5 && gp.scale.get() == std::vector<float>({0, 4, 7}) && !gp.bypass.get(),
              "Following: F's tones at beat 3, its scale on (" + ofToString(gp.root.get()) + ")");
        gp.root = 2;   // by hand
        model.applyHarmonyFollowers();
        check(gp.root.get() == 2, "A hand edit stays while the harmony doesn't change");
        owner->getTransport()->seekToBeat(7.0);
        model.update();
        model.applyHarmonyFollowers();
        check(gp.root.get() == 7, "The next chord (G7): it follows again (" + ofToString(gp.root.get()) + ")");
    }

    // ---- A track that follows the harmony: its new clips do too.
    {
        auto& synthNode = owner->createNode(std::make_unique<FakeGlobalPitch>(), 9);
        (void)synthNode;
        ofxOceanodeTimelineInstrument instrument;
        instrument.pitch = &static_cast<ofxOceanodeAbstractParameter&>(gp.getParameterGroup().get("Scale"));
        instrument.gate = &static_cast<ofxOceanodeAbstractParameter&>(gp.getParameterGroup().get("Scale"));
        instrument.voices = 1;
        std::string clip, lane;
        const auto lead = model.createInstrumentTrack(*sequence, "Lead", instrument, 0.0, 4.0, &clip, &lane);
        if(auto* first = model.getLane(*sequence, lead, clip, lane)) first->pianoHarmony = 2;
        const auto* track = model.getTrack(*sequence, lead);
        std::string newLane;
        const auto second = track == nullptr || track->noteGroups.empty() ? std::string()
            : model.createNoteGroupClip(*sequence, lead, track->noteGroups.front().id, "B", 8.0, 4.0, &newLane);
        const auto* made = second.empty() ? nullptr : model.getLane(*sequence, lead, second, newLane);
        check(made != nullptr && made->pianoHarmony == 2, "A new clip on a following track follows too");
    }

    // ---- Follow: notes keep their place in the harmony.
    {
        auto* seq = model.timelineFor(model.timelinesOfCanvas("").front());
        auto& hh = seq->harmony;
        hh.keys = {{0.0, 0, 0}};
        hh.chords.clear();
        harmonybox::Chord c, fch, g7;
        harmonybox::parseChord("C", c); harmonybox::parseChord("F", fch); harmonybox::parseChord("G7", g7);
        theory::putChord(hh, theory::fromChord(c, 0.0, 4.0));
        ofxOceanodeTimelineInstrument instrument;
        instrument.pitch = &static_cast<ofxOceanodeAbstractParameter&>(gp.getParameterGroup().get("Scale"));
        instrument.gate = &static_cast<ofxOceanodeAbstractParameter&>(gp.getParameterGroup().get("Scale"));
        instrument.voices = 3;
        std::string clip, laneId;
        const auto pad = model.createInstrumentTrack(*seq, "Pad", instrument, 0.0, 4.0, &clip, &laneId);
        auto lane = [&]() { return model.getLane(*seq, pad, clip, laneId); };
        lane()->pianoHarmony = 3;
        lane()->pianoNotes = {{0.0, 4.0, 60, 0.8f, 1.0f}, {0.0, 4.0, 64, 0.8f, 1.0f}, {0.0, 4.0, 67, 0.8f, 1.0f}};
        check(model.reharmonize(*seq) == 3, "Placed in the harmony: three notes");
        check(model.reharmonize(*seq) == 0, "Nothing more to do");
        auto pitches = [&]() { std::vector<int> p; for(const auto& n : lane()->pianoNotes) p.push_back(n.pitch); return p; };
        hh.chords[0] = theory::fromChord(fch, 0.0, 4.0);
        model.reharmonize(*seq);
        check(pitches() == std::vector<int>({65, 69, 72}), "C to F: C E G become F A C (" + ofToString(pitches()[0]) + " " +
              ofToString(pitches()[1]) + " " + ofToString(pitches()[2]) + ")");
        lane()->pianoNotes[2].pitch = 74;   // edited by hand: D over F
        model.reharmonize(*seq);
        hh.chords[0] = theory::fromChord(g7, 0.0, 4.0);
        model.reharmonize(*seq);
        check(pitches()[0] == 55 && pitches()[1] == 59, "F to G7: root and third follow, in the octave nearest C E G (" + ofToString(pitches()[0]) + " " + ofToString(pitches()[1]) + ")");
        check(pitches()[2] != 74, "The edited note kept its own place and moved too (" + ofToString(pitches()[2]) + ")");
        // One undo: the chord and the notes together.
        model.endTimelineEdit(*seq);
        model.beginTimelineEdit(*seq);
        hh.chords[0] = theory::fromChord(c, 0.0, 4.0);
        model.reharmonize(*seq);
        const auto inC = pitches();
        check(model.endTimelineEdit(*seq) && model.undoTimelineEdit(*seq) && pitches()[0] == 55 && hh.chords[0].root == 7,
              "Undo: back to G7, notes too");
        check(model.reharmonize(*seq, false) == 0, "Undone, nothing left to re-voice");
        check(inC[0] == 60, "(In C again before the undo)");
        // A chord edit closed before the notes followed (a box baked into the
        // track, a keyboard edit): the update re-voices them into that step.
        model.serviceChannelRequests();   // (the load above settles at its first update, as in the app)
        while(model.endTimelineEdit(*seq)) {}
        model.beginTimelineEdit(*seq);
        hh.chords[0] = theory::fromChord(c, 0.0, 4.0);
        check(model.endTimelineEdit(*seq), "The chord edit closed alone");
        model.serviceChannelRequests();
        check(!model.timelineEditOpen(*seq) && pitches()[0] == 60, "The update re-voiced the notes, folded into that step");
        check(model.undoTimelineEdit(*seq) && hh.chords[0].root == 7 && pitches()[0] == 55, "One undo: the chord and the notes");
        model.serviceChannelRequests();
        check(model.reharmonize(*seq, false) == 0 && !model.timelineEditOpen(*seq), "Undone for good: nothing made again");
        check(model.redoTimelineEdit(*seq) && hh.chords[0].root == 0 && pitches()[0] == 60, "Redo: both again");
        model.undoTimelineEdit(*seq);   // (back to G7 for what follows)
        // The chord brush: the chord stacked from the bass under the click.
        const auto stack = theory::chordStack(hh, 1.0, 61);
        check(stack.size() == 4 && stack[0] == 55, "Brush: G7 from G under the click (" + ofToString(stack.size()) + " notes, from " +
              (stack.empty() ? std::string("-") : ofToString(stack[0])) + ")");
    }

    // ---- Composition aids.
    {
        theory::Data d;
        d.keys = {{0.0, 0, 0}};
        harmonybox::Chord g7, am;
        harmonybox::parseChord("G7", g7); harmonybox::parseChord("Am", am);
        bool tritone = false, relative = false;
        for(const auto& sub : theory::substitutes(theory::fromChord(g7, 0, 4))) if(sub.label == "Tritone substitute" && sub.chord.name(true) == "Db7") tritone = true;
        for(const auto& sub : theory::substitutes(theory::fromChord(am, 0, 4))) if(sub.label == "Relative major" && sub.chord.name(false) == "C") relative = true;
        check(tritone && relative, "Substitutes: G7's tritone sub Db7, Am's relative major C");
        int unreadAll = 0;
        for(const auto& [name, numerals] : theory::progressions()) {
            int unread = 0;
            if(theory::typeChords(d, numerals, 0.0, 4.0, &unread).empty()) ++unreadAll;
            unreadAll += unread;
        }
        check(unreadAll == 0, "Every library progression reads (" + ofToString(unreadAll) + " unread)");
        // C E G for two beats, then F A C: two chords.
        const auto found = theory::chordsFromNotes({{0, 2, 60}, {0, 2, 64}, {0, 2, 67}, {2, 2, 65}, {2, 2, 69}, {2, 2, 72}});
        check(found.size() == 2 && theory::symbol(found[0], theory::keyAt(d, 0)) == "C" && theory::symbol(found[1], theory::keyAt(d, 0)) == "F" &&
              found[1].beat == 2.0, "Chords from notes: C then F");
    }

    // ---- Fill from harmony; audition.
    {
        auto* seq = model.timelineFor(model.timelinesOfCanvas("").front());
        auto& hh = seq->harmony;
        hh.chords.clear();
        for(const auto& chord : theory::typeChords(hh, "C F G7 C", 16.0, 4.0)) theory::putChord(hh, chord);
        class Voice : public ofxOceanodeNodeModel {
        public:
            Voice() : ofxOceanodeNodeModel("Voice") {}
            ofParameter<std::vector<float>> pitch, gate;
            void setup() override { addParameter(pitch.set("Pitch", {60}, {0}, {127})); addParameter(gate.set("Gate", {0}, {0}, {1})); }
            bool getTimelineInstrument(ofxOceanodeTimelineInstrument& out) override {
                out = {}; out.pitch = &getOceanodeParameter(pitch); out.gate = &getOceanodeParameter(gate); out.voices = 4; return true;
            }
        };
        auto& voiceNode = owner->createNode(std::make_unique<Voice>(), 3);
        auto& voice = static_cast<Voice&>(voiceNode.getNodeModel());
        ofxOceanodeTimelineInstrument instrument;
        voice.getTimelineInstrument(instrument);
        const auto keys = model.createInstrumentTrack(*seq, "Keys", instrument, 0.0, 4.0);
        const auto padClip = model.fillFromHarmony(*seq, keys, 16.0, 32.0, false);
        const auto* clipData = padClip.empty() ? nullptr : model.getClip(*seq, keys, padClip);
        check(clipData != nullptr && clipData->startBeat == 16.0 && clipData->lanes.size() == 1 && clipData->lanes[0].pianoHarmony == 3,
              "A pad clip over the progression, following it");
        if(clipData != nullptr && !clipData->lanes.empty()) {
            const auto& notes = clipData->lanes[0].pianoNotes;
            check(notes.size() == 3 + 3 + 4 + 3, "Its chords voiced: " + ofToString(notes.size()) + " notes");
        }
        const auto bassClip = model.fillFromHarmony(*seq, keys, 16.0, 32.0, true);
        const auto* bassData = bassClip.empty() ? nullptr : model.getClip(*seq, keys, bassClip);
        check(bassData != nullptr && bassData->lanes[0].pianoNotes.size() == 4 && bassData->lanes[0].pianoNotes[1].pitch == 41,
              "A bass line: one note a chord (F at 41)");
        model.audition(model.timelinesOfCanvas("").front(), keys, {60, 64, 67}, 0.0f);
        int open = 0;
        for(float g : voice.gate.get()) if(g > 0.0f) ++open;
        check(open == 3, "Audition: the chord plays on the track's instrument");
        model.serviceLiveInput();
        open = 0;
        for(float g : voice.gate.get()) if(g > 0.0f) ++open;
        check(open == 0, "...and ends on time");
    }

    // ---- A piano tool that follows the harmony (as the Arp's "Chords from
    // the Harmony track"), with no roll open: refreshed by the timeline.
    {
        ofxOceanodeTimelinePianoTool fake;
        fake.name = "FollowFake";
        fake.tab = "Fake";
        fake.refresh = [](ofxOceanodeTimelinePianoToolContext& context) {
            auto& state = context.lane.pianoToolState["FollowFake"];
            const int root = context.harmony != nullptr && !context.harmony->chords.empty() ? context.harmony->chords.front().root : -1;
            if(state.value("root", -2) == root) return;   // nothing changed: costs nothing
            state["root"] = root;
            context.lane.pianoNotes = {{0.0, 1.0, 60 + std::max(0, root), 0.8f, 1.0f}};
        };
        ofxOceanodeTimelineRegisterPianoTool(fake);
        auto* seq = model.timelineFor(model.timelinesOfCanvas("").front());
        std::string toolClip, toolLane;
        ofxOceanodeTimelineInstrument instrument;
        instrument.pitch = &static_cast<ofxOceanodeAbstractParameter&>(gp.getParameterGroup().get("Scale"));
        instrument.gate = &static_cast<ofxOceanodeAbstractParameter&>(gp.getParameterGroup().get("Scale"));
        const auto arpTrack = model.createInstrumentTrack(*seq, "Arp", instrument, 0.0, 4.0, &toolClip, &toolLane);
        auto toolLaneNow = [&]() { return model.getLane(*seq, arpTrack, toolClip, toolLane); };
        toolLaneNow()->pianoToolState = {{"FollowFake", {{"on", true}}}};
        seq->harmony.chords.clear();
        harmonybox::Chord dm;
        harmonybox::parseChord("Dm", dm);
        theory::putChord(seq->harmony, theory::fromChord(dm, 0.0, 4.0));
        while(model.endTimelineEdit(*seq)) {}
        model.serviceChannelRequests();
        check(toolLaneNow()->pianoNotes.size() == 1 && toolLaneNow()->pianoNotes[0].pitch == 62, "The tool follows with no roll open");
        while(model.endTimelineEdit(*seq)) {}
        // A chord edited: the tool's notes change in the same step.
        model.beginTimelineEdit(*seq);
        seq->harmony.chords[0].root = 5;
        check(model.refreshPianoTools(*seq) == 1 && toolLaneNow()->pianoNotes[0].pitch == 65, "Refreshed with the chord edit");
        check(model.endTimelineEdit(*seq) && model.undoTimelineEdit(*seq) && seq->harmony.chords[0].root == 2 &&
              toolLaneNow()->pianoNotes[0].pitch == 62, "One undo takes back the chord and the tool's notes");
        check(model.refreshPianoTools(*seq) == 0, "Undone: nothing to refresh");
        toolLaneNow()->pianoToolState = {{"FollowFake", {{"on", false}}}};
        seq->harmony.chords[0].root = 7;
        check(model.refreshPianoTools(*seq) == 0, "A lane the tool is off on is left alone");
        ofxOceanodeTimelinePianoTools().erase(std::remove_if(ofxOceanodeTimelinePianoTools().begin(), ofxOceanodeTimelinePianoTools().end(),
            [](const auto& t) { return t.name == "FollowFake"; }), ofxOceanodeTimelinePianoTools().end());
        model.removeTrack(*seq, arpTrack);
        while(model.endTimelineEdit(*seq)) {}
    }

    // ---- Scales as regions.
    {
        ofxOceanodeTimelineHarmony sh;
        sh.keys.push_back({0.0, 0, 0});
        const harmonybox::Key ck;
        int unreadScales = 0;
        auto regions = theory::typeChords(sh, "D dorian | G7 | C whole tone | Eb [0 2 4 7 9] | ii:phrygian", 0.0, 4.0, &unreadScales);
        check(unreadScales == 0 && regions.size() == 5, "Scales typed: " + ofToString(regions.size()) + ", unread " + ofToString(unreadScales));
        if(regions.size() == 5) {
            check(regions[0].scale && regions[0].root == 2 && theory::scaleSteps(regions[0]) == std::vector<int>({0, 2, 3, 5, 7, 9, 10}),
                  "D dorian");
            check(!regions[1].scale, "G7 stays a chord");
            check(regions[2].scale && theory::symbol(regions[2], ck) == "C whole tone", "C whole tone: " + theory::symbol(regions[2], ck));
            check(regions[3].scale && regions[3].root == 3 && theory::scaleSteps(regions[3]) == std::vector<int>({0, 2, 4, 7, 9}) &&
                  (theory::symbol(regions[3], ck) == "D# major pentatonic" || theory::symbol(regions[3], ck) == "Eb major pentatonic"),
                  "Its own steps, named when known: " + theory::symbol(regions[3], ck));
            check(regions[4].scale && regions[4].root == 2 && theory::scaleSteps(regions[4])[1] == 1, "A numeral's scale: ii phrygian is D phrygian");
            // As a chord: its 1-3-5-7.
            const auto dm = theory::toChord(regions[0]);
            check(dm.root == 2 && dm.iv == std::vector<int>({0, 3, 7, 10}) && dm.name(false) == "Dm7", "D dorian as a chord: " + dm.name(false));
            for(const auto& r : regions) theory::putChord(sh, r);
            // What follows a scale takes all of it; what plays a chord, its stack.
            int root = 0;
            std::vector<float> degrees;
            theory::scaleAt(sh, 1.0, 1, root, degrees);
            check(root == 2 && degrees == std::vector<float>({0, 2, 3, 5, 7, 9, 10}), "Follow as Scale in D dorian: the scale");
            theory::scaleAt(sh, 1.0, 2, root, degrees);
            check(degrees == std::vector<float>({0, 3, 7, 10}), "Chord tones in D dorian: D F A C");
            uint16_t tones = 0, scaleMask = 0;
            theory::masksAt(sh, 9.0, tones, scaleMask);
            check(scaleMask == 0b010101010101, "Whole tone: its six pitch classes shaded");
            const auto stack = theory::chordStack(sh, 1.0, 50);
            check(stack == std::vector<int>({50, 53, 57, 60}), "The brush in D dorian: D F A C");
            check(theory::substitutes(regions[0]).empty(), "A scale has no substitutes");
            // A flat numeral's scale, and pentatonic chords by interval.
            int flatUnread = 0;
            std::vector<std::string> notRead;
            const auto flat = theory::typeChords(sh, "bVII mixolydian | A minor pentatonic | xyz", 0.0, 4.0, &flatUnread, &notRead);
            check(flat.size() == 2 && flat[0].scale && flat[0].root == 10, "bVII mixolydian: Bb mixolydian");
            check(flatUnread == 1 && notRead.size() == 1 && notRead[0] == "xyz", "The unread word is named");
            if(flat.size() == 2) {
                const auto am = theory::toChord(flat[1]);
                check(am.iv == std::vector<int>({0, 3, 7}) && am.name(false) == "Am", "Minor pentatonic as a chord: Am, not Asus4 (" + am.name(false) + ")");
            }
            // Follow as Scale: a note keeps its step.
            int degree = 0, octave = 0, offset = 0;
            theory::placeOf(sh, 1.0, 1, 64, degree, octave, offset);   // E: dorian's 2nd step
            check(degree == 1 && offset == 0, "E in D dorian: step 2");
            check(theory::pitchOf(sh, 9.0, 1, degree, octave, offset) == 62, "Step 2 of C whole tone: D (" +
                  ofToString(theory::pitchOf(sh, 9.0, 1, degree, octave, offset)) + ")");
        }
        // Saved and loaded with the timeline.
        auto* scaleSequence = model.timelineFor(model.timelinesOfCanvas("").front());
        model.beginTimelineEdit(*scaleSequence);
        scaleSequence->harmony = sh;
        scaleSequence->harmony.shown = true;
        model.endTimelineEdit(*scaleSequence);
        const auto withScales = model.toJson();
        model.clear();
        model.fromJson(withScales);
        scaleSequence = model.timelineFor(model.timelinesOfCanvas("").front());
        check(!scaleSequence->harmony.chords.empty() && scaleSequence->harmony.chords[0].scale &&
              theory::scaleSteps(scaleSequence->harmony.chords[0]).size() == 7, "Scales saved and loaded");
    }

    // ---- A selection of chords dragged together (moved, stretched, placed).
    {
        harmonybox::Chord c;
        harmonybox::parseChord("C", c);
        theory::Data g;
        for(int i = 0; i < 6; ++i) theory::putChord(g, theory::fromChord(c, 4.0 * i, 4.0));   // six bars
        std::vector<theory::ChordData> picked = {g.chords[1], g.chords[2]};   // bars 2-3
        auto moved = theory::movedChords(picked, 8.0);
        check(moved[0].beat == 12.0 && moved[1].beat == 16.0 && moved[1].length == 4.0, "A group moves with one shift");
        moved = theory::movedChords(picked, -20.0);
        check(moved[0].beat == 0.0 && moved[1].beat == 4.0, "A group moved left stops with its first at 0, its spacing kept");
        auto wide = theory::stretchedChords(picked, false, 20.0, 0.25);   // right edge 12 -> 20: x2 around 4
        check(wide[0].beat == 4.0 && wide[0].length == 8.0 && wide[1].beat == 12.0 && wide[1].length == 8.0,
              "Stretched from the right edge: x2 around the start");
        auto narrow = theory::stretchedChords(picked, true, 8.0, 0.25);   // left edge 4 -> 8: x1/2 around 12
        check(narrow[0].beat == 8.0 && narrow[0].length == 2.0 && narrow[1].beat == 10.0 && narrow[1].length == 2.0,
              "Stretched from the left edge: x1/2 around the end");
        auto tiny = theory::stretchedChords(picked, false, 4.0, 1.0);   // collapsed: each keeps its minimum
        check(tiny[0].length >= 1.0 && tiny[1].length >= 1.0, "A group stretched to nothing keeps each chord's minimum");
        auto early = theory::stretchedChords(picked, true, -50.0, 0.25);
        check(early[0].beat >= 0.0, "Stretched from the left edge: never before 0");
        auto odd = theory::stretchedChords(picked, false, 10.0, 0.25);   // x0.75: 4..7, 7..10
        check(odd[0].beat == 4.0 && odd[0].beat + odd[0].length == odd[1].beat && odd[1].beat + odd[1].length == 10.0,
              "Stretched by an odd factor: no gap between neighbours");
        // Four one-bar chords to six bars: 1.5 bars each, proportional (not snapped to a coarse grid).
        std::vector<theory::ChordData> four = {g.chords[0], g.chords[1], g.chords[2], g.chords[3]};
        auto six = theory::stretchedChords(four, false, 24.0, 1.0);
        bool even = true;
        for(size_t i = 0; i < six.size(); ++i) even &= std::abs(six[i].beat - 6.0 * i) < 1e-9 && std::abs(six[i].length - 6.0) < 1e-9;
        check(even, "Stretched four bars to six: each chord 1.5 bars");
        // Placed: bars 2-3 moved a bar later, over bar 4 (its first, untouched by them, stays cut).
        theory::placeChords(g, {1, 2}, theory::movedChords(picked, 4.0));
        check(g.chords.size() == 5 && g.chords[0].beat == 0.0 && g.chords[1].beat == 8.0 && g.chords[2].beat == 12.0 &&
              g.chords[3].beat == 16.0 && g.chords[4].beat == 20.0, "Placed: the group written over what it covers, the gap left empty");
        bool overlap = false;
        for(size_t i = 1; i < g.chords.size(); ++i) overlap |= g.chords[i - 1].beat + g.chords[i - 1].length > g.chords[i].beat + 1e-9;
        check(!overlap, "Placed: nothing overlaps");
    }

    // ---- A key's tonic moved: its chords go with it, up to the next key.
    {
        theory::Data k;
        k.keys = {{0.0, 5, 5}, {16.0, 0, 0}};   // F minor, C major from bar 5
        for(const auto& chord : theory::typeChords(k, "Fm7 Bbm/Db | Cm7 Fm", 0.0, 4.0, nullptr)) theory::putChord(k, chord);
        for(const auto& chord : theory::typeChords(k, "C | F dorian", 16.0, 4.0, nullptr)) theory::putChord(k, chord);
        std::vector<std::string> before;
        for(const auto& c : k.chords) before.push_back(theory::roman(c, theory::keyAt(k, c.beat)));
        theory::moveKey(k, 0.0, 0);   // F minor -> C minor
        const auto moved = theory::keyAt(k, 0.0);
        check(moved.tonic == 0 && moved.mode == 5 && k.keys.size() == 2, "Key moved: C minor, the mode and the next key kept");
        check(k.chords.size() == 6 && theory::symbol(k.chords[0], moved) == "Cm7" && theory::symbol(k.chords[1], moved) == "Fm/Ab" &&
              theory::symbol(k.chords[2], moved) == "Gm7" && theory::symbol(k.chords[3], moved) == "Cm",
              "Key moved: its chords with it (a slash bass too): " + theory::symbol(k.chords[0], moved) + " " +
              theory::symbol(k.chords[1], moved) + " " + theory::symbol(k.chords[2], moved) + " " + theory::symbol(k.chords[3], moved));
        bool numeralsKept = true;
        for(size_t i = 0; i < k.chords.size(); ++i) numeralsKept &= theory::roman(k.chords[i], theory::keyAt(k, k.chords[i].beat)) == before[i];
        check(numeralsKept, "Key moved: the numerals stay");
        check(k.chords[4].root == 0 && k.chords[5].root == 5 && k.chords[5].scale, "Key moved: the chords of the next key stay");
        theory::moveKey(k, 16.0, 2);   // the second key: C major -> D major, a scale region too
        check(k.chords[4].root == 2 && k.chords[5].root == 7 && k.chords[5].scale && k.chords[0].root == 0,
              "The second key moved: its regions only (a scale region too)");
        theory::putKey(k, 0.0, 5, 5);   // renamed only
        check(k.chords[0].root == 0, "putKey renames the key: the chords stay");
        theory::Data none;   // no key set: C major's block
        for(const auto& chord : theory::typeChords(none, "C G", 0.0, 4.0, nullptr)) theory::putChord(none, chord);
        theory::moveKey(none, 0.0, 7);
        check(none.keys.size() == 1 && none.keys[0].tonic == 7 && none.keys[0].mode == 0 && none.chords[0].root == 7 && none.chords[1].root == 2,
              "No key set: moved from C major");
    }

    // ---- The chord map.
    {
        harmonybox::Key cMajor;   // C major
        harmonybox::Key aMinor; aMinor.tonic = 9; aMinor.mode = harmonybox::MODE_MINOR;
        auto chord = [](const char* text) { harmonybox::Chord c; harmonybox::parseChord(text, c); return c; };
        auto find = [](const std::vector<theory::MapChord>& map, const char* name) -> const theory::MapChord* {
            for(const auto& m : map) if(m.chord.name(true) == name || m.chord.name(false) == name) return &m;
            return nullptr;
        };
        auto noRepeats = [](const std::vector<theory::MapChord>& map, const harmonybox::Chord& centre) {
            for(size_t a = 0; a < map.size(); ++a) {
                if(map[a].chord.same(centre)) return false;
                for(size_t b = a + 1; b < map.size(); ++b) if(map[a].chord.same(map[b].chord)) return false;
            }
            return true;
        };
        // C in C major: the key's other six, the colours, and L and R (Em, Am) only once, in the key's ring.
        const auto c = chord("C");
        const auto map = theory::chordMap(c, cMajor, false);
        int keyRing = 0;
        for(const auto& m : map) if(m.ring == 1) ++keyRing;
        check(keyRing == 6, "Chord map: the key's six other chords around C");
        check(noRepeats(map, c), "Chord map: no chord twice, never the centre");
        const auto* em = find(map, "Em"); const auto* am = find(map, "Am");
        check(em && em->ring == 1 && am && am->ring == 1, "Chord map: L and R of C (Em, Am) stay in the key's ring");
        const auto* cm = find(map, "Cm"); const auto* ab = find(map, "Ab"); const auto* bb = find(map, "Bb");
        check(cm && ab && ab->ring == 2 && bb && bb->ring == 2, "Chord map: C's parallel minor, and bVI, bVII borrowed");
        check(find(map, "D7") && find(map, "E7") && find(map, "Db"), "Chord map: secondary dominants, the Neapolitan");
        const auto* e = find(map, "E");
        check(e && e->ring == 3, "Chord map: C's chromatic mediant E");
        // G7: its resolution C is the likeliest next; its tritone substitute is there.
        const auto g7 = chord("G7");
        const auto fromG7 = theory::chordMap(g7, cMajor, true);
        const auto* cmaj7 = find(fromG7, "Cmaj7");
        float best = 0.0f;
        for(const auto& m : fromG7) best = std::max(best, m.likely);
        check(cmaj7 && cmaj7->likely >= best - 1e-6f, "Chord map: after G7, Cmaj7 is the likeliest");
        check(find(fromG7, "Db7") != nullptr, "Chord map: G7's tritone substitute");
        check(noRepeats(fromG7, g7), "Chord map (sevenths): no chord twice");
        // Am in A minor: the parallel major's chords are the borrowed ones (D, E, F#m).
        const auto fromAm = theory::chordMap(chord("Am"), aMinor, false);
        const auto* d = find(fromAm, "D");
        check(d && d->ring == 2 && d->relation.find("major") != std::string::npos, "Chord map: A minor borrows D from A major");
        check(noRepeats(fromAm, chord("Am")), "Chord map (minor): no chord twice");
        // A scale region's chord, and a chord with no triad (sus4): rings 1 and 2 only.
        theory::ChordData dorian = theory::fromScale(2, {0, 2, 3, 5, 7, 9, 10}, 0.0, 4.0);
        check(!theory::chordMap(theory::toChord(dorian), cMajor, false).empty(), "Chord map: a scale region's chord is a centre");
        const auto sus = theory::chordMap(chord("Csus4"), cMajor, false);
        check(std::none_of(sus.begin(), sus.end(), [](const auto& m) { return m.ring == 3; }), "Chord map: no P, L, R around a sus4");
    }

    // ---- The chord map's other tabs: Tonnetz, function grid, modal interchange.
    {
        auto chord = [](const char* text) { harmonybox::Chord c; harmonybox::parseChord(text, c); return c; };
        harmonybox::Key cMajor;
        // Tonnetz: C on the up-triangle at the origin; its three edges are Cm (P), Em (L), Am (R).
        int origin = 0; bool up = false;
        check(theory::tonnetzOrigin(chord("C"), origin, up) && up && theory::tonnetzTriad(origin, 0, 0, true).name(false) == "C",
              "Tonnetz: C at the origin, an up-triangle");
        check(theory::tonnetzTriad(origin, 0, 0, false).name(false) == "Em" && theory::tonnetzTriad(origin, -1, 0, false).name(false) == "Am" &&
              theory::tonnetzTriad(origin, 0, -1, false).name(false) == "Cm", "Tonnetz: C's edges are Em (L), Am (R), Cm (P)");
        check(theory::tonnetzOrigin(chord("Am7"), origin, up) && !up && theory::tonnetzTriad(origin, 0, 0, false).name(false) == "Am",
              "Tonnetz: Am7's triad at the origin, a down-triangle");
        check(!theory::tonnetzOrigin(chord("Bdim"), origin, up), "Tonnetz: a diminished chord has no triangle");
        // Function grid: G7 a key dominant, Fm borrowed subdominant, D7 a secondary dominant; no chord twice.
        const auto grid = theory::functionGrid(cMajor, true);
        auto cell = [&](const char* name) -> const theory::GridChord* {
            for(const auto& g : grid) if(g.chord.name(true) == name || g.chord.name(false) == name) return &g;
            return nullptr;
        };
        const auto* g7 = cell("G7"); const auto* fm7 = cell("Fm7"); const auto* d7 = cell("D7"); const auto* cmaj7 = cell("Cmaj7");
        check(g7 && g7->column == 2 && g7->row == 0 && cmaj7 && cmaj7->column == 0 && cmaj7->row == 0, "Function grid: Cmaj7 tonic, G7 dominant, in the key");
        check(fm7 && fm7->column == 1 && fm7->row == 1, "Function grid: Fm7 borrowed, subdominant");
        check(d7 && d7->column == 2 && d7->row == 2 && d7->label == "V7/V", "Function grid: D7 is V7/V");
        bool twice = false;
        for(size_t a = 0; a < grid.size(); ++a) for(size_t b = a + 1; b < grid.size(); ++b) twice = twice || grid[a].chord.same(grid[b].chord);
        check(!twice, "Function grid: no chord twice");
        // Modal interchange on C: Dorian's IV is F, Phrygian's bII is Db, Lydian's II is D, Mixolydian's bVII is Bb.
        const auto modes = theory::modalInterchange(0, false);
        check(modes.size() == harmonybox::NUM_MODES && modes[harmonybox::MODE_DORIAN][3].name(false) == "F" &&
              modes[harmonybox::MODE_PHRYGIAN][1].name(true) == "Db" && modes[harmonybox::MODE_LYDIAN][1].name(false) == "D" &&
              modes[harmonybox::MODE_MIXOLYDIAN][6].name(true) == "Bb", "Modal interchange: the borrowed degrees on C");
        // Bartók's axes in C: C pole and F# counterpole, A and Eb the tonic axis's secondary branch;
        // F, B, D, Ab subdominant (F the pole); G, Db, E, Bb dominant (G the pole).
        auto axis = [&](int root) { return theory::axisOf(root, cMajor); };
        check(axis(0).axis == 0 && axis(0).pole && axis(6).axis == 0 && axis(6).branch == 0 && !axis(6).pole &&
              axis(9).axis == 0 && axis(9).branch == 1 && axis(3).axis == 0 && axis(3).branch == 1, "Axes: the tonic axis C, F#, A, Eb");
        check(axis(5).axis == 1 && axis(5).pole && axis(11).axis == 1 && axis(11).branch == 0 && axis(2).axis == 1 && axis(2).branch == 1 &&
              axis(8).axis == 1, "Axes: the subdominant axis F (pole), B, D, Ab");
        check(axis(7).axis == 2 && axis(7).pole && axis(1).axis == 2 && axis(1).branch == 0 && axis(4).axis == 2 && axis(10).axis == 2,
              "Axes: the dominant axis G (pole), Db, E, Bb");
        harmonybox::Key aMinorKey; aMinorKey.tonic = 9; aMinorKey.mode = harmonybox::MODE_MINOR;
        check(theory::axisOf(9, aMinorKey).pole && theory::axisOf(0, aMinorKey).axis == 0, "Axes: relative to the key's tonic (A minor: A pole, C on its axis)");
        const auto wheel = theory::axisWheel(cMajor, true);
        check(wheel.size() == 24 && wheel[2].chord.name(false) == "G7" && wheel[0].chord.name(false) == "Cmaj7" && wheel[1].chord.name(false) == "Cm7",
              "Axes: the wheel, a major and a minor chord per root round the fifths (G7 on the dominant axis)");
        // likelyAfter: after G7, C first; the centre itself scores 0.
        const auto scores = theory::likelyAfter(chord("G7"), {chord("C"), chord("Am"), chord("G7")}, cMajor);
        check(scores[0] >= scores[1] && scores[2] == 0.0f, "likelyAfter: G7 to C beats G7 to Am; the centre scores 0");
    }

    // ---- A progression loaded from elsewhere (the Load menu, ChordBox's To Harmony track).
    {
        auto chord = [](const char* text) { harmonybox::Chord c; harmonybox::parseChord(text, c); return c; };
        harmonybox::Key dMinor; dMinor.tonic = 2; dMinor.mode = harmonybox::MODE_MINOR;
        theory::Data empty;
        const auto at = theory::writeProgression(empty, {{chord("Dm"), 0.0}, {chord("A7"), 2.0}, {chord("Dm"), 6.0}}, dMinor, 4.0, 4.0, false);
        check(at == std::vector<double>({4.0, 8.0, 10.0}) && empty.chords.size() == 3 && empty.chords[1].length == 2.0 && empty.chords[2].length == 6.0,
              "writeProgression: one after another from the start, a bar where no length");
        check(empty.keys.size() == 1 && empty.keys[0].beat == 0.0 && empty.keys[0].tonic == 2 && empty.keys[0].mode == harmonybox::MODE_MINOR,
              "writeProgression: no key yet: its key from the start of the song");
        theory::Data keyed;
        keyed.keys = {{0.0, 0, 0}};   // C major
        theory::writeProgression(keyed, {{chord("Dm"), 0.0}}, dMinor, 4.0, 4.0, false);
        check(keyed.keys.size() == 1 && keyed.keys[0].tonic == 0, "writeProgression: a key there stays (not forced)");
        theory::writeProgression(keyed, {{chord("Dm"), 0.0}}, dMinor, 4.0, 4.0, true);
        check(keyed.keys.size() == 3 && theory::keyAt(keyed, 5.0).tonic == 2 && theory::keyAt(keyed, 9.0).tonic == 0,
              "writeProgression: forced, its key for its bars, the song's after");
    }

    if(failures > 0) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << "Harmony passed: a key moved with its chords, chord groups (moved, stretched, placed), piano tools follow with no roll open (one step), scales as regions (typed, as chords and as scales, follow, save), typing (symbols, numerals, bars), writing over, keys, palette, follower scales, roll masks, "
                 "save/load, undo, Global Pitch following, the chord map (and its Tonnetz, grid, modes, axes), loaded progressions.\n";
    return 0;
}
'''

if __name__ == '__main__':
    sources = [str(p) for p in (native.ADDON / 'src').rglob('*.cpp')]
    sources += ['src/Managers/ofxOceanodeScheduling.cpp', 'src/Controls/ofxOceanodeBaseController.cpp']
    includes = [native.ADDON / 'src', *sorted({p.parent for p in (native.ADDON / 'src').rglob('*.h')})]
    native.fixture.main(extra_sources=sources, extra_includes=includes)
