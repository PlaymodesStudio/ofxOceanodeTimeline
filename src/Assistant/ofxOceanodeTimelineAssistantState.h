//
//  ofxOceanodeTimelineAssistantState.h
//  ofxOceanodeTimeline
//
//  The composition assistant's view of a song (docs/assistant.md): a compact,
//  musical text summary of one timeline, written for a language model to read.
//  Beats count from 0 at the song's start; bar n starts at beat (n-1) x
//  beats per bar. Notes are MIDI note names (C4 = 60), lengths in beats.
//
//  Pure functions of the timeline model, so the live tools and the headless
//  regression test (tests/assistant_state_regression.py) share them. What
//  only the live patch knows (the instrument behind a channel track, its
//  mixer strip) comes in through Hooks; without them a track names the node
//  its file saved. Header only.
//

#pragma once

#include "../Timeline/ofxOceanodeTimelineModel.h"
#include "../Timeline/ofxOceanodeTimelineHarmony.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace ofxOceanodeTimelineAssistant {

using Sequence = ofxOceanodeTimelineSequence;
using Track = ofxOceanodeTimelineTrack;
using Clip = ofxOceanodeTimelineClip;
using Lane = ofxOceanodeTimelineLane;
using LaneType = ofxOceanodeTimelineLaneType;

struct SongInfo {
    double bpm = 120.0;
    int numerator = 4, denominator = 4;
    double gridBeats = 0.25;           // the master grid (Drum Grid rows are drawn on it)
    double beatsPerBar() const { return numerator * (4.0 / std::max(1, denominator)); }
};

// What the live patch adds (all optional).
struct Hooks {
    // A short description of the instrument a track plays ("AnalogBox (SC_analogBox_1) -> strip 3 Bass"),
    // empty: the saved node name is used.
    std::function<std::string(const Track&)> trackInstrument;
    // Extra lines after the tracks (the mixer), already formatted.
    std::function<std::string()> mixer;
};

// ---- Formatting ----

inline std::string num(double value, int decimals = 3) {
    if(std::abs(value) < 1e-9) value = 0.0;
    char buffer[48];
    std::snprintf(buffer, sizeof(buffer), "%.*f", decimals, value);
    std::string text = buffer;
    if(text.find('.') != std::string::npos) {
        while(!text.empty() && text.back() == '0') text.pop_back();
        if(!text.empty() && text.back() == '.') text.pop_back();
    }
    if(text == "-0") text = "0";
    return text;
}
// ".25" style for values below 1: shorter, and what musicians write.
inline std::string shortNum(double value, int decimals = 3) {
    auto text = num(value, decimals);
    if(text.size() > 1 && text[0] == '0' && text[1] == '.') text.erase(0, 1);
    return text;
}
inline std::string noteName(int midi) {
    static const char* names[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    midi = std::clamp(midi, 0, 127);
    return std::string(names[midi % 12]) + std::to_string(midi / 12 - 1);
}
inline std::string barOf(double beat, double beatsPerBar) {
    return std::to_string(static_cast<int>(std::floor(beat / beatsPerBar + 1e-9)) + 1);
}
inline std::string laneTypeName(LaneType type) {
    switch(type) {
        case LaneType::Step: return "Step";
        case LaneType::PianoRoll: return "Piano Roll";
        case LaneType::Curve: return "Curve";
        case LaneType::MultiValue: return "Multi Value";
        case LaneType::MultiSlider: return "Multi Slider";
        case LaneType::MultiGate: return "Multi Gate";
        case LaneType::Wave: return "Wave";
        case LaneType::Number: return "Number";
        case LaneType::Dropdown: return "Dropdown";
        case LaneType::DrumGrid: return "Drum Grid";
        case LaneType::Lfo: return "LFO";
        case LaneType::Color: return "Color";
        case LaneType::MultiCurve: return "Multi Curve";
    }
    return "Lane";
}
// "SC_analogBox_1" -> "analogBox", "SC_SuperSaw*_1" -> "SuperSaw*".
inline std::string modelFromNodeName(std::string name) {
    if(name.rfind("SC_", 0) == 0) name.erase(0, 3);
    const auto underscore = name.find_last_of('_');
    if(underscore != std::string::npos && underscore + 1 < name.size() &&
       std::all_of(name.begin() + underscore + 1, name.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); }))
        name.erase(underscore);
    return name;
}
inline std::string lowerCopy(std::string text) {
    for(auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

// ---- What a lane plays, in timeline beats ----

struct NoteEvent {
    double beat = 0.0, length = 0.0;
    int pitch = 60;
    float velocity = 1.0f, probability = 1.0f;
    bool slide = false;
};

// The song's length: the end of its last clip, at least one bar.
inline double songEnd(const Sequence& sequence, const SongInfo& info) {
    double end = info.beatsPerBar();
    for(const auto& track : sequence.tracks)
        for(const auto& clip : track.clips) end = std::max(end, clip.startBeat + std::max(0.0, clip.durationBeats));
    return end;
}

// Every note a Piano Roll lane of `clip` plays in [from, to), in timeline beats,
// sorted (the clip's repeats, stretch, offset and reversal applied through its time map).
inline std::vector<NoteEvent> laneNotes(const Clip& clip, const Lane& lane, double from, double to) {
    std::vector<NoteEvent> out;
    if(lane.pianoNotes.empty() || clip.durationBeats <= 0.0) return out;
    const double clipEnd = clip.startBeat + clip.durationBeats;
    from = std::max(from, clip.startBeat);
    to = std::min(to, clipEnd);
    if(to <= from) return out;
    const double cycle = std::max(1e-6, ofxOceanodeTimelineClipTime::cycleDuration(clip));
    const double stretch = std::max(1e-6, ofxOceanodeTimelineClipTime::effectiveStretch(clip));
    const int64_t cycles = clip.repeatContent ? static_cast<int64_t>(std::ceil(clip.durationBeats / cycle - 1e-9)) + 1 : 1;
    for(int64_t c = 0; c < std::min<int64_t>(cycles, 4096); ++c) {
        for(const auto& note : lane.pianoNotes) {
            const double beat = ofxOceanodeTimelineClipTime::sourceToTimelineBeat(clip, note.startBeat, c);
            const double end = ofxOceanodeTimelineClipTime::sourceToTimelineBeat(clip, note.startBeat + note.durationBeats, c);
            const double start = std::min(beat, end);
            if(start < from - 1e-9 || start >= to - 1e-9) continue;
            if(start < clip.startBeat - 1e-9 || start >= clipEnd - 1e-9) continue;
            NoteEvent event;
            event.beat = start;
            event.length = std::min(std::abs(end - beat), clipEnd - start);
            event.pitch = note.pitch;
            event.velocity = note.velocity;
            event.probability = note.probability;
            event.slide = note.slide;
            out.push_back(event);
        }
        (void)stretch;
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
        return a.beat != b.beat ? a.beat < b.beat : a.pitch < b.pitch;
    });
    // A repeat that lands exactly on the same note (a cycle boundary seen twice).
    out.erase(std::unique(out.begin(), out.end(), [](const auto& a, const auto& b) {
        return std::abs(a.beat - b.beat) < 1e-6 && a.pitch == b.pitch;
    }), out.end());
    return out;
}

// Notes that start together, as one event ("F#3+A3+C#4").
struct Onset {
    double beat = 0.0, length = 0.0;   // length: the longest note's
    std::vector<int> pitches;
    std::vector<double> lengths;       // each pitch's, in the same order
    float velocity = 1.0f, probability = 1.0f;
    bool slide = false;
};
inline std::vector<Onset> onsets(const std::vector<NoteEvent>& notes) {
    std::vector<Onset> out;
    for(const auto& note : notes) {
        if(!out.empty() && std::abs(out.back().beat - note.beat) < 1e-6 && out.back().slide == note.slide) {
            out.back().pitches.push_back(note.pitch);
            out.back().lengths.push_back(note.length);
            out.back().length = std::max(out.back().length, note.length);
            out.back().velocity = std::max(out.back().velocity, note.velocity);
            out.back().probability = std::min(out.back().probability, note.probability);
            continue;
        }
        out.push_back({note.beat, note.length, {note.pitch}, {note.length}, note.velocity, note.probability, note.slide});
    }
    for(auto& onset : out) {
        std::vector<std::pair<int, double>> both;
        for(size_t i = 0; i < onset.pitches.size(); ++i) both.push_back({onset.pitches[i], onset.lengths[i]});
        std::sort(both.begin(), both.end());
        for(size_t i = 0; i < both.size(); ++i) { onset.pitches[i] = both[i].first; onset.lengths[i] = both[i].second; }
    }
    return out;
}
inline std::string pitchesText(const std::vector<int>& pitches) {
    std::string text;
    for(size_t i = 0; i < pitches.size(); ++i) text += (i ? "+" : "") + noteName(pitches[i]);
    return text;
}

// The shortest period (a multiple of 1/4 beat up to `limit`) the onsets
// repeat with over [from, to): with their pitches too when `withPitch`.
// 0: none shorter than half the span.
inline double repeatPeriod(const std::vector<Onset>& events, double from, double to, bool withPitch, double limit = 32.0) {
    const double span = to - from;
    if(events.size() < 2 || span <= 0.0) return 0.0;
    for(double period = 0.25; period <= std::min(limit, span / 2.0) + 1e-9; period += 0.25) {
        bool ok = true;
        int compared = 0;
        for(const auto& event : events) {
            if(event.beat + period >= to - 1e-6) continue;
            const auto match = std::find_if(events.begin(), events.end(), [&](const Onset& other) {
                return std::abs(other.beat - (event.beat + period)) < 1e-4 && std::abs(other.length - event.length) < 1e-3 &&
                       (!withPitch || other.pitches == event.pitches);
            });
            if(match == events.end()) { ok = false; break; }
            ++compared;
        }
        // And nothing in a later period that the first did not have.
        if(ok) for(const auto& event : events) {
            if(event.beat - period < from - 1e-6) continue;
            const bool had = std::any_of(events.begin(), events.end(), [&](const Onset& other) {
                return std::abs(other.beat - (event.beat - period)) < 1e-4;
            });
            if(!had) { ok = false; break; }
        }
        if(ok && compared > 0) return period;
    }
    return 0.0;
}

inline bool sameLengths(const Onset& onset) {
    return std::all_of(onset.lengths.begin(), onset.lengths.end(), [&](double l) { return std::abs(l - onset.length) < 1e-3; });
}
// `full`: with velocity (and probability below 1), as set_notes takes them.
inline std::string onsetText(const Onset& onset, double origin, bool withPitch = true, bool full = false) {
    std::string text = shortNum(onset.beat - origin);
    const std::string extra = full ? " v" + shortNum(onset.velocity, 2) + (onset.probability < 0.999f ? " p" + shortNum(onset.probability, 2) : std::string()) : std::string();
    if(withPitch && !sameLengths(onset)) {
        // Notes of one chord that end at different times: each its own length.
        text += " ";
        for(size_t i = 0; i < onset.pitches.size(); ++i)
            text += (i ? "+" : "") + noteName(onset.pitches[i]) + "(" + shortNum(onset.lengths[i]) + ")";
        if(full) text += " (" + extra.substr(1) + ")";
        if(onset.slide) text += " slide";
        return text;
    }
    if(withPitch) text += " " + pitchesText(onset.pitches);
    text += " (" + shortNum(onset.length) + extra + ")";
    if(onset.slide) text += " slide";
    return text;
}

// ---- Lanes, compact ----

// A note generator (a piano roll tool: Euclidean, Arpeggiator) writing the lane's notes, with its settings.
inline std::string generatorName(const Lane& lane) {
    if(!lane.pianoToolState.is_object()) return "";
    for(const auto& [name, state] : lane.pianoToolState.items()) {
        if(!state.is_object() || !state.value("on", false)) continue;
        std::string text = "notes written by its " + name + " generator";
        if(state.contains("settings") && state["settings"].is_object()) {
            std::string dump = state["settings"].dump();
            dump.erase(std::remove(dump.begin(), dump.end(), '"'), dump.end());
            text += " " + (dump.size() > 700 ? dump.substr(0, 700) + "...}" : dump);
        }
        return text + " (change the pattern with set_generator, not set_notes)";
    }
    return "";
}
inline std::string followName(const Lane& lane) {
    if(const auto generator = generatorName(lane); !generator.empty()) return generator;
    if(lane.pianoHarmony != 3) return "";
    switch(lane.pianoFollowAs) {
        case 0: return "follows harmony (chord tones)";
        case 1: return "follows harmony (scale)";
        case 2: return "follows harmony (as bass)";
        case 3: return "follows harmony (its own stack on the chord's root)";
    }
    return "follows harmony";
}

inline void describePianoLane(std::ostringstream& out, const Clip& clip, const Lane& lane, const SongInfo& info,
                              double from, double to, bool detailed, const std::string& indent) {
    const auto notes = laneNotes(clip, lane, from, to);
    out << indent << laneTypeName(lane.type);
    if(!lane.name.empty() && lane.name != clip.name) out << " \"" << lane.name << "\"";
    if(lane.muted) out << " MUTED";
    out << ": " << lane.pianoNotes.size() << " notes in the clip";
    if(lane.pianoNotes.empty()) { out << "\n"; return; }
    int low = 127, high = 0;
    float vLow = 1.0f, vHigh = 0.0f;
    double lLow = 1e9, lHigh = 0.0;
    int slides = 0, chancey = 0, mutating = 0;
    for(const auto& note : lane.pianoNotes) {
        low = std::min(low, note.pitch); high = std::max(high, note.pitch);
        vLow = std::min(vLow, note.velocity); vHigh = std::max(vHigh, note.velocity);
        lLow = std::min(lLow, note.durationBeats); lHigh = std::max(lHigh, note.durationBeats);
        if(note.slide) ++slides;
        if(note.probability < 0.999f) ++chancey;
        if(note.mutation > 0.0f) ++mutating;
    }
    out << ", " << noteName(low) << (high != low ? " to " + noteName(high) : std::string());
    out << ", vel " << shortNum(vLow, 2) << (vHigh - vLow > 0.01f ? " to " + shortNum(vHigh, 2) : std::string());
    out << ", len " << shortNum(lLow, 3) << (lHigh - lLow > 1e-3 ? " to " + shortNum(lHigh, 3) : std::string());
    const auto follow = followName(lane);
    if(!follow.empty()) out << ", " << follow;
    if(lane.pianoMonophonic) out << ", mono";
    if(slides) out << ", " << slides << " slide notes";
    if(chancey) out << ", " << chancey << " with probability < 1";
    if(mutating) {
        out << ", " << mutating << " notes may mutate";
        // How their pitch moves (group A's rules; the lane's own).
        const auto& rules = lane.mutation;
        if(rules.pitchStrength > 0.0f && rules.pitchRange > 0) {
            out << " (pitch up to " << rules.pitchRange;
            const bool one = rules.pitchRange == 1;
            if(rules.pitchUnit == 1) out << (one ? " step" : " steps") << " of the harmony's scale";
            else if(rules.pitchUnit == 2) out << (one ? " chord tone" : " chord tones");
            else out << (one ? " semitone" : " semitones");
            if(rules.pitchDirection == 1) out << ", up only";
            else if(rules.pitchDirection == 2) out << ", down only";
            out << ")";
        }
        if(lane.mutationDrift > 0.0f) out << ", drift " << shortNum(lane.mutationDrift, 2);
    }
    if(lane.mutationAvoidRepeats) out << ", avoid repeats";
    if(lane.randomDeviates()) out << ", random deviation on";
    if(lane.randomInRange) out << ", kept in range " << noteName(lane.rangeLow()) << "-" << noteName(lane.rangeHigh());
    out << "\n";
    const auto events = onsets(notes);
    if(events.empty()) { out << indent << "  (nothing plays in this range)\n"; return; }
    if(detailed) {
        // Bar by bar: position in the bar, pitches, length.
        const double bpb = info.beatsPerBar();
        int bar = -1;
        for(const auto& event : events) {
            const int b = static_cast<int>(std::floor(event.beat / bpb + 1e-9));
            if(b != bar) { out << (bar >= 0 ? "\n" : "") << indent << "  bar " << b + 1 << ":"; bar = b; }
            out << " " << onsetText(event, b * bpb, true, true);
        }
        out << "\n";
        return;
    }
    const double clipFrom = std::max(from, clip.startBeat), clipTo = std::min(to, clip.startBeat + clip.durationBeats);
    const double whole = repeatPeriod(events, clipFrom, clipTo, true);
    if(whole > 0.0) {
        out << indent << "  repeats every " << num(whole) << " beats from " << num(clipFrom) << ":";
        for(const auto& event : events) if(event.beat < clipFrom + whole - 1e-6) out << " " << onsetText(event, clipFrom);
        out << "\n";
        return;
    }
    const double rhythm = repeatPeriod(events, clipFrom, clipTo, false);
    if(rhythm > 0.0) {
        out << indent << "  rhythm repeats every " << num(rhythm) << " beats from " << num(clipFrom) << ", at:";
        int inFirst = 0;
        for(const auto& event : events) if(event.beat < clipFrom + rhythm - 1e-6) { out << " " << shortNum(event.beat - clipFrom) << " (" << shortNum(event.length) << ")"; ++inFirst; }
        out << "\n";
        if(events.size() <= 48) {
            out << indent << "  pitches per " << num(rhythm) << " beats:";
            int count = 0;
            for(const auto& event : events) {
                if(count > 0 && count % std::max(1, inFirst) == 0) out << " |";
                out << " " << pitchesText(event.pitches);
                ++count;
            }
            out << "\n";
        } else {
            out << indent << "  (" << events.size() << " onsets; get_track for the notes)\n";
        }
        return;
    }
    if(events.size() <= 24) {
        out << indent << "  at:";
        for(const auto& event : events) out << " " << onsetText(event, 0.0);
        out << "\n";
    } else {
        out << indent << "  " << events.size() << " onsets, no short repeat; get_track for the notes\n";
    }
}

// "1-4,6,8" for a sorted list of bar numbers.
inline std::string barList(const std::vector<int>& bars) {
    std::string text;
    for(size_t i = 0; i < bars.size();) {
        size_t j = i;
        while(j + 1 < bars.size() && bars[j + 1] == bars[j] + 1) ++j;
        text += (text.empty() ? "" : ",") + std::to_string(bars[i]);
        if(j > i + 1) text += "-" + std::to_string(bars[j]);
        else if(j == i + 1) text += "," + std::to_string(bars[j]);
        i = j + 1;
    }
    return text;
}

// One placed hit of a drum row, where it plays on the timeline.
struct DrumPlay { double beat = 0.0; const ofxOceanodeTimelineDrumStep* hit = nullptr; };

// The hits of a row over [from, to) in timeline beats: its pattern repeats
// every row length inside each pass of the clip's content, and restarts at
// every pass.
inline std::vector<DrumPlay> drumPlays(const Clip& clip, const ofxOceanodeTimelineDrumRow& row, double from, double to) {
    std::vector<DrumPlay> out;
    const double clipEnd = clip.startBeat + clip.durationBeats;
    from = std::max(from, clip.startBeat);
    to = std::min(to, clipEnd);
    if(to <= from || row.length <= 0.0) return out;
    const double source = std::max(1e-6, ofxOceanodeTimelineClipTime::sourceDuration(clip));
    const int64_t passes = clip.repeatContent ? static_cast<int64_t>(std::ceil(clip.durationBeats / source - 1e-9)) : 1;
    for(int64_t pass = 0; pass < std::min<int64_t>(passes, 4096); ++pass)
        for(double base = 0.0; base < source - 1e-9; base += row.length)
            for(const auto& hit : row.steps) {
                if(ofxOceanodeTimelineDrumGrid::stepHidden(row, hit)) continue;
                const double inSource = base + hit.beat;
                if(inSource >= source - 1e-9) continue;
                const double beat = ofxOceanodeTimelineClipTime::sourceToTimelineBeat(clip, inSource, pass);
                if(beat < from - 1e-9 || beat >= to - 1e-9) continue;
                out.push_back({beat, &hit});
            }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.beat < b.beat; });
    return out;
}

// X accent (vel >= .9), x hit, o ghost (vel < .6), r ratchet, ? probability < 1.
inline char drumMark(const ofxOceanodeTimelineDrumStep& hit) {
    if(hit.probability < 0.999f) return '?';
    if(hit.ratchet > 1) return 'r';
    return hit.velocity >= 0.9f ? 'X' : hit.velocity >= 0.6f ? 'x' : 'o';
}

// A row over [from, to) bar by bar, on `step` beats, identical bars grouped:
// "bars 1,3,5,7: X... .... ..x. .... | bars 2,4,6: X... ...x ..x. ....".
// A sparse row lists its hits instead.
inline std::string drumBars(const std::vector<DrumPlay>& plays, double step, const SongInfo& info, double from, double to) {
    const double bpb = info.beatsPerBar();
    if(plays.empty()) return "silent here";
    const int firstBar = static_cast<int>(std::floor(from / bpb + 1e-9));
    const int lastBar = static_cast<int>(std::floor((to - 1e-6) / bpb + 1e-9));
    const int barCount = lastBar - firstBar + 1;
    std::string offGrid;
    if(plays.size() <= 3 && barCount > 2) {
        std::string text = "hits at beat";
        for(const auto& play : plays) text += " " + num(play.beat) + "(" + std::string(1, drumMark(*play.hit)) + ")";
        return text;
    }
    const int cellsPerBar = std::max(1, static_cast<int>(std::llround(bpb / step)));
    const int perBeat = std::max(1, static_cast<int>(std::llround(1.0 / step)));
    std::vector<std::string> bars(static_cast<size_t>(barCount), std::string(static_cast<size_t>(cellsPerBar), '.'));
    for(const auto& play : plays) {
        const int bar = static_cast<int>(std::floor(play.beat / bpb + 1e-9)) - firstBar;
        if(bar < 0 || bar >= barCount) continue;
        const double index = (play.beat - (bar + firstBar) * bpb) / step;
        const int at = static_cast<int>(std::llround(index));
        if(std::abs(index - at) > 1e-3 || at < 0 || at >= cellsPerBar) {
            offGrid += " " + num(play.beat) + "(" + std::string(1, drumMark(*play.hit)) + ")";
            continue;
        }
        bars[static_cast<size_t>(bar)][static_cast<size_t>(at)] = drumMark(*play.hit);
    }
    // Identical bars together, in order of first appearance.
    std::vector<std::pair<std::string, std::vector<int>>> groups;
    for(int i = 0; i < barCount; ++i) {
        const auto& cells = bars[static_cast<size_t>(i)];
        auto found = std::find_if(groups.begin(), groups.end(), [&](const auto& g) { return g.first == cells; });
        if(found == groups.end()) groups.push_back({cells, {i + firstBar + 1}});
        else found->second.push_back(i + firstBar + 1);
    }
    std::string text;
    for(const auto& group : groups) {
        if(std::all_of(group.first.begin(), group.first.end(), [](char c) { return c == '.'; }) && groups.size() > 1) {
            text += std::string(text.empty() ? "" : " | ") + (group.second.size() > 1 ? "bars " : "bar ") + barList(group.second) + ": rest";
            continue;
        }
        std::string spaced;
        for(int i = 0; i < cellsPerBar; ++i) {
            if(i > 0 && i % perBeat == 0) spaced += ' ';
            spaced += group.first[static_cast<size_t>(i)];
        }
        text += std::string(text.empty() ? "" : " | ") +
                (groups.size() == 1 ? std::string("every bar") : (group.second.size() > 1 ? "bars " : "bar ") + barList(group.second)) +
                ": " + spaced;
    }
    if(!offGrid.empty()) text += "  off-grid:" + offGrid;
    return text;
}

inline void describeDrumLane(std::ostringstream& out, const Clip& clip, const Lane& lane, const SongInfo& info,
                             double from, double to, bool detailed, const std::string& indent) {
    const double step = ofxOceanodeTimelineDrumGrid::effectiveStepBeats(lane, info.gridBeats);
    from = std::max(from, clip.startBeat);
    to = std::min(to, clip.startBeat + clip.durationBeats);
    out << indent << "Drum Grid: " << lane.drumRows.size() << " rows, steps of " << shortNum(step) << " beat";
    if(lane.drumSwing > 0.001f) out << ", swing " << shortNum(lane.drumSwing, 2) << " on " << shortNum(lane.drumSwingBeats) << " beat";
    out << " (X accent, x hit, o ghost, r ratchet, ? chance; a space every beat)\n";
    for(const auto& row : lane.drumRows) {
        out << indent << "  " << row.name << " [pad " << row.slot + 1 << ", pattern " << num(row.length) << " beats";
        // A generator writing the row (a Drum Grid tool: MetroBox), with its settings.
        if(lane.pianoToolState.is_object())
            for(const auto& [tool, state] : lane.pianoToolState.items()) {
                if(!state.is_object() || !state.contains("rows") || !state["rows"].is_object()) continue;
                const auto generated = state["rows"].find(std::to_string(row.slot));
                if(generated == state["rows"].end() || !generated->is_object() || !generated->value("on", false)) continue;
                out << ", written by its " << tool << " generator (first repeat shown; change it with set_generator, not set_drum_row)";
            }
        if(row.mute) out << ", MUTED";
        if(row.solo) out << ", SOLO";
        out << "] ";
        const auto plays = drumPlays(clip, row, from, to);
        out << drumBars(plays, step, info, from, to);
        // What the steps cannot show.
        std::set<int> pitches, groups;
        std::set<std::string> durations;
        for(const auto& hit : row.steps) {
            if(ofxOceanodeTimelineDrumGrid::stepHidden(row, hit)) continue;
            if(hit.pitch != 0) pitches.insert(hit.pitch);
            if(std::abs(hit.duration - 1.0f) > 0.01f) durations.insert("x" + num(hit.duration, 2));
            if(hit.chanceGroup > 0) groups.insert(hit.chanceGroup);
        }
        if(!groups.empty()) {
            out << "  chance group";
            for(int g : groups) out << " " << g;
            out << " (a group's hits play together or not at all)";
        }
        if(!pitches.empty()) {
            out << "  pitch";
            for(int p : pitches) out << " " << (p > 0 ? "+" : "") << p;
        }
        if(!durations.empty()) {
            out << "  decay";
            for(const auto& d : durations) out << " " << d;
        }
        if(detailed && !plays.empty()) {
            out << "\n" << indent << "    hits:";
            for(const auto& play : plays) {
                const auto& hit = *play.hit;
                out << " " << num(play.beat) << " v" << shortNum(hit.velocity, 2);
                if(hit.probability < 0.999f) out << " p" << shortNum(hit.probability, 2);
                if(hit.ratchet > 1) out << " r" << hit.ratchet;
                if(hit.pitch) out << " " << (hit.pitch > 0 ? "+" : "") << hit.pitch << "st";
                if(std::abs(hit.duration - 1.0f) > 0.01f) out << " d" << num(hit.duration, 2);
                if(std::abs(hit.filter) > 0.01f) out << " f" << num(hit.filter, 2);
                if(hit.chanceGroup > 0) out << " g" << hit.chanceGroup;
                out << ";";
            }
        }
        out << "\n";
    }
}

inline void describeGateLane(std::ostringstream& out, const Clip& clip, const Lane& lane, const std::string& label,
                             const std::string& indent) {
    out << indent << label << ":";
    int rows = 0;
    for(const auto& row : lane.multiGateRows) {
        if(row.empty()) continue;
        if(lane.multiGateRows.size() > 1) out << " row " << rows + 1 << ":";
        for(const auto& gate : row)
            out << " " << num(clip.startBeat + gate.startBeat) << "-" << num(clip.startBeat + gate.end());
        ++rows;
    }
    if(rows == 0) out << " none";
    out << "\n";
}

inline void describeCurveLane(std::ostringstream& out, const Lane& lane, const std::string& indent) {
    out << indent << laneTypeName(lane.type);
    if(!lane.name.empty()) out << " \"" << lane.name << "\"";
    if(lane.muted) out << " MUTED";
    const auto& points = lane.curvePoints;
    if(points.empty()) { out << ": no points\n"; return; }
    float low = points.front().value, high = low;
    for(const auto& p : points) { low = std::min(low, p.value); high = std::max(high, p.value); }
    out << ": " << points.size() << " points";
    const bool held = ofxOceanodeTimelineIsHeldValueLane(lane.type);
    const float span = lane.valueMax - lane.valueMin;
    auto value = [&](float v) { return num(held ? v : lane.valueMin + v * span, 3); };
    if(points.size() <= 6) {
        out << ":";
        for(const auto& p : points) out << " " << num(p.beat) << "=" << value(p.value);
    } else {
        out << ", " << value(low) << ".." << value(high);
    }
    if(!lane.curveInterpolation.empty() && !held) out << " (" << lane.curveInterpolation << ")";
    out << "\n";
}

inline std::string bindingTargets(const Track& track, const Lane& lane) {
    std::vector<std::string> paths;
    auto add = [&](const std::string& id) {
        if(id.empty()) return;
        for(const auto& binding : track.bindings)
            if(binding.id == id && std::find(paths.begin(), paths.end(), binding.parameterPath) == paths.end())
                paths.push_back(binding.parameterPath);
    };
    for(const auto& id : lane.bindingIds) add(id);
    std::string text;
    for(const auto& path : paths) text += (text.empty() ? "" : ", ") + path;
    return text;
}

inline std::string trackKind(const Track& track) {
    if(track.isMuteTrack) return "Mute track";
    if(track.isFxTrack) return "FX track";
    if(track.isMarkerTrack) return "Marker track";
    if(track.isGlobalTrack) return "Global track";
    if(track.isMorphTrack) return "Macro Morphing track";
    if(track.isFolder) return "folder";
    if(track.isMacroTrack()) return "macro track";
    if(track.isWaveTrack) return "audio (Wave) track";
    if(track.isMixerTrack()) return "mixer " + track.mixerRole + " track";
    if(track.isChannelTrack()) return "instrument";
    return "automation";
}

inline const Track* findTrackById(const Sequence& sequence, const std::string& id) {
    for(const auto& track : sequence.tracks) if(track.id == id) return &track;
    return nullptr;
}

// One track: its header line, then its clips and lanes.
inline void describeTrack(std::ostringstream& out, const Sequence& sequence, const Track& track, const SongInfo& info,
                          const Hooks& hooks, double from, double to, bool detailed) {
    out << "- " << track.name << "  {" << track.id << "} " << trackKind(track);
    if(track.isChannelTrack()) {
        const auto live = hooks.trackInstrument ? hooks.trackInstrument(track) : std::string();
        out << ": " << (live.empty() ? modelFromNodeName(track.channelSource) + " (" + track.channelSource + " in " +
                                       (track.channelCanvas.empty() ? std::string("root") : track.channelCanvas) + ")" : live);
    }
    if(track.muted) out << " MUTED";
    if(track.solo) out << " SOLO";
    if(!track.parentId.empty())
        if(const auto* parent = findTrackById(sequence, track.parentId)) out << " (in folder " << parent->name << ")";
    out << "\n";
    if(track.isMuteTrack || track.isFxTrack) {
        const bool all = track.isMuteTrack ? track.muteAll : track.fxAll;
        const auto& listed = track.isMuteTrack ? track.muteTracks : track.fxTracks;
        std::string names;
        for(const auto& id : listed) {
            const auto* other = findTrackById(sequence, id);
            names += (names.empty() ? "" : ", ") + (other != nullptr ? other->name : id + " (no such track)");
        }
        out << "  targets: " << (all ? (names.empty() ? std::string("every channel track") : "every channel track except " + names)
                                     : (names.empty() ? std::string("none") : names));
        out << "; glide " << num(track.isMuteTrack ? track.muteGlideMs : track.fxGlideMs, 1) << " ms\n";
        if(track.isFxTrack) {
            out << "  effects:";
            if(track.fxEffects.empty()) out << " none";
            for(const auto& effect : track.fxEffects) {
                out << " " << effect.name << " [" << effect.model << "]";
                if(detailed && !effect.values.empty()) {
                    out << " (";
                    for(size_t i = 0; i < effect.values.size(); ++i) {
                        const auto& v = effect.values[i];
                        out << (i ? ", " : "") << v.parameter << " " << num(v.block, 3);
                        if(v.ramp) out << "->" << num(v.end, 3);
                    }
                    out << ")";
                }
                out << ";";
            }
            out << "\n";
        }
    }
    for(const auto& clip : track.clips) {
        const double clipEnd = clip.startBeat + clip.durationBeats;
        if(clipEnd <= from + 1e-9 || clip.startBeat >= to - 1e-9) continue;
        out << "  clip \"" << clip.name << "\" beats " << num(clip.startBeat) << "-" << num(clipEnd)
            << " (bars " << barOf(clip.startBeat, info.beatsPerBar()) << "-" << barOf(std::max(clip.startBeat, clipEnd - 1e-6), info.beatsPerBar()) << ")";
        const double source = ofxOceanodeTimelineClipTime::sourceDuration(clip);
        if(clip.repeatContent && clip.durationBeats > source + 1e-6) out << ", content " << num(source) << " beats repeated";
        if(std::abs(ofxOceanodeTimelineClipTime::effectiveStretch(clip) - 1.0) > 1e-6)
            out << ", stretched x" << num(ofxOceanodeTimelineClipTime::effectiveStretch(clip));
        if(clip.reversed) out << ", reversed";
        if(clip.muted) out << ", MUTED";
        if(clip.chance < 0.999f) out << ", chance " << shortNum(clip.chance, 2);
        if(track.isFxTrack && clip.fxChance < 0.999f) out << ", effect chance " << shortNum(clip.fxChance, 2);
        if(!clip.waveFilePath.empty()) {
            const auto slash = clip.waveFilePath.find_last_of('/');
            out << ", file " << (slash == std::string::npos ? clip.waveFilePath : clip.waveFilePath.substr(slash + 1));
            if(std::abs(clip.waveGain - 1.0f) > 0.01f) out << " gain " << num(clip.waveGain, 2);
        }
        out << "\n";
        for(const auto& lane : clip.lanes) {
            const std::string indent = "    ";
            switch(lane.type) {
                case LaneType::PianoRoll: describePianoLane(out, clip, lane, info, from, to, detailed, indent); break;
                case LaneType::DrumGrid: describeDrumLane(out, clip, lane, info, from, to, detailed, indent); break;
                case LaneType::MultiGate:
                    describeGateLane(out, clip, lane, track.isMuteTrack ? "gaps (silent)" : track.isFxTrack ? "effect blocks" : "gates", indent);
                    break;
                case LaneType::Wave: break;
                default: {
                    describeCurveLane(out, lane, indent);
                    const auto targets = bindingTargets(track, lane);
                    if(!targets.empty()) out << indent << "  drives " << targets << "\n";
                }
            }
        }
    }
}

// A Markov region's steps, one line each: "1 CmMaj9 -> 2 .75, 9 .25" (the
// steps it may jump to and their weights; "-> next" when all are 0), with the
// chords a step may play instead in brackets.
inline std::string markovStepsText(const ofxOceanodeTimelineHarmonyMarkov& m, const std::string& indent) {
    std::ostringstream out;
    for(size_t i = 0; i < m.states.size(); ++i) {
        const auto& state = m.states[i];
        out << indent << i + 1 << " " << state.text;
        if(!state.alternatives.empty()) {
            out << " [or";
            for(const auto& choice : state.alternatives) out << " " << choice.text << " " << shortNum(choice.weight, 2);
            out << "; itself " << shortNum(state.weight, 2) << "]";
        }
        std::string jumps;
        for(size_t j = 0; j < state.weights.size() && j < m.states.size(); ++j)
            if(state.weights[j] > 0.0f) jumps += (jumps.empty() ? "" : ", ") + std::to_string(j + 1) + " " + shortNum(state.weights[j], 3);
        out << " -> " << (jumps.empty() ? "next" : jumps) << "\n";
    }
    return out.str();
}

// What a Markov region is, in one line (without its steps).
inline std::string markovHeader(const ofxOceanodeTimelineHarmonyMarkov& m) {
    std::ostringstream out;
    out << "MARKOV region, " << m.states.size() << " steps, a chord every " << shortNum(m.step) << " beats, drawn as it plays";
    if(m.drift < 0.999f) out << " (drift " << shortNum(m.drift, 2) << ": the chance a chord is drawn again each pass)";
    if(m.landing >= 0 && m.landing < static_cast<int>(m.states.size())) out << ", always ends on step " << m.landing + 1;
    if(m.boldness < -0.01f) out << ", leans smooth " << shortNum(-m.boldness, 2);
    else if(m.boldness > 0.01f) out << ", leans bold " << shortNum(m.boldness, 2);
    return out.str();
}

inline std::string harmonyText(const Sequence& sequence, const SongInfo& info) {
    namespace theory = ofxOceanodeTimelineHarmonyTheory;
    const auto& h = sequence.harmony;
    if(h.empty() || (h.chords.empty() && h.keys.empty())) return "";
    std::ostringstream out;
    out << "HARMONY";
    for(const auto& key : h.keys) out << " key " << theory::keyName(theory::keyAt(h, key.beat)) << " from beat " << num(key.beat) << ";";
    out << "\n";
    const double bpb = info.beatsPerBar();
    // Regions with the same steps print them once.
    std::vector<std::pair<std::string, double>> printedSteps;
    for(const auto& chord : h.chords) {
        const auto key = theory::keyAt(h, chord.beat);
        out << "  beats " << num(chord.beat) << "-" << num(chord.beat + chord.length)
            << " (bars " << barOf(chord.beat, bpb) << "-" << barOf(chord.beat + chord.length - 1e-6, bpb) << "): ";
        if(chord.isMarkov()) {
            const auto& m = chord.markov.front();
            const std::string steps = markovStepsText(m, "      ");
            out << markovHeader(m);
            const auto same = std::find_if(printedSteps.begin(), printedSteps.end(), [&](const auto& p) { return p.first == steps; });
            if(same != printedSteps.end()) out << "; same steps as the region at beat " << num(same->second) << "\n";
            else {
                out << "; steps (jumps to step: weight):\n" << steps;
                printedSteps.emplace_back(steps, chord.beat);
            }
            continue;
        }
        out << theory::symbol(chord, key);
        if(!chord.scale) out << " (" << theory::roman(chord, key) << ")";
        out << "\n";
    }
    if(h.hasMarkov())
        out << "  (a Markov region's chords change from pass to pass: followers re-voice to what is drawn, so their pitches change too; "
               "set_harmony writes over a region only after removing it whole)\n";
    if(h.variation.on()) {
        const auto& v = h.variation;
        out << "  variation:";
        if(v.transposes()) out << " transpose chance " << shortNum(v.transposeChance, 2) << " up to " << v.transposeRange
                               << (v.transposeDiatonic ? " scale steps" : " semitones") << ";";
        if(v.inverts()) out << " inversion chance " << shortNum(v.inversionChance, 2) << " up to " << v.inversionRange << ";";
        if(v.sequences()) {
            out << " transposition sequence";
            for(int s : v.sequence) out << " " << s;
            out << ";";
        }
        out << "\n";
    }
    if(h.live()) out << "  seed " << h.seed << (h.seed == 0 ? " (draws anew each pass)" : " (same draws every pass)") << "\n";
    if(!h.followers.empty()) out << "  followed by " << h.followers.size() << " node(s)\n";
    // (The chords above are as written; these knobs change how they sound.)
    if(h.transformed())
        out << "  plays as written, then: shift " << h.degreeShift << " degrees, " << (h.negative ? "negative, " : "")
            << "transpose " << h.transpose << " semitones, inversion " << h.inversion << "\n";
    if(h.glide >= 0.0f) out << "  chord changes glide " << num(h.glide) << " beats in its followers\n";
    return out.str();
}

// The whole song, compact: what get_state("song") returns.
inline std::string songSummary(const Sequence& sequence, const SongInfo& info, const Hooks& hooks = {}) {
    std::ostringstream out;
    const double end = songEnd(sequence, info);
    const double bpb = info.beatsPerBar();
    out << "SONG " << num(info.bpm, 2) << " BPM, " << info.numerator << "/" << info.denominator
        << ", " << num(end) << " beats (" << barOf(end - 1e-6, bpb) << " bars)";
    if(sequence.play.loopEnabled)
        out << ", loop beats " << num(sequence.play.loopStartBeat) << "-" << num(sequence.play.loopEndBeat);
    out << ". Beats from 0; bar n starts at beat " << num(bpb) << "x(n-1). Notes: MIDI names (C4 = 60), (length in beats).\n";
    out << harmonyText(sequence, info);
    out << "TRACKS (" << sequence.tracks.size() << ", top to bottom)\n";
    for(const auto& track : sequence.tracks) describeTrack(out, sequence, track, info, hooks, 0.0, end, false);
    if(hooks.mixer) out << hooks.mixer();
    return out.str();
}

// Every track's notes bar by bar over [from, to): get_state("bars 5-8").
inline std::string barsDetail(const Sequence& sequence, const SongInfo& info, double from, double to, const Hooks& hooks = {}) {
    std::ostringstream out;
    const double bpb = info.beatsPerBar();
    out << "BARS " << barOf(from, bpb) << "-" << barOf(to - 1e-6, bpb) << " (beats " << num(from) << "-" << num(to)
        << "; positions inside each bar, from 0)\n";
    // The harmony there only.
    const auto& h = sequence.harmony;
    for(const auto& chord : h.chords) {
        if(chord.beat + chord.length <= from + 1e-9 || chord.beat >= to - 1e-9) continue;
        const auto key = ofxOceanodeTimelineHarmonyTheory::keyAt(h, chord.beat);
        out << "  chord beats " << num(chord.beat) << "-" << num(chord.beat + chord.length) << ": "
            << (chord.isMarkov() ? markovHeader(chord.markov.front()) + " (steps in get_state(\"song\"))"
                                 : ofxOceanodeTimelineHarmonyTheory::symbol(chord, key)) << "\n";
    }
    for(const auto& track : sequence.tracks) describeTrack(out, sequence, track, info, hooks, from, to, true);
    return out.str();
}

// One track in full over [from, to): get_track.
inline std::string trackDetail(const Sequence& sequence, const Track& track, const SongInfo& info, double from, double to,
                               const Hooks& hooks = {}) {
    std::ostringstream out;
    describeTrack(out, sequence, track, info, hooks, from, to, true);
    if(!track.bindings.empty()) {
        out << "  targets:";
        for(const auto& binding : track.bindings) out << " " << binding.parameterPath << (binding.missingTarget ? " (missing)" : "") << ";";
        out << "\n";
    }
    return out.str();
}

// A track by name (case-insensitive), id, or 1-based position.
inline const Track* findTrack(const Sequence& sequence, const std::string& query) {
    if(query.empty()) return nullptr;
    for(const auto& track : sequence.tracks) if(track.id == query) return &track;
    const auto wanted = lowerCopy(query);
    for(const auto& track : sequence.tracks) if(lowerCopy(track.name) == wanted) return &track;
    if(std::all_of(query.begin(), query.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); })) {
        const int index = std::atoi(query.c_str()) - 1;
        if(index >= 0 && index < static_cast<int>(sequence.tracks.size())) return &sequence.tracks[static_cast<size_t>(index)];
    }
    for(const auto& track : sequence.tracks) if(lowerCopy(track.name).find(wanted) != std::string::npos) return &track;
    return nullptr;
}

// "5-8" / "5" / "" (everything) as beats; bars are 1-based. False: unreadable.
inline bool parseBars(const std::string& text, const SongInfo& info, double songLength, double& from, double& to) {
    std::string t;
    for(char c : text) if(!std::isspace(static_cast<unsigned char>(c))) t += c;
    for(const char* prefix : {"bars", "bar"}) if(lowerCopy(t).rfind(prefix, 0) == 0) { t.erase(0, std::strlen(prefix)); break; }
    if(t.empty() || lowerCopy(t) == "all" || lowerCopy(t) == "song") { from = 0.0; to = songLength; return true; }
    int a = 0, b = 0;
    char dash = 0;
    const double bpb = info.beatsPerBar();
    if(std::sscanf(t.c_str(), "%d%c%d", &a, &dash, &b) == 3 && (dash == '-' || dash == ':') && a >= 1 && b >= a) {
        from = (a - 1) * bpb; to = b * bpb; return true;
    }
    if(std::sscanf(t.c_str(), "%d", &a) == 1 && a >= 1) { from = (a - 1) * bpb; to = a * bpb; return true; }
    return false;
}

}  // namespace ofxOceanodeTimelineAssistant
