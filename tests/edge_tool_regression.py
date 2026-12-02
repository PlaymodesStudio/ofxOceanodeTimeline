#!/usr/bin/env python3
"""The Edge tool's three edits work on both edges of a clip and are undone by
moving the edge back.

Trim of the start (resizeClipStart) hides content without losing it: what the
clip still shows plays as before, the hidden part is kept with the clip
(hiddenStart, saved in the preset) and trimming back out restores the lane
exactly; out past it adds empty time. A note the trim cuts through is one note
again afterwards. Repeat of the start turns repeats on and keeps what was
playing where it is. A Wave clip's Trim moves the slice of the file it plays
(both edges, as far as the file goes, at the same speed), Repeat loops that
slice and Stretch changes its speed. A clip that shows repeats keeps them under
Trim (a looping Wave clip too): it shows more or fewer of them. One set to
repeat that shows a single pass has none to keep: Trim adds empty time.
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
    ofParameter<float> pitches("Pitch", 72, 0, 127), gates("Gate", 1, 0, 1);
    ofxOceanodeParameter<float> pitch, gate;
    pitch.bindParameter(pitches); gate.bindParameter(gates);
    owner.targets[pitch.getEscapedName()] = &pitch;
    owner.targets[gate.getEscapedName()] = &gate;
    TestTimeline model(&owner); model.setSchedulingEnabled(false);
    owner.transport->play();
    auto sample = [&](double beat) {
        owner.transport->seekToBeat(beat); model.update(); model.applyAutomation();
        return value.get();
    };
    const auto Trim = ofxOceanodeTimelineEndEdit::Trim;
    const auto Repeat = ofxOceanodeTimelineEndEdit::Repeat;
    const auto Stretch = ofxOceanodeTimelineEndEdit::Stretch;

    // ---- Trim of the start: a curve ----
    {
        const auto t = model.createTrack("Trim");
        const auto b = model.addBinding(t, parameter);
        const auto c = model.createClip(t, "Clip", 4, 4);
        model.setClipContentDuration(t, c, 4, false);
        const auto laneId = model.createLane(t, c, "Curve", ofxOceanodeTimelineLaneType::Curve);
        model.addBindingToLane(t, c, laneId, b);
        model.getLane(t, c, laneId)->curvePoints = {{0.0, 0.1f}, {1.0, 0.9f}, {2.5, 0.3f}, {4.0, 0.7f}};
        const auto original = model.getLane(t, c, laneId)->curvePoints;
        std::vector<double> beats;
        for(double local = 0.11; local < 4.0; local += 0.23) beats.push_back(4.0 + local);
        std::vector<float> before;
        for(double beat : beats) before.push_back(sample(beat));
        auto same = [&](double from, const char* what) {
            for(size_t i = 0; i < beats.size(); ++i) {
                if(beats[i] < from) continue;
                const float after = sample(beats[i]);
                if(std::abs(after - before[i]) > 0.01f) {
                    std::cerr << what << ": at " << beats[i] << ": " << before[i] << " before vs " << after << "\n";
                    std::abort();
                }
            }
        };
        // In: the start is hidden, the rest plays as it did.
        assert(model.resizeClipStart(t, c, 5.3, Trim));
        near(model.getClip(t, c)->startBeat, 5.3); near(model.getClip(t, c)->durationBeats, 2.7);
        near(model.getClip(t, c)->contentDurationBeats, 2.7);
        assert(model.getClip(t, c)->hiddenStart != nullptr && !model.getClip(t, c)->repeatContent);
        near(model.getClip(t, c)->hiddenStart->contentDurationBeats, 1.3);
        same(5.3, "trimmed in");
        // It is saved with the clip.
        {
            const auto saved = model.toJson();
            TestTimeline restored(&owner); restored.fromJson(saved);
            assert(restored.getClip(t, c) != nullptr && restored.getClip(t, c)->hiddenStart != nullptr);
            near(restored.getClip(t, c)->hiddenStart->contentDurationBeats, 1.3);
            assert(restored.resizeClipStart(t, c, 4, Trim));
            assert(restored.getLane(t, c, laneId)->curvePoints.size() == original.size());
        }
        // Further in, then back out to where it was: the lane is as written.
        assert(model.resizeClipStart(t, c, 6.5, Trim));
        near(model.getClip(t, c)->hiddenStart->contentDurationBeats, 2.5);
        same(6.5, "trimmed further in");
        assert(model.resizeClipStart(t, c, 4, Trim));
        near(model.getClip(t, c)->startBeat, 4); near(model.getClip(t, c)->durationBeats, 4);
        near(model.getClip(t, c)->contentDurationBeats, 4);
        assert(model.getClip(t, c)->hiddenStart == nullptr);
        const auto& points = model.getLane(t, c, laneId)->curvePoints;
        assert(points.size() == original.size());
        for(size_t i = 0; i < points.size(); ++i) { near(points[i].beat, original[i].beat); near(points[i].value, original[i].value); }
        same(4, "trimmed back out");
        // Out past the content: empty time, and back.
        assert(model.resizeClipStart(t, c, 2, Trim));
        near(model.getClip(t, c)->startBeat, 2); near(model.getClip(t, c)->durationBeats, 6);
        near(model.getClip(t, c)->contentDurationBeats, 6);
        same(4, "extended");
        assert(model.resizeClipStart(t, c, 4, Trim));
        near(model.getClip(t, c)->startBeat, 4); near(model.getClip(t, c)->durationBeats, 4);
        same(4, "extended and back");
        // The end stays; the start stops short of it.
        assert(model.resizeClipStart(t, c, 20, Trim));
        near(model.getClip(t, c)->startBeat + model.getClip(t, c)->durationBeats, 8);
        assert(model.resizeClipStart(t, c, 4, Trim));
        same(4, "all but hidden and back");
        assert(!model.resizeClipStart(t, "missing", 1, Trim));

        // ---- Repeat of the start ----
        // (What the trims hid stays hidden: only what the clip shows repeats.)
        assert(model.resizeClipStart(t, c, 1.5, Repeat));
        const auto* clip = model.getClip(t, c);
        assert(clip->repeatContent);
        near(clip->startBeat, 1.5); near(clip->durationBeats, 6.5); near(clip->contentDurationBeats, 4);
        near(clip->contentStretch, 1);
        same(4, "repeated at the start");
        // (The repeat before plays what the clip plays one cycle later.)
        for(size_t i = 0; i < beats.size(); ++i)
            if(beats[i] - 4.0 >= 1.5 && beats[i] - 4.0 < 3.9) assert(std::abs(sample(beats[i] - 4.0) - before[i]) <= 0.01f);
        // Trim keeps the repeats of a clip that shows them: it adds them and
        // takes them off as Repeat does, at either edge.
        assert(ofxOceanodeTimelineClipTime::showsRepeats(*model.getClip(t, c)));
        assert(model.resizeClipEnd(t, c, 9, Trim));
        assert(model.getClip(t, c)->repeatContent);
        near(model.getClip(t, c)->durationBeats, 9); near(model.getClip(t, c)->contentDurationBeats, 4);
        same(4, "repeats added at the end");
        assert(model.resizeClipEnd(t, c, 6.5, Trim));
        assert(model.resizeClipStart(t, c, 4, Trim));
        assert(model.getClip(t, c)->repeatContent);
        near(model.getClip(t, c)->startBeat, 4); near(model.getClip(t, c)->durationBeats, 4);
        near(ofxOceanodeTimelineClipTime::contentOffset(*model.getClip(t, c)), 0);
        same(4, "repeats taken off again");
        // One pass left: no repeats to keep, so Trim adds empty time (a one-shot).
        assert(!ofxOceanodeTimelineClipTime::showsRepeats(*model.getClip(t, c)));
        assert(model.resizeClipEnd(t, c, 6, Trim));
        assert(!model.getClip(t, c)->repeatContent);
        near(model.getClip(t, c)->durationBeats, 6); near(model.getClip(t, c)->contentDurationBeats, 6);
        same(4, "empty time after one pass");
        model.removeTrack(t);
    }

    // ---- Trim of the start: a note it cuts through ----
    {
        const auto t = model.createTrack("Notes");
        const auto pb = model.addBinding(t, pitch), gb = model.addBinding(t, gate);
        const auto group = model.createNoteGroup(t, "Notes", pb, gb, "");
        std::string lane;
        const auto c = model.createNoteGroupClip(t, group, "Phrase", 0, 4, &lane);
        model.getLane(t, c, lane)->pianoNotes = {{0.5, 2, 60, 0.8f, 1}, {3, 0.5, 62, 0.8f, 1}};
        assert(model.resizeClipStart(t, c, 1.5, Trim));
        {
            const auto& notes = model.getLane(t, c, lane)->pianoNotes;
            assert(notes.size() == 2);
            near(notes[0].startBeat, 0); near(notes[0].durationBeats, 1); assert(notes[0].pitch == 60);
            near(notes[1].startBeat, 1.5); near(notes[1].durationBeats, 0.5); assert(notes[1].pitch == 62);
        }
        assert(model.resizeClipStart(t, c, 0, Trim));
        {
            const auto& notes = model.getLane(t, c, lane)->pianoNotes;
            assert(notes.size() == 2);
            near(notes[0].startBeat, 0.5); near(notes[0].durationBeats, 2); assert(notes[0].pitch == 60);
            near(notes[1].startBeat, 3); near(notes[1].durationBeats, 0.5); assert(notes[1].pitch == 62);
        }
        model.removeTrack(t);
    }

    // ---- A Wave clip: the slice of its file ----
    {
        const auto wt = model.createWaveTrack("Audio");
        const auto wc = model.createClip(wt, "Clip", 4, 8);
        auto reset = [&](bool reverse) {
            auto* w = model.getClip(wt, wc);
            w->startBeat = 4; w->durationBeats = 8; w->contentDurationBeats = 8; w->contentStretch = 1;
            w->repeatContent = false; w->contentOffsetBeats = 0;
            w->waveSourceStartBeat = 0; w->waveFileDurationBeats = 8; w->waveReverse = reverse;
        };
        reset(false);
        // Trim of the end: less of the file, then all of it again and no more.
        assert(model.resizeClipEnd(wt, wc, 6, Trim));
        near(model.getClip(wt, wc)->durationBeats, 6); near(model.getClip(wt, wc)->contentDurationBeats, 6);
        near(model.getClip(wt, wc)->waveSourceStartBeat, 0);
        assert(model.resizeClipEnd(wt, wc, 20, Trim));
        near(model.getClip(wt, wc)->durationBeats, 8); near(model.getClip(wt, wc)->contentDurationBeats, 8);
        // Trim of the start: the slice starts later in the file; back out, as far as the file goes.
        assert(model.resizeClipStart(wt, wc, 6, Trim));
        near(model.getClip(wt, wc)->startBeat, 6); near(model.getClip(wt, wc)->durationBeats, 6);
        near(model.getClip(wt, wc)->waveSourceStartBeat, 2); near(model.getClip(wt, wc)->contentDurationBeats, 6);
        assert(model.resizeClipStart(wt, wc, 1, Trim));
        near(model.getClip(wt, wc)->startBeat, 4); near(model.getClip(wt, wc)->durationBeats, 8);
        near(model.getClip(wt, wc)->waveSourceStartBeat, 0); near(model.getClip(wt, wc)->contentDurationBeats, 8);
        // Stretch changes the speed; Trim keeps it.
        assert(model.resizeClipEnd(wt, wc, 16, Stretch));
        near(model.getClip(wt, wc)->durationBeats, 16); near(model.getClip(wt, wc)->contentDurationBeats, 8);
        near(ofxOceanodeTimelineClipTime::effectiveStretch(*model.getClip(wt, wc)), 2);
        assert(model.resizeClipEnd(wt, wc, 8, Trim));
        near(model.getClip(wt, wc)->durationBeats, 8); near(model.getClip(wt, wc)->contentDurationBeats, 4);
        assert(model.resizeClipEnd(wt, wc, 16, Trim));
        near(model.getClip(wt, wc)->durationBeats, 16); near(model.getClip(wt, wc)->contentDurationBeats, 8);
        // Repeat loops the slice at that speed, at either edge.
        assert(model.resizeClipEnd(wt, wc, 40, Repeat));
        assert(model.getClip(wt, wc)->repeatContent);
        near(model.getClip(wt, wc)->durationBeats, 40); near(model.getClip(wt, wc)->contentDurationBeats, 8);
        near(model.getClip(wt, wc)->contentStretch, 2);
        assert(model.resizeClipStart(wt, wc, 0, Repeat));
        near(model.getClip(wt, wc)->startBeat, 0); near(model.getClip(wt, wc)->durationBeats, 44);
        near(model.getClip(wt, wc)->contentOffsetBeats, 6);
        // It survives a save.
        {
            const auto saved = model.toJson();
            TestTimeline restored(&owner); restored.fromJson(saved);
            assert(restored.getClip(wt, wc) != nullptr && restored.getClip(wt, wc)->repeatContent);
            near(restored.getClip(wt, wc)->contentStretch, 2); near(restored.getClip(wt, wc)->contentOffsetBeats, 6);
        }
        // Trim of a looping clip keeps it looping: fewer repeats, at either edge.
        assert(model.resizeClipEnd(wt, wc, 10, Trim));
        assert(model.getClip(wt, wc)->repeatContent);
        near(model.getClip(wt, wc)->durationBeats, 10); near(model.getClip(wt, wc)->contentDurationBeats, 8);
        near(model.getClip(wt, wc)->waveSourceStartBeat, 0); near(model.getClip(wt, wc)->contentOffsetBeats, 6);
        assert(model.resizeClipStart(wt, wc, 4, Trim));
        assert(model.getClip(wt, wc)->repeatContent);
        near(model.getClip(wt, wc)->startBeat, 4); near(model.getClip(wt, wc)->durationBeats, 6);
        near(model.getClip(wt, wc)->contentDurationBeats, 8); near(model.getClip(wt, wc)->contentOffsetBeats, 0);
        // A reversed clip's end plays the low end of its slice.
        reset(true);
        assert(model.resizeClipEnd(wt, wc, 6, Trim));
        near(model.getClip(wt, wc)->waveSourceStartBeat, 2); near(model.getClip(wt, wc)->contentDurationBeats, 6);
        assert(model.resizeClipStart(wt, wc, 5, Trim));
        near(model.getClip(wt, wc)->waveSourceStartBeat, 2); near(model.getClip(wt, wc)->contentDurationBeats, 5);
        model.removeTrack(wt);
    }
    std::cout << "Edge tool passed: Trim of the start hides and restores curves and notes, is saved, and extends with "
                 "empty time; Repeat of the start; a Wave clip's Trim, Stretch and Repeat on both edges.\n";
}
'''
if __name__ == '__main__':
    fixture.fixture.main(cases=CASES)
