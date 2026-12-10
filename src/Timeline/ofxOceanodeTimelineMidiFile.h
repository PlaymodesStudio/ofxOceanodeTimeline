#pragma once
#include "ofxOceanodeTimeline.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <utility>
#include <vector>

// Standard MIDI Files (.mid) to and from piano roll notes. A beat is a quarter
// note on both sides, so a file's notes land where its own grid has them,
// whatever tempo it was written at.
//
// Reading takes formats 0 and 1 (and 2, its patterns laid over each other):
// the notes of every track and channel, in one list. Everything else in the
// file (controllers, pitch bend, programs, tempo changes) is skipped.
// Writing makes a format 0 file with one track, on channel 1.
namespace ofxOceanodeTimelineMidiFile {

struct Contents {
    std::vector<ofxOceanodeTimelinePianoNote> notes;   // sorted by start, then pitch
    double lengthBeats = 0.0;   // where the longest track ends (its last event or end-of-track)
    double bpm = 0.0;           // the first tempo in the file; 0: it has none
    int tracks = 0;             // track chunks read
};

// False, with *error saying why, when the bytes are no MIDI file this reads.
// A file cut short gives the notes that are whole.
inline bool parse(const std::vector<unsigned char>& bytes, Contents& out, std::string* error = nullptr) {
    out = Contents();
    auto fail = [&](const char* why) { if(error != nullptr) *error = why; return false; };
    const size_t size = bytes.size();
    auto be = [&](size_t at, int count) {
        uint32_t value = 0;
        for(int i = 0; i < count; ++i) value = (value << 8) | bytes[at + i];
        return value;
    };
    if(size < 14 || bytes[0] != 'M' || bytes[1] != 'T' || bytes[2] != 'h' || bytes[3] != 'd')
        return fail("Not a MIDI file (it does not start with MThd).");
    const uint32_t headerLength = be(4, 4);
    if(headerLength < 6 || headerLength > size - 8) return fail("The MIDI file's header is damaged.");
    const uint32_t division = be(12, 2);
    if(division & 0x8000) return fail("This MIDI file counts time in SMPTE frames, not beats; it cannot be placed on the grid.");
    if(division == 0) return fail("The MIDI file's header is damaged (no ticks per beat).");
    const double ticksPerBeat = static_cast<double>(division);

    uint64_t lastTick = 0;
    size_t at = 8 + static_cast<size_t>(headerLength);
    while(size - at >= 8) {
        const bool isTrack = bytes[at] == 'M' && bytes[at + 1] == 'T' && bytes[at + 2] == 'r' && bytes[at + 3] == 'k';
        const size_t chunkLength = std::min<size_t>(be(at + 4, 4), size - at - 8);   // (a file cut short: what is there)
        size_t p = at + 8;
        const size_t end = p + chunkLength;
        at = end;
        if(!isTrack) continue;
        ++out.tracks;

        struct Open { uint64_t tick; int velocity; };
        std::map<int, std::deque<Open>> open;   // channel * 128 + pitch -> notes sounding, oldest first
        uint64_t tick = 0;
        int running = 0;
        auto close = [&](int key, uint64_t offTick) {
            auto found = open.find(key);
            if(found == open.end() || found->second.empty()) return;
            const Open on = found->second.front();
            found->second.pop_front();
            ofxOceanodeTimelinePianoNote note;
            note.startBeat = on.tick / ticksPerBeat;
            note.durationBeats = std::max<uint64_t>(1, offTick > on.tick ? offTick - on.tick : 0) / ticksPerBeat;
            note.pitch = key % 128;
            note.velocity = on.velocity / 127.0f;
            out.notes.push_back(note);
        };
        // A variable-length quantity; false at the chunk's end or past 4 bytes.
        auto quantity = [&](uint32_t& value) {
            value = 0;
            for(int i = 0; i < 4; ++i) {
                if(p >= end) return false;
                const unsigned char byte = bytes[p++];
                value = (value << 7) | (byte & 0x7F);
                if(!(byte & 0x80)) return true;
            }
            return false;
        };
        while(p < end) {
            uint32_t delta = 0;
            if(!quantity(delta) || p >= end) break;
            tick += delta;
            int status = bytes[p];
            if(status & 0x80) ++p;
            else if(running != 0) status = running;
            else break;   // data with no status before it
            if(status == 0xFF) {   // meta
                if(p >= end) break;
                const int type = bytes[p++];
                uint32_t length = 0;
                if(!quantity(length) || length > end - p) break;
                if(type == 0x51 && length == 3 && out.bpm <= 0.0) {
                    const uint32_t microsPerBeat = be(p, 3);
                    if(microsPerBeat > 0) out.bpm = 60000000.0 / microsPerBeat;
                }
                p += length;
                // (Running status is kept across meta and system exclusive
                // events: some writers carry it over them.)
                if(type == 0x2F) break;   // end of track
            } else if(status == 0xF0 || status == 0xF7) {   // system exclusive
                uint32_t length = 0;
                if(!quantity(length) || length > end - p) break;
                p += length;
            } else if(status >= 0xF0) {
                break;   // nothing else of the system's belongs in a file
            } else {
                running = status;
                const int kind = status & 0xF0;
                const size_t dataBytes = kind == 0xC0 || kind == 0xD0 ? 1 : 2;
                if(end - p < dataBytes) break;
                const int first = bytes[p] & 0x7F;
                const int second = dataBytes == 2 ? bytes[p + 1] & 0x7F : 0;
                p += dataBytes;
                const int key = (status & 0x0F) * 128 + first;
                if(kind == 0x90 && second > 0) open[key].push_back({tick, second});
                else if(kind == 0x80 || kind == 0x90) close(key, tick);   // (a note-on at velocity 0 is a note-off)
            }
        }
        // Notes the track never released end with it.
        for(auto& entry : open) while(!entry.second.empty()) close(entry.first, tick);
        lastTick = std::max(lastTick, tick);
    }
    if(out.tracks == 0) return fail("The MIDI file has no tracks.");
    out.lengthBeats = lastTick / ticksPerBeat;
    std::stable_sort(out.notes.begin(), out.notes.end(), [](const auto& a, const auto& b) {
        if(a.startBeat != b.startBeat) return a.startBeat < b.startBeat;
        return a.pitch < b.pitch;
    });
    return true;
}

// The notes as written (start, length, pitch, velocity), 480 ticks to the
// beat. lengthBeats: where the track ends when that is after the last note
// (a clip's content length, so the file is as long as the clip's loop).
// bpm and the meter are written when given (bpm > 0; a meter n/d with d a
// power of two).
inline std::vector<unsigned char> write(const std::vector<ofxOceanodeTimelinePianoNote>& notes, double lengthBeats = 0.0,
                                        double bpm = 0.0, int meterNumerator = 0, int meterDenominator = 0) {
    constexpr int ticksPerBeat = 480;
    struct Event { uint64_t tick; int order; unsigned char status, pitch, velocity; };
    std::vector<Event> events;
    events.reserve(notes.size() * 2);
    auto ticks = [&](double beats) {
        return std::isfinite(beats) && beats > 0.0 ? static_cast<uint64_t>(std::llround(std::min(beats, 1e7) * ticksPerBeat)) : uint64_t(0);
    };
    for(const auto& note : notes) {
        const uint64_t on = ticks(note.startBeat);
        const uint64_t off = std::max(on + 1, ticks(note.startBeat + note.durationBeats));
        const auto pitch = static_cast<unsigned char>(std::clamp(note.pitch, 0, 127));
        // (Never 0: that would read back as a note-off.)
        const auto velocity = static_cast<unsigned char>(std::clamp(static_cast<int>(std::lround(note.velocity * 127.0f)), 1, 127));
        events.push_back({on, 1, 0x90, pitch, velocity});
        events.push_back({off, 0, 0x80, pitch, 0});
    }
    // At one tick the note-offs go first: a note repeated back to back is
    // released before it sounds again.
    std::stable_sort(events.begin(), events.end(), [](const Event& a, const Event& b) {
        if(a.tick != b.tick) return a.tick < b.tick;
        return a.order < b.order;
    });

    std::vector<unsigned char> track;
    auto quantity = [&](uint64_t value) {
        value = std::min<uint64_t>(value, 0x0FFFFFFF);
        unsigned char stack[4];
        int count = 0;
        do { stack[count++] = value & 0x7F; value >>= 7; } while(value > 0);
        while(count > 0) { --count; track.push_back(stack[count] | (count > 0 ? 0x80 : 0)); }
    };
    if(bpm > 0.0 && std::isfinite(bpm)) {
        const auto micros = static_cast<uint32_t>(std::clamp(std::llround(60000000.0 / bpm), 1LL, 0xFFFFFFLL));
        for(unsigned char byte : {0x00, 0xFF, 0x51, 0x03}) track.push_back(byte);
        track.push_back((micros >> 16) & 0xFF); track.push_back((micros >> 8) & 0xFF); track.push_back(micros & 0xFF);
    }
    if(meterNumerator > 0 && meterNumerator < 256 && meterDenominator > 0 && (meterDenominator & (meterDenominator - 1)) == 0) {
        int power = 0;
        while((1 << power) < meterDenominator) ++power;
        for(unsigned char byte : {0x00, 0xFF, 0x58, 0x04}) track.push_back(byte);
        track.push_back(static_cast<unsigned char>(meterNumerator)); track.push_back(static_cast<unsigned char>(power));
        track.push_back(24); track.push_back(8);
    }
    uint64_t tick = 0;
    for(const auto& event : events) {
        quantity(event.tick - tick);
        tick = event.tick;
        track.push_back(event.status); track.push_back(event.pitch); track.push_back(event.velocity);
    }
    const uint64_t endTick = std::max(tick, ticks(lengthBeats));
    quantity(endTick - tick);
    track.push_back(0xFF); track.push_back(0x2F); track.push_back(0x00);

    std::vector<unsigned char> bytes = {'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1,
                                        static_cast<unsigned char>(ticksPerBeat >> 8), static_cast<unsigned char>(ticksPerBeat & 0xFF),
                                        'M', 'T', 'r', 'k'};
    const auto length = static_cast<uint32_t>(track.size());
    for(int shift = 24; shift >= 0; shift -= 8) bytes.push_back((length >> shift) & 0xFF);
    bytes.insert(bytes.end(), track.begin(), track.end());
    return bytes;
}

inline bool load(const std::string& path, Contents& out, std::string* error = nullptr) {
    std::ifstream file(path, std::ios::binary);
    if(!file) { if(error != nullptr) *error = "Could not open " + path; out = Contents(); return false; }
    const std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    return parse(bytes, out, error);
}

inline bool save(const std::string& path, const std::vector<ofxOceanodeTimelinePianoNote>& notes, double lengthBeats = 0.0,
                 double bpm = 0.0, int meterNumerator = 0, int meterDenominator = 0, std::string* error = nullptr) {
    const auto bytes = write(notes, lengthBeats, bpm, meterNumerator, meterDenominator);
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    file.flush();
    if(!file) { if(error != nullptr) *error = "Could not write " + path; return false; }
    return true;
}

} // namespace ofxOceanodeTimelineMidiFile
