#!/usr/bin/env python3
"""Copy and move clips between tracks of the same instrument in different macros."""
import timeline_regression as fixture

CASES = fixture.CASES.split('int main()')[0] + r'''
int main() {
    ofSeedRandom();
    ofxOceanodeContainer owner;
    std::vector<std::unique_ptr<ofParameter<float>>> values;
    std::vector<std::unique_ptr<ofxOceanodeParameter<float>>> parameters;
    TestTimeline model(&owner);
    // A binding on `track` for the parameter at `path` (a path as the patch
    // names it: macros, node instance, parameter).
    auto bind = [&](const std::string& track, const std::string& path) {
        values.push_back(std::make_unique<ofParameter<float>>("P" + ofToString(values.size()), 0, 0, 127));
        parameters.push_back(std::make_unique<ofxOceanodeParameter<float>>());
        parameters.back()->bindParameter(*values.back());
        owner.targets[parameters.back()->getEscapedName()] = parameters.back().get();
        const auto id = model.addBinding(track, *parameters.back());
        assert(!id.empty());
        model.getTrack(track)->bindings.back().parameterPath = path;
        owner.targets[path] = parameters.back().get();
        return id;
    };
    struct Wasp { std::string track, pitch, gate, cut, res, group; };
    auto wasp = [&](const std::string& name, const std::string& node) {
        Wasp w;
        w.track = model.createTrack(name);
        w.pitch = bind(w.track, node + "/Pitch");
        w.gate = bind(w.track, node + "/Gate");
        w.cut = bind(w.track, node + "/Notecut");
        w.res = bind(w.track, node + "/Noteres");
        w.group = model.createNoteGroup(w.track, name, w.pitch, w.gate, "");
        assert(!w.group.empty());
        return w;
    };
    const auto growl = wasp("Growl", "Macro 2::SC_WaspBox*_1");
    const auto slide = wasp("Slide", "Macro 5::SC_WaspBox*_2");

    // A wasp phrase: notes with per-note cutoff and resonance, and a curve on the cutoff.
    const auto phrase = model.createNoteGroupClip(growl.track, growl.group, "Phrase", 0, 8);
    {
        auto& roll = model.getClip(growl.track, phrase)->lanes.front();
        roll.expressionIds = {growl.cut, growl.res};
        roll.bindingIds = {growl.pitch, growl.gate, growl.cut, growl.res};
        ofxOceanodeTimelinePianoNote note;
        note.pitch = 41;
        note.expression = {{growl.cut, 0.25f}, {growl.res, 0.75f}};
        roll.pianoNotes = {note};
    }
    const auto curve = model.createLane(growl.track, phrase, "Cutoff", ofxOceanodeTimelineLaneType::Curve);
    model.getLane(growl.track, phrase, curve)->bindingIds = {growl.cut};
    model.getLane(growl.track, phrase, curve)->targetProbability = {{"Macro 2::SC_WaspBox*_1/Notecut", 0.5f}};

    auto expectOn = [&](const Wasp& w, const ofxOceanodeTimelineClip& clip) {
        assert(clip.lanes.size() == 2);
        const auto& roll = clip.lanes[0];
        assert(roll.pianoPitchBindingId == w.pitch && roll.pianoGateBindingId == w.gate);
        assert((roll.bindingIds == std::vector<std::string>{w.pitch, w.gate, w.cut, w.res}));
        assert((roll.expressionIds == std::vector<std::string>{w.cut, w.res}));
        assert(roll.pianoNotes.size() == 1 && roll.pianoNotes[0].pitch == 41);
        assert(roll.pianoNotes[0].expression.at(w.cut) == 0.25f && roll.pianoNotes[0].expression.at(w.res) == 0.75f);
        const auto& cutoff = clip.lanes[1];
        assert((cutoff.bindingIds == std::vector<std::string>{w.cut}));
        const auto& path = model.getBinding(w.track, w.cut)->parameterPath;
        assert(cutoff.targetProbability.size() == 1 && cutoff.targetProbability.at(path) == 0.5f);
    };

    // A copy to the other wasp: every target found by its name, past the macro and instance.
    const auto copy = model.duplicateClip(growl.track, phrase, slide.track, 16);
    assert(!copy.empty());
    expectOn(slide, *model.getClip(slide.track, copy));

    // A pluck has pitch and gate, not the wasp's filter: the notes play it,
    // the per-note filter values go, the cutoff curve stays with no target.
    const auto pluck = model.createTrack("Pluck");
    const auto pluckPitch = bind(pluck, "SC_steampipeBox_1/Pitch"), pluckGate = bind(pluck, "SC_steampipeBox_1/Gate");
    model.createNoteGroup(pluck, "Pluck", pluckPitch, pluckGate, "");
    const auto onPluck = model.duplicateClip(growl.track, phrase, pluck, 0);
    assert(!onPluck.empty());
    {
        const auto& clip = *model.getClip(pluck, onPluck);
        assert(clip.lanes.size() == 2);
        assert(clip.lanes[0].pianoPitchBindingId == pluckPitch && clip.lanes[0].pianoGateBindingId == pluckGate);
        assert(clip.lanes[0].expressionIds.empty() && clip.lanes[0].pianoNotes[0].expression.empty());
        assert(clip.lanes[1].bindingIds.empty() && clip.lanes[1].targetProbability.empty());
    }
    {
        // Saved and loaded, the lane with no target is still there.
        const auto saved = model.toJson();
        TestTimeline restored(&owner);
        restored.fromJson(saved);
        const auto* clip = restored.getClip(pluck, onPluck);
        assert(clip != nullptr && clip->lanes.size() == 2 && clip->lanes[1].bindingIds.empty() &&
               clip->lanes[1].type == ofxOceanodeTimelineLaneType::Curve);
        assert(clip->lanes[0].pianoPitchBindingId == pluckPitch);
    }

    // Two instruments on one track: a parameter goes to the same type of node
    // first, and a role's partner to the node its first role found.
    const auto keys = model.createTrack("Keys");
    const auto keysPitch = bind(keys, "SC_analogBox_1/Pitch"), keysGate = bind(keys, "SC_analogBox_1/Gate");
    const auto keysGroup = model.createNoteGroup(keys, "Keys", keysPitch, keysGate, "");
    const auto pad = model.createTrack("Pad");
    bind(pad, "SC_polycombBox_1/Pitch"); bind(pad, "SC_polycombBox_1/Gate");
    const auto padPitch = bind(pad, "SC_analogBox_2/Pitch"), padGate = bind(pad, "SC_analogBox_2/Gate");
    model.createNoteGroup(pad, "Pad", padPitch, padGate, "");
    const auto chords = model.createNoteGroupClip(keys, keysGroup, "Chords", 0, 4);
    const auto onPad = model.duplicateClip(keys, chords, pad, 0);
    assert(!onPad.empty());
    assert(model.getClip(pad, onPad)->lanes[0].pianoPitchBindingId == padPitch);
    assert(model.getClip(pad, onPad)->lanes[0].pianoGateBindingId == padGate);

    // A move keeps the clip's id, timing and group, and points its lanes at the new track.
    const auto other = model.createClip(growl.track, "Other", 12, 2);
    const auto group = model.groupClips({{growl.track, phrase}, {growl.track, other}});
    assert(!group.empty());
    const auto original = *model.getClip(growl.track, phrase);
    auto& sequence = model.editSequence();
    // Dragged over the pluck on the way: what the pluck lacks is not lost.
    assert(model.moveClipToTrack(sequence, growl.track, phrase, pluck, growl.track, &original.lanes));
    assert(model.getClip(growl.track, phrase) == nullptr && model.getClip(pluck, phrase) != nullptr);
    assert(model.getClip(pluck, phrase)->lanes[1].bindingIds.empty());
    assert(model.moveClipToTrack(sequence, pluck, phrase, slide.track, growl.track, &original.lanes));
    expectOn(slide, *model.getClip(slide.track, phrase));
    assert(model.getClip(slide.track, phrase)->startBeat == original.startBeat);
    assert(model.getGroupForClip(slide.track, phrase) != nullptr &&
           model.getGroupForClip(slide.track, phrase)->id == group);
    // Back where it started: exactly as it was.
    assert(model.moveClipToTrack(sequence, slide.track, phrase, growl.track, growl.track, &original.lanes));
    expectOn(growl, *model.getClip(growl.track, phrase));
    // Without a snapshot, it is matched from the track it is on.
    assert(model.moveClipToTrack(growl.track, phrase, slide.track));
    expectOn(slide, *model.getClip(slide.track, phrase));

    // Clips stay on tracks of their kind.
    const auto wave = model.createWaveTrack("Wave");
    assert(!model.moveClipToTrack(slide.track, phrase, wave));
    assert(model.duplicateClip(slide.track, phrase, wave, 0).empty());
    const auto marker = model.createTrack("Markers");
    model.getTrack(marker)->isMarkerTrack = true;
    assert(!model.moveClipToTrack(slide.track, phrase, marker));
    assert(model.getClip(slide.track, phrase) != nullptr);
    std::cout << "Clip move across tracks passed: name matching, unbound lanes, two instruments, moves, kinds.\n";
}
'''
if __name__ == '__main__': fixture.main(cases=CASES)
