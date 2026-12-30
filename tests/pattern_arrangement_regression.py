#!/usr/bin/env python3
"""Sequencing patterns: blocks placing a timeline, each playing one pattern.

An arrangement timeline places the pattern timeline with clips that each
name a pattern (placedPattern). Each block plays its pattern whatever the
pattern timeline shows; a block with none (-1) follows it. New blocks take
the pattern shown once the timeline uses several; block lengths are a pass
of their own pattern. Saved and loaded with the clip.
"""
import timeline_regression as fixture

CASES = fixture.CASES.split('int main()')[0] + r'''
int main() {
    ofSeedRandom();
    ofxOceanodeContainer nest;
    nest.transport->setDriverMode(TransportDriverMode::FrameStep);
    ofParameter<float> value("Value", 0, 0, 1);
    ofxOceanodeParameter<float> target; target.bindParameter(value);
    nest.targets[target.getEscapedName()] = &target;
    TestTimeline model(&nest);
    model.setSchedulingEnabled(false);
    // The pattern timeline: one track, a clip per pattern with its own value.
    const auto patsId = model.createTimeline("", "Patterns");
    const ofxOceanodeTimelineManager::TimelineRef pats{"", patsId};
    auto* patsSequence = model.timelineFor(pats);
    const auto t = model.createTrack(*patsSequence, "Bass");
    const auto b = model.addBinding(*patsSequence, t, target);
    auto patternClip = [&](int pattern, float v, double length) {
        model.setPattern(pats, pattern);
        const auto c = model.createClip(*patsSequence, t, "P", 0, length);
        const auto l = model.createLane(*patsSequence, t, c, "Value", ofxOceanodeTimelineLaneType::Number);
        model.addBindingToLane(*patsSequence, t, c, l, b);
        model.setClipNumber(*patsSequence, t, c, l, 0, v);
    };
    patternClip(0, 0.2f, 4);
    patternClip(1, 0.6f, 4);
    patternClip(2, 0.9f, 8);   // a longer pattern
    model.setPattern(pats, 0);
    // The arrangement: the main timeline places Patterns.
    auto& song = model.editSequence();
    const auto placing = model.createTimelineTrack(song, pats);
    assert(!placing.empty());
    auto block = [&](double start, int pattern) {
        const auto c = model.createMacroClip(song, placing, start);
        assert(!c.empty());
        // (Shown: pattern 1, the timeline uses several: a new block takes it.)
        assert(model.getClip(song, placing, c)->placedPattern == 0);
        model.setPlacedPattern(song, placing, c, pattern);
        return c;
    };
    const auto b0 = block(0, 0);
    const auto b1 = block(4, 1);
    const auto b2 = block(8, 0);
    const auto b3 = block(12, 2);
    const auto b4 = block(20, -1);
    near(model.getClip(song, placing, b0)->durationBeats, 4.0);
    near(model.getClip(song, placing, b3)->durationBeats, 8.0);       // a pass of pattern 3
    near(model.getClip(song, placing, b3)->contentDurationBeats, 8.0);
    near(model.macroPassLength(song, *model.getTrack(song, placing), 2), 8.0);
    near(model.macroPassLength(song, *model.getTrack(song, placing), 1), 4.0);
    auto at = [&](double beat) {
        nest.transport->seekToBeat(beat);
        nest.transport->latchFrameState();
        model.update();
    };
    nest.transport->play();
    at(1.0);  near(value, 0.2f);
    at(5.0);  near(value, 0.6f);
    at(9.0);  near(value, 0.2f);
    at(13.0); near(value, 0.9f);
    at(19.0); near(value, 0.9f);
    at(21.0); near(value, 0.2f);   // follows: Patterns is on pattern 1
    // The pattern timeline shown on another pattern: the blocks keep theirs,
    // the following one plays the one shown.
    model.setPattern(pats, 1);
    at(1.0);  near(value, 0.2f);
    at(13.0); near(value, 0.9f);
    at(21.0); near(value, 0.6f);
    model.setPattern(pats, 0);
    // Stepping across block edges, frame by frame.
    at(3.5);
    auto step = [&](double seconds) { nest.transport->advanceFrameStep(seconds); nest.transport->latchFrameState(); model.update(); };
    for(int i = 0; i < 6; ++i) step(0.1);   // past beat 4 at 120 BPM
    near(value, 0.6f);
    // Edited while placed: a block of that pattern plays the edit.
    model.setPattern(pats, 1);
    {
        auto& clip = model.getTrack(*patsSequence, t)->clips.front();
        model.setClipNumber(*patsSequence, t, clip.id, clip.lanes.front().id, 0, 0.4f);
    }
    model.setPattern(pats, 0);
    at(5.0); near(value, 0.4f);
    // A reversed block of a pattern plays that pattern (mirrored).
    assert(model.reverseClip(song, placing, b1) && model.getClip(song, placing, b1)->reversed);
    at(5.0); near(value, 0.4f);
    assert(model.reverseClip(song, placing, b1) && !model.getClip(song, placing, b1)->reversed);
    // Saved and loaded.
    const auto saved = model.toJson();
    model.fromJson(saved);
    auto& loaded = model.editSequence();
    assert(model.getClip(loaded, placing, b1)->placedPattern == 1);
    assert(model.getClip(loaded, placing, b3)->placedPattern == 2);
    assert(model.getClip(loaded, placing, b4)->placedPattern == -1);
    at(13.0); near(value, 0.9f);
    at(5.0);  near(value, 0.4f);
    (void)b2;
    // Make an arrangement: a new timeline placing Patterns, a clip per pattern.
    auto* patterns = model.timelineFor(pats);
    assert(patterns != nullptr && patterns->usedPatterns() == std::vector<int>({0, 1, 2}));
    const auto songRef = model.makeArrangement(pats);
    assert(!songRef.timeline.empty());
    {
        auto* arrangement = model.timelineFor(songRef);
        assert(arrangement->tracks.size() == 1 && arrangement->tracks[0].clips.size() == 3);
        const auto& made = arrangement->tracks[0].clips;
        assert(made[0].placedPattern == 0 && made[1].placedPattern == 1 && made[2].placedPattern == 2);
        near(made[0].startBeat, 0.0); near(made[1].startBeat, 4.0); near(made[2].startBeat, 8.0);
        near(made[2].durationBeats, 8.0);
        assert(made[1].name == "P2");
    }
    // Print the main arrangement into a new pattern: every block written out.
    int skipped = -1;
    const int printed = model.printArrangement(loaded, placing, &skipped);
    assert(printed == 3 && skipped == 0);
    {
        patterns = model.timelineFor(pats);
        const auto& written = model.getTrack(*patterns, t)->patternClips.at(3);
        std::vector<double> starts;
        for(const auto& clip : written) starts.push_back(clip.startBeat);
        std::sort(starts.begin(), starts.end());
        assert(starts == std::vector<double>({0.0, 4.0, 8.0, 12.0, 20.0}));
        std::set<std::string> ids;
        for(const auto& track : patterns->tracks) {
            for(const auto& clip : track.clips) assert(ids.insert(clip.id).second);
            for(const auto& stored : track.patternClips) for(const auto& clip : stored.second) assert(ids.insert(clip.id).second);
        }
    }
    // Played as one pattern (the following block shows pattern 4 from beat 20).
    model.setPattern(pats, 3);
    at(21.0); near(value, 0.2f);
    std::cout << "pattern_arrangement_regression: ok\n";
    return 0;
}
'''

if __name__ == '__main__':
    fixture.main(cases=CASES)
