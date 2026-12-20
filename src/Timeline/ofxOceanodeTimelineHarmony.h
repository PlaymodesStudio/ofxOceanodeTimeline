//
//  ofxOceanodeTimelineHarmony.h
//  ofxOceanodeTimeline
//
//  Reading and writing a timeline's harmony (ofxOceanodeTimelineHarmony in
//  the model: keys and chords over its beats) with the chord theory shared
//  with HarmonyBox (ofxOceanodeHarmonyTheory.h, core): what sounds at a beat,
//  how a chord is written (its symbol, its Roman numeral in the key), chords
//  typed as text ("Dm7 G7 | Cmaj7", or "ii7 V7 | I"), the key's chords for
//  a palette, and the scale a follower (Global Pitch, a roll's shading)
//  takes at a beat. docs/harmony-track-design.md. Header only.
//

#pragma once

#include "ofxOceanodeHarmonyTheory.h"
#include "ofxOceanodeTimelineModel.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ofxOceanodeTimelineHarmonyTheory {

using Data = ofxOceanodeTimelineHarmony;
using ChordData = ofxOceanodeTimelineHarmonyChord;
using KeyData = ofxOceanodeTimelineHarmonyKey;

inline harmonybox::Key keyAt(const Data& h, double beat) {
    harmonybox::Key key;   // C major before any
    for(const auto& k : h.keys) {
        if(k.beat > beat + 1e-9) break;
        key.tonic = harmonybox::pc(k.tonic);
        key.mode = std::clamp(k.mode, 0, harmonybox::NUM_MODES - 1);
    }
    return key;
}

inline const ChordData* chordAt(const Data& h, double beat) {
    for(const auto& c : h.chords)
        if(beat >= c.beat - 1e-9 && beat < c.beat + c.length - 1e-9) return &c;
    return nullptr;
}

inline harmonybox::Chord toChord(const ChordData& c) {
    harmonybox::Chord chord;
    chord.root = harmonybox::pc(c.root);
    chord.bass = c.bass < 0 ? -1 : harmonybox::pc(c.bass);
    chord.iv = c.intervals.empty() ? std::vector<int>{0, 4, 7} : c.intervals;
    chord.quality = c.quality;
    return chord;
}
inline ChordData fromChord(const harmonybox::Chord& chord, double beat, double length) {
    ChordData c;
    c.beat = beat;
    c.length = length;
    c.root = chord.root;
    c.bass = chord.bass;
    c.intervals = chord.iv;
    c.quality = chord.quality;
    return c;
}

inline std::string symbol(const ChordData& c, const harmonybox::Key& key) { return toChord(c).name(key.flats()); }
inline std::string roman(const ChordData& c, const harmonybox::Key& key) { return harmonybox::roman(toChord(c), key); }
inline std::string keyName(const harmonybox::Key& key) {
    return harmonybox::pcName(key.tonic, key.flats()) + " " + harmonybox::modeNames()[std::clamp(key.mode, 0, harmonybox::NUM_MODES - 1)];
}

// A Roman numeral in `key` ("ii7", "V7", "bVII", "viio", "IVmaj7", "V/V"
// is not read): a chord, or false.
inline bool parseRoman(const std::string& textIn, const harmonybox::Key& key, harmonybox::Chord& out) {
    std::string text = textIn;
    size_t p = 0;
    int accidental = 0;
    while(p < text.size() && (text[p] == 'b' || text[p] == '#')) { accidental += text[p] == 'b' ? -1 : 1; ++p; }
    static const char* numerals[7] = {"vii", "iii", "vi", "iv", "ii", "v", "i"};   // longest first
    static const int degrees[7] = {6, 2, 5, 3, 1, 4, 0};
    std::string lowerRest;
    for(size_t i = p; i < text.size(); ++i) lowerRest += static_cast<char>(std::tolower(static_cast<unsigned char>(text[i])));
    int degree = -1;
    size_t length = 0;
    for(int i = 0; i < 7; ++i) {
        const std::string n = numerals[i];
        if(lowerRest.compare(0, n.size(), n) == 0) { degree = degrees[i]; length = n.size(); break; }
    }
    if(degree < 0) return false;
    const bool minor = std::islower(static_cast<unsigned char>(text[p])) != 0;
    std::string suffix = text.substr(p + length);
    // The suffix as a quality, by the numeral's case.
    std::string quality;
    if(suffix == "o" || suffix == "°") quality = "dim";
    else if(suffix == "o7" || suffix == "°7") quality = "dim7";
    else if(suffix == "ø" || suffix == "ø7") quality = "m7b5";
    else if(suffix == "+") quality = "aug";
    else if(minor) quality = "m" + suffix;
    else quality = suffix;
    const int root = harmonybox::pc(key.tonic + harmonybox::modeScale(key.mode)[degree] + accidental);
    harmonybox::Chord chord;
    if(!harmonybox::parseChord(harmonybox::pcName(root, false) + quality, chord)) return false;
    out = chord;
    return true;
}

// A chord symbol, else a Roman numeral in `key`.
inline bool parseToken(const std::string& token, const harmonybox::Key& key, harmonybox::Chord& out) {
    if(token.empty()) return false;
    const char first = static_cast<char>(std::toupper(static_cast<unsigned char>(token[0])));
    // (A note name first: a symbol; "I", "V"... are numerals.)
    if(first >= 'A' && first <= 'G' && harmonybox::parseChord(token, out)) return true;
    return parseRoman(token, key, out);
}

// Chords typed as text, from `start`: bars split by '|' (each bar's chords
// share it equally); without any '|', one chord a bar. Unread words are
// left out; `unread` counts them.
inline std::vector<ChordData> typeChords(const Data& h, const std::string& text, double start, double beatsPerBar,
                                         int* unread = nullptr) {
    auto words = [](const std::string& part) {
        std::vector<std::string> out;
        std::string word;
        for(char ch : part) {
            if(std::isspace(static_cast<unsigned char>(ch)) || ch == ',') { if(!word.empty()) out.push_back(word); word.clear(); }
            else word += ch;
        }
        if(!word.empty()) out.push_back(word);
        return out;
    };
    std::vector<std::vector<std::string>> bars;
    if(text.find('|') != std::string::npos) {
        size_t from = 0;
        while(from <= text.size()) {
            const size_t cut = std::min(text.find('|', from), text.size());
            const auto bar = words(text.substr(from, cut - from));
            if(!bar.empty()) bars.push_back(bar);
            from = cut + 1;
        }
    } else for(const auto& word : words(text)) bars.push_back({word});
    std::vector<ChordData> out;
    if(unread != nullptr) *unread = 0;
    double at = start;
    for(const auto& bar : bars) {
        if(bar.empty()) continue;
        const double each = beatsPerBar / static_cast<double>(bar.size());
        for(const auto& token : bar) {
            harmonybox::Chord chord;
            if(parseToken(token, keyAt(h, at), chord)) out.push_back(fromChord(chord, at, each));
            else if(unread != nullptr) ++*unread;
            at += each;
        }
    }
    return out;
}

// `chord` in its place: what it covers of the others is cut away (a chord
// cut in two keeps both ends).
inline void putChord(Data& h, const ChordData& chord) {
    const double from = chord.beat, to = chord.beat + chord.length;
    std::vector<ChordData> kept;
    for(const auto& c : h.chords) {
        const double a = c.beat, b = c.beat + c.length;
        if(b <= from + 1e-9 || a >= to - 1e-9) { kept.push_back(c); continue; }
        if(a < from - 1e-9) { auto left = c; left.length = from - a; kept.push_back(left); }
        if(b > to + 1e-9) { auto right = c; right.beat = to; right.length = b - to; kept.push_back(right); }
    }
    kept.push_back(chord);
    std::sort(kept.begin(), kept.end(), [](const auto& x, const auto& y) { return x.beat < y.beat; });
    h.chords = std::move(kept);
}

// A key from `beat` on (the one already there replaced).
inline void putKey(Data& h, double beat, int tonic, int mode) {
    h.keys.erase(std::remove_if(h.keys.begin(), h.keys.end(), [&](const auto& k) { return std::abs(k.beat - beat) < 1e-6; }), h.keys.end());
    h.keys.push_back({beat, harmonybox::pc(tonic), std::clamp(mode, 0, harmonybox::NUM_MODES - 1)});
    std::sort(h.keys.begin(), h.keys.end(), [](const auto& x, const auto& y) { return x.beat < y.beat; });
}

// The key's chords on its seven degrees (triads, or sevenths), for the palette.
inline std::vector<harmonybox::Chord> diatonicChords(const harmonybox::Key& key, bool sevenths) {
    std::vector<harmonybox::Chord> out;
    for(int degree = 0; degree < 7; ++degree)
        out.push_back(harmonybox::diatonic(key.tonic, harmonybox::modeScale(key.mode), degree, sevenths ? 4 : 3));
    return out;
}

// What a follower takes at `beat`: a root (pitch class) and the scale's
// degrees above it, as Global Pitch has them. follow: 0 the key's scale, 1
// the chord's scale (the key bent to the chord), 2 the chord's tones. With
// no chord there, the key's scale.
inline void scaleAt(const Data& h, double beat, int follow, int& root, std::vector<float>& degrees) {
    const auto key = keyAt(h, beat);
    const auto* chord = follow == 0 ? nullptr : chordAt(h, beat);
    degrees.clear();
    if(chord == nullptr) {
        root = key.tonic;
        for(int v : harmonybox::modeScale(key.mode)) degrees.push_back(static_cast<float>(v));
        return;
    }
    const auto c = toChord(*chord);
    root = c.root;
    if(follow == 2) {
        for(int p : c.pcs()) degrees.push_back(static_cast<float>(harmonybox::pc(p - c.root)));
        std::sort(degrees.begin(), degrees.end());
        degrees.erase(std::unique(degrees.begin(), degrees.end()), degrees.end());
        return;
    }
    degrees = harmonybox::chordScale(c, key);
}

// The pitch classes at `beat`: the chord's tones and its scale (bit p =
// pitch class p), for a roll's shading; both the key's scale with no chord.
inline void masksAt(const Data& h, double beat, uint16_t& tones, uint16_t& scale) {
    const auto key = keyAt(h, beat);
    scale = 0;
    tones = 0;
    if(const auto* chord = chordAt(h, beat)) {
        const auto c = toChord(*chord);
        tones = c.mask();
        for(float d : harmonybox::chordScale(c, key)) scale |= static_cast<uint16_t>(1u << harmonybox::pc(c.root + static_cast<int>(d)));
    } else {
        for(int v : key.scale()) scale |= static_cast<uint16_t>(1u << v);
    }
}

// ---- Composition aids (phase 4) ----

// Chords that can take this one's place, with what they are: the tritone
// substitute of a dominant, the relative, the parallel, and (to put before
// it) its secondary dominant.
struct Substitute { std::string label; harmonybox::Chord chord; bool before = false; };
inline std::vector<Substitute> substitutes(const ChordData& data) {
    const auto c = toChord(data);
    std::vector<Substitute> out;
    auto make = [](int root, const std::string& quality) { return harmonybox::makeChord(harmonybox::pc(root), quality); };
    if(c.isDominant()) out.push_back({"Tritone substitute", make(c.root + 6, "7")});
    if(c.isMinor()) {
        out.push_back({"Relative major", make(c.root + 3, c.has(10) ? "maj7" : "")});
        out.push_back({"Parallel major", make(c.root, c.has(10) ? "maj7" : "")});
    } else if(c.has(4)) {
        out.push_back({"Relative minor", make(c.root - 3, c.has(11) ? "m7" : "m")});
        out.push_back({"Parallel minor", make(c.root, c.has(11) ? "m7" : "m")});
    }
    out.push_back({"Its secondary dominant, before it", make(c.root + 7, "7"), true});
    return out;
}

// Common progressions, as numerals in the key (one chord a bar).
inline const std::vector<std::pair<std::string, std::string>>& progressions() {
    static const std::vector<std::pair<std::string, std::string>> list = {
        {"Pop (I V vi IV)", "I V vi IV"},
        {"Axis (vi IV I V)", "vi IV I V"},
        {"Fifties (I vi IV V)", "I vi IV V"},
        {"Jazz ii-V-I", "ii7 V7 Imaj7 Imaj7"},
        {"Jazz turnaround (I vi ii V)", "Imaj7 vi7 ii7 V7"},
        {"Royal road (IV V iii vi)", "IVmaj7 V7 iii7 vi7"},
        {"Canon (I V vi iii IV I IV V)", "I V vi iii IV I IV V"},
        {"Andalusian (i bVII bVI V)", "i bVII bVI V"},
        {"Minor plagal (i iv i v)", "i iv i v"},
        {"Dorian vamp (i7 IV7)", "i7 IV7 i7 IV7"},
        {"Mixolydian (I bVII IV I)", "I bVII IV I"},
        {"Blues (12 bars)", "I7 I7 I7 I7 IV7 IV7 I7 I7 V7 IV7 I7 V7"},
    };
    return list;
}

// Chords from notes: where the set of notes sounding changes, a chord of
// those notes (its bass their lowest) for that stretch; the same chord in a
// row is one. Notes as (start beat, length, pitch) on the timeline.
struct HeldNote { double beat, length; int pitch; };
inline std::vector<ChordData> chordsFromNotes(const std::vector<HeldNote>& notes, double minimumLength = 0.25) {
    std::vector<double> cuts;
    for(const auto& n : notes) { cuts.push_back(n.beat); cuts.push_back(n.beat + n.length); }
    std::sort(cuts.begin(), cuts.end());
    cuts.erase(std::unique(cuts.begin(), cuts.end(), [](double a, double b) { return std::abs(a - b) < 1e-6; }), cuts.end());
    std::vector<ChordData> out;
    for(size_t i = 0; i + 1 < cuts.size(); ++i) {
        const double from = cuts[i], to = cuts[i + 1];
        std::vector<int> pcs;
        int bass = 1000;
        for(const auto& n : notes)
            if(n.beat < to - 1e-6 && n.beat + n.length > from + 1e-6) { pcs.push_back(n.pitch); bass = std::min(bass, n.pitch); }
        if(pcs.empty()) continue;
        const auto chord = harmonybox::fromPcs(pcs, bass);
        if(!out.empty() && std::abs(out.back().beat + out.back().length - from) < 1e-6 && toChord(out.back()).same(chord))
            out.back().length += to - from;
        else out.push_back(fromChord(chord, from, to - from));
    }
    // Stretches too short to be a chord (a passing note) join the one before.
    std::vector<ChordData> kept;
    for(const auto& c : out) {
        if(c.length < minimumLength - 1e-6 && !kept.empty() && std::abs(kept.back().beat + kept.back().length - c.beat) < 1e-6)
            kept.back().length += c.length;
        else kept.push_back(c);
    }
    return kept;
}

inline std::vector<int> chordStack(const Data& h, double beat, int pitch);

// Generate: a progression in a key, by a style of HarmonyBox's generator
// (harmonybox::styleNames()). The audio addon that has the generator
// (ofxOceanodeSuperCollider) fills the slot; empty: none here.
struct GenerateRequest {
    int style = 0, key = 0, mode = 0, count = 4;
    float color = 0.3f, extensions = 0.4f, tension = 0.4f;
    uint64_t seed = 1;
};
inline std::function<std::vector<harmonybox::Chord>(const GenerateRequest&)>& generator() {
    static std::function<std::vector<harmonybox::Chord>(const GenerateRequest&)> slot;
    return slot;
}

// Notes from the harmony for a part that plays it (a pad, a bass line),
// one per chord stretch from `from` to `to` (timeline beats): the chord
// voiced close from near `around` (a pad), or its bass in the octave from
// `around` (a bass line).
inline std::vector<HeldNote> partFromHarmony(const Data& h, double from, double to, bool bass, int around) {
    std::vector<HeldNote> out;
    for(const auto& chord : h.chords) {
        const double a = std::max(from, chord.beat), b = std::min(to, chord.beat + chord.length);
        if(b <= a + 1e-6) continue;
        if(bass) {
            const auto c = toChord(chord);
            out.push_back({a, b - a, around + harmonybox::pc(c.bassPc() - around)});
            continue;
        }
        for(int pitch : chordStack(h, chord.beat, around)) out.push_back({a, b - a, pitch});
    }
    return out;
}

// ---- Follow: notes as places in the harmony ----

// The semitones above the root a following note counts its degrees in, at
// `beat`: the chord's tones (0), its scale (1), or every semitone (2, bass
// lines: the root and intervals above it). With no chord there, the key's
// scale from its tonic.
inline std::vector<int> followSteps(const Data& h, double beat, int as, int& root) {
    std::vector<int> steps;
    const auto key = keyAt(h, beat);
    const auto* chord = chordAt(h, beat);
    if(as == 2) {
        root = chord != nullptr ? harmonybox::pc(chord->root) : key.tonic;
        for(int s = 0; s < 12; ++s) steps.push_back(s);
        return steps;
    }
    if(chord == nullptr) {
        root = key.tonic;
        for(int v : harmonybox::modeScale(key.mode)) steps.push_back(v);
        return steps;
    }
    const auto c = toChord(*chord);
    root = c.root;
    if(as == 1) for(float d : harmonybox::chordScale(c, key)) steps.push_back(static_cast<int>(d));
    else for(int p : c.pcs()) steps.push_back(harmonybox::pc(p - c.root));
    std::sort(steps.begin(), steps.end());
    steps.erase(std::unique(steps.begin(), steps.end()), steps.end());
    if(steps.empty() || steps.front() != 0) steps.insert(steps.begin(), 0);
    return steps;
}
// `pitch` at `beat` as a place: the step at or under it, the octave (from
// the root's pitch class) and the semitones above that step.
inline void placeOf(const Data& h, double beat, int as, int pitch, int& degree, int& octave, int& offset) {
    int root = 0;
    const auto steps = followSteps(h, beat, as, root);
    const int rel = pitch - root;
    octave = static_cast<int>(std::floor(rel / 12.0));
    const int within = rel - 12 * octave;
    degree = 0;
    for(size_t i = 0; i < steps.size(); ++i) if(steps[i] <= within) degree = static_cast<int>(i);
    offset = within - steps[degree];
}
// The pitch of a place at `beat` (a degree past the steps carries on into
// the next octave).
inline int pitchOf(const Data& h, double beat, int as, int degree, int octave, int offset) {
    int root = 0;
    const auto steps = followSteps(h, beat, as, root);
    const int n = static_cast<int>(steps.size());
    if(n == 0) return std::clamp(root + 12 * octave + offset, 0, 127);
    const int carry = degree >= 0 ? degree / n : -((-degree + n - 1) / n);
    const int d = degree - carry * n;
    return std::clamp(root + 12 * (octave + carry) + steps[d] + offset, 0, 127);
}
// The chord sounding at `beat` voiced close upwards from near `pitch` (its
// lowest note the chord's bass at or under it): the chord brush.
inline std::vector<int> chordStack(const Data& h, double beat, int pitch) {
    std::vector<int> stack;
    const auto* chord = chordAt(h, beat);
    if(chord == nullptr) return stack;
    const auto c = toChord(*chord);
    int bass = pitch - harmonybox::pc(pitch - c.bassPc());
    stack.push_back(bass);
    for(int v : c.iv) {
        int p = c.root + v;
        while(p <= stack.back()) p += 12;
        while(p - 12 > stack.back()) p -= 12;
        if(harmonybox::pc(p) == harmonybox::pc(bass) && p != bass) continue;
        stack.push_back(p);
    }
    std::sort(stack.begin(), stack.end());
    stack.erase(std::unique(stack.begin(), stack.end()), stack.end());
    for(auto& p : stack) p = std::clamp(p, 0, 127);
    return stack;
}

} // namespace ofxOceanodeTimelineHarmonyTheory
