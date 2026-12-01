#!/usr/bin/env python3
"""Stretching a clip from its left edge keeps its end and scales what it plays.

After stretchClipStart the clip ends where it did, and the value at a beat is
the value the clip had at the beat that scales onto it about that end: at
end - k * (end - t) it plays what it played at t, k being new length / old
length. Covered: a one-shot clip, a stretched one-shot, and a repeating clip
with a partial last repeat and a content offset, each made longer and
shorter; the start held at beat 0 and at the clip's shortest; a lane's in
and out points scaling with the clip.
"""
import clip_mute_regression as fixture

CASES = fixture.CASES.split('int main()')[0] + r'''
int main() {
    ofSeedRandom();
    ofxOceanodeContainer owner;
    owner.transport->setDriverMode(TransportDriverMode::External);
    ofParameter<float> value("Value", 0, 0, 1);
    ofxOceanodeParameter<float> parameter;
    parameter.bindParameter(value);
    owner.targets[parameter.getEscapedName()] = &parameter;
    TestTimeline model(&owner); model.setSchedulingEnabled(false);
    owner.transport->play();
    auto sample = [&](double beat) {
        owner.transport->seekToBeat(beat); model.update(); model.applyAutomation();
        return value.get();
    };
    auto check = [&](const char* name, double start, double duration, double content, bool repeat, double offset, double newStart) {
        const auto t = model.createTrack("Stretch");
        const auto b = model.addBinding(t, parameter);
        const auto c = model.createClip(t, "Clip", start, duration);
        model.setClipContentDuration(t, c, content, repeat);
        model.setClipTiming(t, c, start, duration);
        const auto laneId = model.createLane(t, c, "Curve", ofxOceanodeTimelineLaneType::Curve);
        model.addBindingToLane(t, c, laneId, b);
        model.getLane(t, c, laneId)->curvePoints = {{0.0, 0.1f}, {1.0, 0.9f}, {2.0, 0.3f}, {content, 0.7f}};
        model.setClipContentOffset(t, c, offset);
        const double end = start + duration;
        std::vector<double> beats;
        for(double local = 0.11; local < duration; local += 0.23) beats.push_back(start + local);
        std::vector<float> before;
        for(double beat : beats) before.push_back(sample(beat));
        const bool repeated = model.getClip(t, c)->repeatContent;
        assert(model.stretchClipStart(t, c, newStart));
        const auto* clip = model.getClip(t, c);
        near(clip->startBeat, newStart);
        near(clip->startBeat + clip->durationBeats, end);
        assert(clip->repeatContent == repeated);
        const double k = (end - newStart) / duration;
        for(size_t i = 0; i < beats.size(); ++i) {
            const float after = sample(end - k * (end - beats[i]));
            if(std::abs(after - before[i]) > 0.01f) {
                std::cerr << name << ": at " << beats[i] << ": " << before[i] << " before vs " << after << " stretched\n";
                std::abort();
            }
        }
        model.removeTrack(t);
    };
    check("one-shot, longer", 4, 3, 3, false, 0, 2);
    check("one-shot, shorter", 4, 3, 3, false, 0, 5.5);
    check("stretched one-shot", 4, 6, 3, false, 0, 1);
    check("repeating, partial last repeat, offset, longer", 4, 7, 3, true, 0.75, 0.5);
    check("repeating, partial last repeat, offset, shorter", 4, 7, 3, true, 0.75, 8);

    // The start is held at beat 0 and short of the end; the end never moves.
    const auto t = model.createTrack("Limits");
    const auto c = model.createClip(t, "Clip", 2, 4);
    const auto laneId = model.createLane(t, c, "Curve", ofxOceanodeTimelineLaneType::Curve);
    auto* lane = model.getLane(t, c, laneId);
    lane->windowInBeats = 1.0; lane->windowOutBeats = 3.0;
    assert(model.stretchClipStart(t, c, -3));
    near(model.getClip(t, c)->startBeat, 0); near(model.getClip(t, c)->durationBeats, 6);
    // A lane's in and out points stretch with what they frame.
    near(model.getLane(t, c, laneId)->windowInBeats, 1.5); near(model.getLane(t, c, laneId)->windowOutBeats, 4.5);
    assert(model.stretchClipStart(t, c, 20));
    near(model.getClip(t, c)->startBeat + model.getClip(t, c)->durationBeats, 6);
    near(model.getClip(t, c)->durationBeats, 1.0 / 24.0);
    assert(!model.stretchClipStart(t, "missing", 1));
    std::cout << "Stretch start passed: one-shot, stretched and repeating clips made longer and shorter keep their end "
                 "and what they play; limits; lane in and out points.\n";
}
'''
if __name__ == '__main__':
    fixture.fixture.main(cases=CASES)
