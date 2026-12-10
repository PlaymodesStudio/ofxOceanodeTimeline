#!/usr/bin/env python3
"""Verify MIDI files in and out of a piano roll (ofxOceanodeTimelineMidiFile, setPianoLaneNotes).

A hand-written file (two tracks, running status, velocity-0 note-offs, a note
never released), files cut short at every byte, the exact bytes of an export,
and what an import does to its lane and clip, with undo.
"""
import timeline_regression as fixture

CASES = fixture.CASES.split('int main()')[0].replace(
    '#include "Timeline/ofxOceanodeTimeline.h"',
    '#include "Timeline/ofxOceanodeTimeline.h"\n#include "Timeline/ofxOceanodeTimelineMidiFile.h"\n#include <cstdio>\n#include <filesystem>') + r'''
int main() {
    ofSeedRandom();
    namespace midi = ofxOceanodeTimelineMidiFile;
    const std::vector<unsigned char> file = {
        'M','T','h','d', 0,0,0,6, 0,1, 0,2, 0,96,
        'M','T','r','k', 0,0,0,11,
            0x00,0xFF,0x51,0x03,0x07,0xA1,0x20,      // 120 bpm
            0x00,0xFF,0x2F,0x00,
        'M','T','r','k', 0,0,0,27,
            0x00,0x90,0x3C,0x64,                     // C4 on, velocity 100
            0x60,0x3C,0x00,                          // a beat later, running status: off by velocity 0
            0x00,0x40,0x50,                          // E4 on, velocity 80
            0x81,0x40,0x80,0x40,0x00,                // two beats later (a two-byte delta): a real note-off
            0x00,0xB0,0x07,0x7F,                     // a controller: skipped
            0x00,0x91,0x43,0x7F,                     // G4 on channel 2, never released
            0x30,0xFF,0x2F,0x00};                    // the track ends half a beat later
    {
        midi::Contents read;
        std::string error;
        assert(midi::parse(file, read, &error) && error.empty());
        assert(read.tracks == 2 && read.notes.size() == 3);
        checkNear(read.bpm, 120.0, __LINE__);
        checkNear(read.lengthBeats, 3.5, __LINE__);
        const double expected[3][4] = {{0, 1, 60, 100 / 127.0}, {1, 2, 64, 80 / 127.0}, {3, 0.5, 67, 1.0}};
        for(int i = 0; i < 3; ++i) {
            checkNear(read.notes[i].startBeat, expected[i][0], __LINE__);
            checkNear(read.notes[i].durationBeats, expected[i][1], __LINE__);
            assert(read.notes[i].pitch == static_cast<int>(expected[i][2]));
            checkNear(read.notes[i].velocity, expected[i][3], __LINE__);
            assert(read.notes[i].probability == 1.0f && read.notes[i].mutation == 0.0f && read.notes[i].mutationGroup == 0);
        }
        // Cut short anywhere: refused or read as far as it goes, never past its end.
        for(size_t length = 0; length < file.size(); ++length) {
            const std::vector<unsigned char> part(file.begin(), file.begin() + length);
            midi::Contents partial;
            std::string why;
            if(!midi::parse(part, partial, &why)) assert(!why.empty() && partial.notes.empty());
            else assert(partial.notes.size() <= 3);
        }
        // Not MIDI, SMPTE time, a lying chunk length, a delta that never ends.
        midi::Contents none;
        std::string why;
        assert(!midi::parse({'R','I','F','F',0,0,0,0,0,0,0,0,0,0,0,0}, none, &why) && !why.empty());
        auto smpte = file; smpte[12] = 0xE7;
        assert(!midi::parse(smpte, none, &why) && why.find("SMPTE") != std::string::npos);
        auto lying = file; lying[37] = 0xFF; lying[38] = 0xFF;
        assert(midi::parse(lying, none) && none.notes.size() == 3);
        assert(midi::parse({'M','T','h','d',0,0,0,6,0,0,0,1,0,96,'M','T','r','k',0,0,0,6,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF}, none) && none.notes.empty());
        assert(!midi::parse({'M','T','h','d',0,0,0,6,0,0,0,1,0,96}, none, &why) && why.find("no tracks") != std::string::npos);
        // Running status carried over a meta event (some writers do): both notes.
        assert(midi::parse({'M','T','h','d',0,0,0,6,0,0,0,1,0,96,'M','T','r','k',0,0,0,24,
                            0x00,0x90,0x3C,0x64, 0x60,0x3C,0x00, 0x00,0xFF,0x01,0x01,'x',
                            0x00,0x3E,0x64, 0x60,0x3E,0x00, 0x00,0xFF,0x2F,0x00}, none) && none.notes.size() == 2);
        assert(none.notes[1].pitch == 62);
        checkNear(none.notes[1].startBeat, 1.0, __LINE__);
    }
    {
        // An export, byte for byte: 480 ticks a beat, the note-off before the
        // note-on of the same key at one tick, the track as long as the content.
        const std::vector<ofxOceanodeTimelinePianoNote> notes = {{1, 0.5, 60, 0.5f, 1}, {0, 1, 60, 1.0f, 0.3f}};
        const std::vector<unsigned char> expected = {
            'M','T','h','d', 0,0,0,6, 0,0, 0,1, 0x01,0xE0,
            'M','T','r','k', 0,0,0,23,
            0x00,0x90,0x3C,0x7F, 0x83,0x60,0x80,0x3C,0x00, 0x00,0x90,0x3C,0x40, 0x81,0x70,0x80,0x3C,0x00,
            0x89,0x30,0xFF,0x2F,0x00};
        assert(midi::write(notes, 4.0) == expected);
        // With tempo and meter, velocities and pitches out of range: read back whole.
        const std::vector<ofxOceanodeTimelinePianoNote> odd = {{0, 0.25, 200, 0.0f, 1}, {0.25, 0.0, -5, 2.0f, 1}, {2.125, 1.0 / 3.0, 72, 0.8f, 1}};
        midi::Contents back;
        assert(midi::parse(midi::write(odd, 8.0, 96.0, 7, 8), back) && back.notes.size() == 3 && back.tracks == 1);
        checkNear(back.bpm, 96.0, __LINE__);
        checkNear(back.lengthBeats, 8.0, __LINE__);
        assert(back.notes[0].pitch == 127 && back.notes[1].pitch == 0 && back.notes[2].pitch == 72);
        checkNear(back.notes[0].velocity, 1 / 127.0, __LINE__);   // never 0: that is a note-off
        checkNear(back.notes[1].velocity, 1.0, __LINE__);
        checkNear(back.notes[1].durationBeats, 1 / 480.0, __LINE__);
        checkNear(back.notes[2].startBeat, 2.125, __LINE__);
        assert(std::abs(back.notes[2].durationBeats - 1.0 / 3.0) < 1.0 / 480.0);
        // Through a file.
        const std::string path = (std::filesystem::temp_directory_path() /
            ("oceanode-midi-" + ofToString(ofGetSystemTimeMicros()) + ".mid")).string();
        std::string error;
        assert(midi::save(path, notes, 4.0, 0.0, 0, 0, &error));
        midi::Contents loaded;
        const bool readBack = midi::load(path, loaded, &error);
        std::remove(path.c_str());
        assert(readBack && loaded.notes.size() == 2);
        checkNear(loaded.lengthBeats, 4.0, __LINE__);
        midi::Contents missing;
        assert(!midi::load(path + ".missing", missing, &error) && !error.empty());
    }
    {
        ofxOceanodeContainer owner;
        TestTimeline model(&owner);
        const auto trackId = model.createTrack("Keys");
        const auto clipId = model.createClip(trackId, "Phrase", 0, 4);
        const auto laneId = model.createLane(trackId, clipId, "Roll", ofxOceanodeTimelineLaneType::PianoRoll);
        const auto curveId = model.createLane(trackId, clipId, "Curve", ofxOceanodeTimelineLaneType::Curve);
        auto& sequence = model.editSequence();
        auto lane = [&]() { return model.getLane(trackId, clipId, laneId); };
        lane()->pianoNotes = {{0, 1, 60, 0.8f, 1}};
        // Not a piano roll: refused, untouched.
        assert(!model.setPianoLaneNotes(sequence, trackId, clipId, curveId, {{0, 1, 60, 0.8f, 1}}));
        // Inside the content: the notes replaced and sorted, the clip as it was.
        model.beginTimelineEdit();
        assert(model.setPianoLaneNotes(sequence, trackId, clipId, laneId, {{2, 1, 100, 0.5f, 1}, {0, 1, 67, 0.5f, 1}, {0, 1, 20, 0.5f, 1}}, 3.5));
        assert(model.endTimelineEdit());
        assert(lane()->pianoNotes.size() == 3 && lane()->pianoNotes[0].pitch == 20 && lane()->pianoNotes[1].pitch == 67 && lane()->pianoNotes[2].pitch == 100);
        assert(lane()->pianoLowPitch == 20 && lane()->pianoHighPitch == 100);   // the keys reach every note
        checkNear(model.getClip(trackId, clipId)->durationBeats, 4.0, __LINE__);
        checkNear(model.getClip(trackId, clipId)->contentDurationBeats, 4.0, __LINE__);
        assert(model.undoTimelineEdit());
        assert(lane()->pianoNotes.size() == 1 && lane()->pianoLowPitch == 36 && lane()->pianoHighPitch == 84);
        // Longer than the content: the clip grows to the next whole bar.
        assert(model.setPianoLaneNotes(sequence, trackId, clipId, laneId, {{9, 0.5, 60, 0.5f, 1}}));
        checkNear(model.getClip(trackId, clipId)->contentDurationBeats, 12.0, __LINE__);
        checkNear(model.getClip(trackId, clipId)->durationBeats, 12.0, __LINE__);
        checkNear(lane()->pianoNotes[0].startBeat, 9.0, __LINE__);
        // ...by the file's length, when that is past its last note; never shorter.
        assert(model.setPianoLaneNotes(sequence, trackId, clipId, laneId, {{0, 1, 60, 0.5f, 1}}, 16.0));
        checkNear(model.getClip(trackId, clipId)->contentDurationBeats, 16.0, __LINE__);
        assert(model.setPianoLaneNotes(sequence, trackId, clipId, laneId, {{0, 1, 60, 0.5f, 1}}, 2.0));
        checkNear(model.getClip(trackId, clipId)->contentDurationBeats, 16.0, __LINE__);
        checkNear(model.getClip(trackId, clipId)->durationBeats, 16.0, __LINE__);

        // The track's next clip holds the end back; the loop still takes the whole file.
        const auto firstId = model.createClip(trackId, "First", 32, 4);
        const auto nextId = model.createClip(trackId, "Next", 40, 4);
        const auto firstLane = model.createLane(trackId, firstId, "Roll", ofxOceanodeTimelineLaneType::PianoRoll);
        assert(model.setPianoLaneNotes(sequence, trackId, firstId, firstLane, {{14, 1, 60, 0.5f, 1}}));
        checkNear(model.getClip(trackId, firstId)->contentDurationBeats, 16.0, __LINE__);
        checkNear(model.getClip(trackId, firstId)->durationBeats, 8.0, __LINE__);
        checkNear(model.getClip(trackId, nextId)->startBeat, 40.0, __LINE__);

        // A one-shot: its end moves, its content with it, at the stretch it had.
        const auto shotId = model.createClip(trackId, "Shot", 64, 4);
        const auto shotLane = model.createLane(trackId, shotId, "Roll", ofxOceanodeTimelineLaneType::PianoRoll);
        assert(model.setClipContentDuration(trackId, shotId, 4.0, false));
        assert(model.setPianoLaneNotes(sequence, trackId, shotId, shotLane, {{6, 1, 60, 0.5f, 1}}));
        checkNear(model.getClip(trackId, shotId)->contentDurationBeats, 8.0, __LINE__);
        checkNear(model.getClip(trackId, shotId)->durationBeats, 8.0, __LINE__);
        assert(!model.getClip(trackId, shotId)->repeatContent);
    }
    std::cout << "midi file regression passed\n";
    return 0;
}
'''

if __name__ == "__main__":
    fixture.main(cases=CASES)
