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

} // namespace ofxOceanodeTimelineHarmonyTheory
