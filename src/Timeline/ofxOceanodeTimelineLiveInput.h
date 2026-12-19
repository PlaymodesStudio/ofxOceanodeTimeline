//
//  ofxOceanodeTimelineLiveInput.h
//  ofxOceanodeTimeline
//
//  Notes played live (a MIDI keyboard) for the timeline's channel tracks: the
//  selected or armed track's instrument plays them, and an armed track
//  records them into a piano roll clip (docs/daw-channels-plan.md).
//
//  The queue is filled from any thread (a MIDI port's callback) and drained
//  by the root update. With MIDI in the app (OFXOCEANODE_USE_MIDI) a
//  listener on every input port of the root canvas fills it; tests and other
//  inputs push notes themselves.
//
//  Header only.
//

#pragma once

#include <memory>
#include <mutex>
#include <string>
#include <vector>

#ifdef OFXOCEANODE_USE_MIDI
#include "ofxMidi.h"
#endif

struct ofxOceanodeTimelineLiveNote {
    bool on = true;           // false: note off
    int pitch = 60;
    float velocity = 1.0f;    // 0..1
    bool allOff = false;      // all notes off (a panic, CC 120 / 123)
    bool sustain = false;     // a sustain pedal change (CC 64): `on` says down
};

class ofxOceanodeTimelineLiveQueue {
public:
    void push(const ofxOceanodeTimelineLiveNote& note) {
        std::lock_guard<std::mutex> lock(mutex);
        if(notes.size() < 4096) notes.push_back(note);
    }
    std::vector<ofxOceanodeTimelineLiveNote> drain() {
        std::lock_guard<std::mutex> lock(mutex);
        std::vector<ofxOceanodeTimelineLiveNote> out;
        out.swap(notes);
        return out;
    }
private:
    std::mutex mutex;
    std::vector<ofxOceanodeTimelineLiveNote> notes;
};

#ifdef OFXOCEANODE_USE_MIDI
// Every note of every MIDI input port. Owned by the ports it listens to: it
// is never deleted (a port may call it until the app ends), and holds the
// queue it fills, not the timeline.
class ofxOceanodeTimelineMidiListener : public ofxMidiListener {
public:
    explicit ofxOceanodeTimelineMidiListener(std::shared_ptr<ofxOceanodeTimelineLiveQueue> queue) : queue(std::move(queue)) {}
    void newMidiMessage(ofxMidiMessage& message) override {
        ofxOceanodeTimelineLiveNote note;
        if(message.status == MIDI_NOTE_ON || message.status == MIDI_NOTE_OFF) {
            note.on = message.status == MIDI_NOTE_ON && message.velocity > 0;
            note.pitch = message.pitch;
            note.velocity = message.velocity / 127.0f;
        } else if(message.status == MIDI_CONTROL_CHANGE && message.control == 64) {
            note.sustain = true;
            note.on = message.value >= 64;
        } else if(message.status == MIDI_CONTROL_CHANGE && (message.control == 120 || message.control == 123)) {
            note.allOff = true;
        } else return;
        queue->push(note);
    }
private:
    std::shared_ptr<ofxOceanodeTimelineLiveQueue> queue;
};
#endif
