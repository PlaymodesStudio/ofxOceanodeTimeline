#!/usr/bin/env python3
"""Patterns: the same tracks holding a different set of clips per pattern.

A timeline starts on pattern 0 (shown as 1) and saves exactly as before.
Switching swaps which clips sit on every track, and playback follows at once;
other patterns' clips keep their ids and are saved with their pattern. Undo
survives a switch (it goes back to the pattern the edit was made in); a
duplicated track copies every pattern. Copy and paste between patterns:
pattern_clipboard_regression.py.
"""
import timeline_regression as fixture

CASES = fixture.CASES.split('int main()')[0] + r'''
int main() {
    ofSeedRandom();
    ofxOceanodeContainer owner;
    owner.transport->setDriverMode(TransportDriverMode::External);
    ofParameter<float> controlValue("Control", 0, 0, 1);
    ofxOceanodeParameter<float> control; control.bindParameter(controlValue);
    owner.targets[control.getEscapedName()] = &control;
    TestTimeline model(&owner);
    model.setSchedulingEnabled(false);
    const auto ref = model.getEditTarget();
    auto& sequence = *model.timelineFor(ref);
    const auto t = model.createTrack("Control");
    const auto b = model.addBinding(t, control);
    auto numberClip = [&](double start, float value) {
        const auto clip = model.createClip(t, "Value", start, 4);
        const auto lane = model.createLane(t, clip, "Value", ofxOceanodeTimelineLaneType::Number);
        model.addBindingToLane(t, clip, lane, b);
        model.setClipNumber(t, clip, lane, 0, value);
        return clip;
    };
    // Pattern 0 is what a timeline always was: nothing new saved.
    assert(model.getPattern(ref) == 0);
    const auto first = numberClip(0, 0.25f);
    owner.transport->play();
    model.update(); near(controlValue, 0.25);
    {
        const auto saved = model.toJson();
        const auto& timeline = saved["timelines"][0];
        assert(!timeline.contains("pattern"));
        for(const auto& clip : timeline["tracks"][0]["clips"]) assert(!clip.contains("pattern"));
    }
    // Another pattern: the same track, no clips; the old one stops driving.
    assert(model.setPattern(ref, 1));
    assert(!model.setPattern(ref, 1));
    assert(model.getPattern(ref) == 1);
    assert(model.getTrack(t)->clips.empty());
    assert(model.getClip(t, first) == nullptr);
    controlValue = 0.9f;
    model.update(); model.applyAutomation(); near(controlValue, 0.9);
    const auto second = numberClip(0, 0.75f);
    assert(second != first);
    model.update(); near(controlValue, 0.75);
    // Back: the first pattern's clip, with its id, plays again.
    assert(model.setPattern(ref, 0));
    assert(model.getTrack(t)->clips.size() == 1 && model.getClip(t, first) != nullptr);
    model.update(); near(controlValue, 0.25);
    // Saved on pattern 1 and loaded: still on 1, both patterns there.
    model.setPattern(ref, 1);
    {
        const auto saved = model.toJson();
        assert(saved["timelines"][0].value("pattern", 0) == 1);
        model.fromJson(saved);
        auto& loaded = *model.timelineFor(model.getEditTarget());
        assert(loaded.pattern == 1);
        assert(model.getTrack(t)->clips.size() == 1 && model.getClip(t, second) != nullptr);
        assert(model.getTrack(t)->patternClips.count(0) == 1);
        model.update(); near(controlValue, 0.75);
        model.setPattern(model.getEditTarget(), 0);
        assert(model.getClip(t, first) != nullptr);
        model.update(); near(controlValue, 0.25);
    }
    auto& seq = *model.timelineFor(model.getEditTarget());
    const auto at = model.getEditTarget();
    // The saved content reads the same on any pattern (undo compares it).
    {
        model.setPattern(at, 1);
        const auto onOne = model.toJson()["timelines"][0]["tracks"];
        model.setPattern(at, 0);
        assert(model.toJson()["timelines"][0]["tracks"] == onOne);
    }
    // Undo across a switch: back to the pattern the edit was made in.
    model.setPattern(at, 1);
    {
        const auto lane = model.getClip(t, second)->lanes.front().id;
        model.beginTimelineEdit(); model.setClipNumber(t, second, lane, 0, 0.5f); model.endTimelineEdit();
    }
    model.setPattern(at, 0);
    assert(model.undoTimelineEdit());
    assert(model.getPattern(at) == 1);
    model.update(); near(controlValue, 0.75);
    assert(model.redoTimelineEdit());
    model.update(); near(controlValue, 0.5);
    // Another pattern with a clip, for the duplicate below.
    model.setPattern(at, 2);
    numberClip(2, 0.5f);
    // A duplicated track copies every pattern, with ids of its own.
    const auto dup = model.duplicateTrack(t);
    assert(!dup.empty());
    const auto* duplicate = model.getTrack(dup);
    assert(duplicate->clips.size() == 1 && duplicate->patternClips.size() == 2);
    std::set<std::string> ids;
    for(const auto& track : seq.tracks) {
        for(const auto& clip : track.clips) assert(ids.insert(clip.id).second);
        for(const auto& stored : track.patternClips) for(const auto& clip : stored.second) assert(ids.insert(clip.id).second);
    }
    assert(seq.lastUsedPattern() == 2);
    // A new clip's id never repeats one kept in another pattern.
    model.setPattern(at, 3);
    for(int i = 0; i < 6; ++i) assert(ids.insert(model.createClip(t, "New", i * 4.0, 4)).second);
    std::cout << "pattern_regression: ok\n";
    return 0;
}
'''

if __name__ == '__main__':
    fixture.main(cases=CASES)
