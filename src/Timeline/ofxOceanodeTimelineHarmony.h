//
//  ofxOceanodeTimelineHarmony.h
//  ofxOceanodeTimeline
//
//  Reading and writing a timeline's harmony (ofxOceanodeTimelineHarmony in
//  the model: keys and chords over its beats) with the chord theory shared
//  with HarmonyBox (ofxOceanodeHarmonyTheory.h, core): what sounds at a beat,
//  how a chord is written (its symbol, its Roman numeral in the key), chords
//  typed as text ("Dm7 G7 | Cmaj7", or "ii7 V7 | I", or scales: "C dorian"), the key's chords for
//  a palette, and the scale a follower (Global Pitch, a roll's shading)
//  takes at a beat. docs/harmony-track-design.md. Header only.
//

#pragma once

#include "ofxOceanodeHarmonyTheory.h"
#include "ofxOceanodeChordNames.h"
#include "ofxOceanodeTimelineModel.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <deque>
#include <cstdint>
#include <functional>
#include <sstream>
#include <map>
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

// The scale of the key at a beat, where it is one of its own (ofxOceanodeTimelineHarmonyKey::scale): nullptr, the mode's.
inline const std::vector<int>* keyScaleAt(const Data& h, double beat) {
    const std::vector<int>* scale = nullptr;
    for(const auto& k : h.keys) {
        if(k.beat > beat + 1e-9) break;
        scale = k.scale.empty() ? nullptr : &k.scale;
    }
    return scale;
}

inline const ChordData* chordAt(const Data& h, double beat) {
    for(const auto& c : h.chords)
        if(beat >= c.beat - 1e-9 && beat < c.beat + c.length - 1e-9) return &c;
    return nullptr;
}

// ---- Scales: a region of the Harmony row can be a scale ----

struct ScaleType { const char* name; std::vector<int> steps; std::vector<const char*> aliases; };
inline const std::vector<ScaleType>& scaleTypes() {
    static const std::vector<ScaleType> builtIn = {
        {"major", {0, 2, 4, 5, 7, 9, 11}, {"ionian"}},
        {"dorian", {0, 2, 3, 5, 7, 9, 10}, {}},
        {"phrygian", {0, 1, 3, 5, 7, 8, 10}, {}},
        {"lydian", {0, 2, 4, 6, 7, 9, 11}, {}},
        {"mixolydian", {0, 2, 4, 5, 7, 9, 10}, {}},
        {"minor", {0, 2, 3, 5, 7, 8, 10}, {"aeolian", "naturalminor"}},
        {"locrian", {0, 1, 3, 5, 6, 8, 10}, {}},
        {"harmonic minor", {0, 2, 3, 5, 7, 8, 11}, {}},
        {"melodic minor", {0, 2, 3, 5, 7, 9, 11}, {"jazzminor"}},
        {"lydian dominant", {0, 2, 4, 6, 7, 9, 10}, {"lydianb7"}},
        {"altered", {0, 1, 3, 4, 6, 8, 10}, {"superlocrian"}},
        {"phrygian dominant", {0, 1, 4, 5, 7, 8, 10}, {}},
        {"hungarian minor", {0, 2, 3, 6, 7, 8, 11}, {}},
        {"major pentatonic", {0, 2, 4, 7, 9}, {"pentatonic"}},
        {"minor pentatonic", {0, 3, 5, 7, 10}, {}},
        {"blues", {0, 3, 5, 6, 7, 10}, {}},
        {"whole tone", {0, 2, 4, 6, 8, 10}, {"wholetone"}},
        {"diminished", {0, 2, 3, 5, 6, 8, 9, 11}, {"wholehalf", "whdiminished"}},
        {"half-whole", {0, 1, 3, 4, 6, 7, 9, 10}, {"halfwhole", "hwdiminished", "dominantdiminished"}},
        {"chromatic", {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11}, {}},
    };
    // With the scales of the Pitchclass bank (scales.txt, the list SC Pitch and ChordBox read), once it is
    // loaded: every scale there whose name the list does not have yet. Their notes are folded into one octave.
    static std::vector<ScaleType> all = builtIn;
    static std::deque<std::string> names;
    static size_t bankSize = 0;
    const auto& bank = ofxOceanodeChordNames::shared().scaleLibrary;
    if(bank.size() != bankSize) {
        bankSize = bank.size();
        std::vector<ScaleType> merged = builtIn;
        names.clear();
        auto key = [](const std::string& text) {
            std::string out;
            for(char ch : text) if(std::isalnum(static_cast<unsigned char>(ch))) out += static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            return out;
        };
        for(const auto& item : bank) {
            std::vector<int> steps{0};
            bool whole = true;
            for(float v : item.values) { whole = whole && std::abs(v - std::round(v)) < 1e-4f; steps.push_back(((static_cast<int>(std::lround(v)) % 12) + 12) % 12); }
            std::sort(steps.begin(), steps.end());
            steps.erase(std::unique(steps.begin(), steps.end()), steps.end());
            if(!whole || steps.size() < 2 || item.name.empty()) continue;
            const std::string k = key(item.name);
            bool known = false;
            for(const auto& type : merged) {
                known = known || key(type.name) == k;
                for(const char* alias : type.aliases) known = known || k == alias;
            }
            if(known) continue;
            names.push_back(item.name);
            merged.push_back({names.back().c_str(), steps, {}});
        }
        all = std::move(merged);
    }
    return all;
}

// A word as the scale lookup reads it: lower case, letters and digits only.
inline std::string scaleKey(const std::string& text) {
    std::string out;
    for(char ch : text) if(std::isalnum(static_cast<unsigned char>(ch))) out += static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return out;
}
inline const ScaleType* findScale(const std::string& name) {
    const std::string key = scaleKey(name);
    if(key.empty()) return nullptr;
    for(const auto& type : scaleTypes()) {
        if(scaleKey(type.name) == key) return &type;
        for(const char* alias : type.aliases) if(key == alias) return &type;
    }
    return nullptr;
}
// Its steps above the root, sorted, 0 first.
inline std::vector<int> scaleSteps(const ChordData& c) {
    std::vector<int> steps{0};
    for(int v : c.intervals) steps.push_back(harmonybox::pc(v));
    std::sort(steps.begin(), steps.end());
    steps.erase(std::unique(steps.begin(), steps.end()), steps.end());
    return steps;
}
// Its name ("dorian"), or its steps ("[0 2 4 7 9]") when it is none of the list.
inline std::string scaleName(const std::vector<int>& steps) {
    for(const auto& type : scaleTypes()) if(type.steps == steps) return type.name;
    std::string out = "[";
    for(size_t i = 0; i < steps.size(); ++i) out += (i ? " " : "") + std::to_string(steps[i]);
    return out + "]";
}
inline ChordData fromScale(int root, const std::vector<int>& steps, double beat, double length) {
    ChordData c;
    c.beat = beat;
    c.length = length;
    c.root = harmonybox::pc(root);
    c.scale = true;
    c.intervals = steps;
    c.intervals = scaleSteps(c);
    c.quality = scaleName(c.intervals);
    return c;
}

// ---- Scale stacks: a chord built by stacking steps of the key's scale ----

// A stack on `root` in `key`: `size` notes, each `step` scale steps above the
// last, as semitones above the root (0 first, rising: they may pass 11).
// 4 by 3 is the fourths chord of that degree, 5 by 2 its ninth chord in
// thirds. A root off the scale counts from the step under it.
inline std::vector<int> stackIntervals(const harmonybox::Key& key, int root, int size, int step) {
    const auto& rel = harmonybox::modeScale(key.mode);
    const int within = harmonybox::pc(root - key.tonic);
    int degree = 0;
    for(int i = 0; i < 7; ++i) if(rel[i] <= within) degree = i;
    size = std::clamp(size, 2, 7);
    step = std::clamp(step, 1, 6);
    std::vector<int> out;
    for(int k = 0; k < size; ++k) {
        const int d = degree + k * step;
        out.push_back(12 * (d / 7) + rel[d % 7] - rel[degree]);
    }
    return out;
}
// Intervals as the steps a place counts: within the octave, sorted, 0 first.
inline std::vector<int> foldedSteps(const std::vector<int>& intervals) {
    std::vector<int> steps{0};
    for(int v : intervals) steps.push_back(harmonybox::pc(v));
    std::sort(steps.begin(), steps.end());
    steps.erase(std::unique(steps.begin(), steps.end()), steps.end());
    return steps;
}
// The stack as a region: its notes are its intervals (what reads a chord's
// tones needs nothing else), its quality the chord's name when it has one.
inline ChordData fromStack(const harmonybox::Key& key, int root, int size, int step, double beat, double length, int bass = -1) {
    ChordData c;
    c.beat = beat;
    c.length = length;
    c.root = harmonybox::pc(root);
    c.bass = bass < 0 || harmonybox::pc(bass) == c.root ? -1 : harmonybox::pc(bass);
    c.stackSize = std::clamp(size, 2, 7);
    c.stackStep = std::clamp(step, 1, 6);
    c.intervals = stackIntervals(key, c.root, c.stackSize, c.stackStep);
    c.quality = harmonybox::fromIntervals(c.root, c.intervals).quality;
    return c;
}
// How a stack is written after its root: "stack4x3".
inline std::string stackSuffix(const ChordData& c) { return ":stack" + std::to_string(c.stackSize) + "x" + std::to_string(c.stackStep); }

// A region as a chord: itself, or a scale's 1-3-5(-7) (its steps 1, 3, 5
// and 7, or 1, 3, 5 for a scale of fewer than seven).
inline harmonybox::Chord toChord(const ChordData& c) {
    harmonybox::Chord chord;
    chord.root = harmonybox::pc(c.root);
    chord.bass = c.bass < 0 ? -1 : harmonybox::pc(c.bass);
    if(c.scale) {
        const auto steps = scaleSteps(c);
        chord.iv.clear();
        // Its third, fifth (and, of seven notes or more, seventh) by interval:
        // a pentatonic's are not its 3rd and 5th steps (minor pentatonic is
        // Cm, not Csus4). A scale with no third: by step instead.
        auto has = [&](int v) { return std::find(steps.begin(), steps.end(), v) != steps.end(); };
        auto first = [&](std::initializer_list<int> options) { for(int v : options) if(has(v)) return v; return -1; };
        const int third = first({4, 3}), fifth = first({7, 6, 8}), seventh = steps.size() >= 7 ? first({10, 11, 9}) : -1;
        if(third >= 0 && fifth >= 0) {
            chord.iv = {0, third, fifth};
            if(seventh >= 0) chord.iv.push_back(seventh);
        } else {
            const std::vector<size_t> picks = steps.size() >= 7 ? std::vector<size_t>{0, 2, 4, 6} : std::vector<size_t>{0, 2, 4};
            for(size_t i : picks) if(i < steps.size()) chord.iv.push_back(steps[i]);
        }
        std::vector<int> pcs;
        for(int v : chord.iv) pcs.push_back(chord.root + v);
        // Its symbol, when the stack is a chord the theory names on that root.
        const auto named = harmonybox::fromPcs(pcs, chord.root);
        chord.quality = named.root == chord.root && named.bass < 0 ? named.quality : std::string();
        return chord;
    }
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

inline std::string symbol(const ChordData& c, const harmonybox::Key& key) {
    if(c.isMarkov()) return "Markov";
    if(c.scale) return harmonybox::pcName(harmonybox::pc(c.root), key.flats()) + " " + scaleName(scaleSteps(c));
    if(c.isStack())   // (as it is typed: "C:stack4x3", "E:stack4x3/C")
        return harmonybox::pcName(harmonybox::pc(c.root), key.flats()) + stackSuffix(c) +
               (c.bass >= 0 && harmonybox::pc(c.bass) != harmonybox::pc(c.root) ? "/" + harmonybox::pcName(harmonybox::pc(c.bass), key.flats()) : std::string());
    return toChord(c).name(key.flats());
}
inline std::string roman(const ChordData& c, const harmonybox::Key& key) {
    if(c.isMarkov()) return std::to_string(c.markov.front().states.size()) + " steps";
    if(c.isStack()) {   // (the degree's numeral, and the stack: "III 4x3")
        harmonybox::Chord degree;
        degree.root = harmonybox::pc(c.root);
        return harmonybox::roman(degree, key) + " " + std::to_string(c.stackSize) + "x" + std::to_string(c.stackStep);
    }
    return harmonybox::roman(toChord(c), key);
}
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

// A scale: a root (a note name, or a numeral in `key`) and a scale's name
// or its steps, joined by ':' or '_' or nothing ("Cdorian", "D:whole-tone",
// "ii:dorian", "Eb[0 2 4 7 9]"). False when it is not one.
inline bool parseScale(const std::string& tokenIn, const harmonybox::Key& key, int& root, std::vector<int>& steps) {
    std::string token = tokenIn;
    if(token.empty()) return false;
    size_t p = 0;
    const char first = static_cast<char>(std::toupper(static_cast<unsigned char>(token[0])));
    // ("bVII:mixolydian" is a flat numeral, not the note B.)
    const bool flatNumeral = (token[0] == 'b' || token[0] == '#') && token.size() > 1 &&
                             (std::tolower(static_cast<unsigned char>(token[1])) == 'i' || std::tolower(static_cast<unsigned char>(token[1])) == 'v');
    if(first >= 'A' && first <= 'G' && !flatNumeral) {
        static const int naturals[7] = {9, 11, 0, 2, 4, 5, 7};   // A..G
        root = naturals[first - 'A'];
        p = 1;
        while(p < token.size() && (token[p] == '#' || token[p] == 'b')) { root += token[p] == '#' ? 1 : -1; ++p; }
    } else {
        // A numeral: the longest that reads (its quality is the scale's).
        int accidental = 0;
        while(p < token.size() && (token[p] == 'b' || token[p] == '#')) { accidental += token[p] == 'b' ? -1 : 1; ++p; }
        static const char* numerals[7] = {"vii", "iii", "vi", "iv", "ii", "v", "i"};
        static const int degrees[7] = {6, 2, 5, 3, 1, 4, 0};
        std::string lower = scaleKey(token.substr(p));
        int degree = -1;
        for(int i = 0; i < 7; ++i) {
            const std::string n = numerals[i];
            if(lower.compare(0, n.size(), n) == 0) { degree = degrees[i]; p += n.size(); break; }
        }
        if(degree < 0) return false;
        root = key.tonic + harmonybox::modeScale(key.mode)[degree] + accidental;
    }
    root = harmonybox::pc(root);
    std::string rest = token.substr(p);
    while(!rest.empty() && (rest.front() == ':' || rest.front() == '_' || rest.front() == ' ')) rest.erase(rest.begin());
    if(rest.empty()) return false;
    if(rest.front() == '[') {
        // Its own steps, in semitones above the root.
        steps = {0};
        std::string number;
        for(char ch : rest.substr(1)) {
            if(std::isdigit(static_cast<unsigned char>(ch))) { number += ch; continue; }
            if(!number.empty()) { steps.push_back(harmonybox::pc(std::stoi(number))); number.clear(); }
            if(ch == ']') break;
        }
        std::sort(steps.begin(), steps.end());
        steps.erase(std::unique(steps.begin(), steps.end()), steps.end());
        return steps.size() >= 2;
    }
    const auto* type = findScale(rest);
    if(type == nullptr) return false;
    steps = type->steps;
    return true;
}

// A scale stack: a root (a note name, or a numeral in `key`), "stack", its
// size and step ("I:stack4x3": four notes in fourths on the first degree;
// "D:stack5x2"), and maybe a bass after a slash, a note or a numeral
// ("iii:stack4x3/I": over the tonic). False when it is not one.
inline bool parseStack(const std::string& token, const harmonybox::Key& key, double beat, double length, ChordData& out) {
    std::string lower;
    for(char ch : token) lower += static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    const size_t at = lower.find("stack");
    if(at == std::string::npos || at == 0) return false;
    // (A root reads as a scale's root does: a note name or a numeral.)
    auto rootOf = [&](std::string text, int& root) {
        while(!text.empty() && (text.back() == ':' || text.back() == '_' || text.back() == ' ')) text.pop_back();
        std::vector<int> unused;
        return !text.empty() && parseScale(text + ":major", key, root, unused);
    };
    int root = 0, bass = -1, size = 0, step = 0;
    if(!rootOf(token.substr(0, at), root)) return false;
    size_t p = at + 5;
    while(p < lower.size() && lower[p] == ' ') ++p;
    while(p < lower.size() && std::isdigit(static_cast<unsigned char>(lower[p]))) size = std::min(99, size * 10 + (lower[p++] - '0'));
    if(p >= lower.size() || lower[p] != 'x') return false;
    ++p;
    const size_t digits = p;
    while(p < lower.size() && std::isdigit(static_cast<unsigned char>(lower[p]))) step = std::min(99, step * 10 + (lower[p++] - '0'));
    if(p == digits || size < 2 || size > 7 || step < 1 || step > 6) return false;
    if(p < lower.size()) {
        if(lower[p] != '/' || !rootOf(token.substr(p + 1), bass)) return false;
    }
    out = fromStack(key, root, size, step, beat, length, bass);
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

// A region as typed: a scale, else a chord. False when neither.
inline bool parseRegion(const std::string& token, const harmonybox::Key& key, double beat, double length, ChordData& out) {
    int root = 0;
    std::vector<int> steps;
    if(parseStack(token, key, beat, length, out)) return true;
    if(parseScale(token, key, root, steps)) { out = fromScale(root, steps, beat, length); return true; }
    harmonybox::Chord chord;
    if(!parseToken(token, key, chord)) return false;
    out = fromChord(chord, beat, length);
    return true;
}

// Chords typed as text, from `start`: bars split by '|' (each bar's chords
// share it equally); without any '|', one chord a bar. Unread words are
// left out; `unread` counts them.
inline std::vector<ChordData> typeChords(const Data& h, const std::string& text, double start, double beatsPerBar,
                                         int* unread = nullptr, std::vector<std::string>* unreadWords = nullptr) {
    auto words = [](const std::string& part) {
        std::vector<std::string> out;
        std::string word;
        int bracket = 0;   // (a scale's own steps, "[0 2 4 7 9]", stay one word)
        for(char ch : part) {
            if(ch == '[') ++bracket;
            if(ch == ']') bracket = std::max(0, bracket - 1);
            if(bracket == 0 && ch != ']' && (std::isspace(static_cast<unsigned char>(ch)) || ch == ',')) {
                if(!word.empty()) out.push_back(word);
                word.clear();
            } else word += ch;
        }
        if(!word.empty()) out.push_back(word);
        // A root and a scale's name written apart ("C dorian", "D whole tone"):
        // one word.
        std::vector<std::string> joined;
        for(size_t i = 0; i < out.size(); ++i) {
            std::string word = out[i];
            for(size_t take = std::min<size_t>(3, out.size() - i - 1); take >= 1; --take) {
                std::string name;
                for(size_t j = 1; j <= take; ++j) name += out[i + j];
                if(findScale(name) != nullptr || (take == 1 && !out[i + 1].empty() && out[i + 1].front() == '[')) {
                    word += ":" + name;
                    i += take;
                    break;
                }
            }
            joined.push_back(word);
        }
        return joined;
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
            ChordData region;
            if(parseRegion(token, keyAt(h, at), at, each, region)) out.push_back(region);
            else {
                if(unread != nullptr) ++*unread;
                if(unreadWords != nullptr) unreadWords->push_back(token);
            }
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

// A group of chords (a multi-selection) dragged together. `originals` are
// their places when the drag began, sorted by beat and not overlapping.

// Moved by `delta` beats (already on the grid), the first never before 0:
// one shift for all, so their spacing holds.
inline std::vector<ChordData> movedChords(const std::vector<ChordData>& originals, double delta) {
    if(originals.empty()) return {};
    double first = originals.front().beat;
    for(const auto& c : originals) first = std::min(first, c.beat);
    delta = std::max(delta, -first);
    auto out = originals;
    for(auto& c : out) c.beat += delta;
    return out;
}

// Stretched so one outer edge lands on `edge` (already on the grid) while
// the other stays: every beat and length scaled by one factor around it
// (proportional, so chords between the edges may fall between grid lines).
// fromEnd: the left edge was dragged (the group's end stays). Each chord
// keeps at least `minimum` beats (or its own length, when shorter) and the
// group starts no earlier than 0.
inline std::vector<ChordData> stretchedChords(const std::vector<ChordData>& originals, bool fromEnd, double edge, double minimum) {
    if(originals.empty()) return {};
    double start = originals.front().beat, end = originals.front().beat + originals.front().length;
    for(const auto& c : originals) { start = std::min(start, c.beat); end = std::max(end, c.beat + c.length); }
    const double span = end - start;
    if(span <= 1e-9) return originals;
    double factor = fromEnd ? (end - edge) / span : (edge - start) / span;
    // The shortest keeps its minimum; the start stays at or after 0.
    double floor = 0.0;
    for(const auto& c : originals) floor = std::max(floor, std::min(c.length, minimum) / std::max(1e-9, c.length));
    factor = std::max(factor, floor);
    if(fromEnd) factor = std::min(factor, end / span);
    const double anchor = fromEnd ? end : start;
    auto out = originals;
    for(auto& c : out) {
        c.beat = std::max(0.0, anchor + (c.beat - anchor) * factor);
        c.length *= factor;
    }
    return out;
}

// Puts a dragged group in its new place: all of them taken out first (by
// index, so they don't trim one another on the way), then each written over
// what it covers of the rest.
inline void placeChords(Data& h, std::vector<int> indices, const std::vector<ChordData>& placed) {
    std::sort(indices.begin(), indices.end());
    indices.erase(std::unique(indices.begin(), indices.end()), indices.end());
    for(auto it = indices.rbegin(); it != indices.rend(); ++it)
        if(*it >= 0 && *it < static_cast<int>(h.chords.size())) h.chords.erase(h.chords.begin() + *it);
    auto sorted = placed;
    std::sort(sorted.begin(), sorted.end(), [](const auto& x, const auto& y) { return x.beat < y.beat; });
    for(const auto& c : sorted) putChord(h, c);
}

// A key from `beat` on (the one already there replaced).
inline void putKey(Data& h, double beat, int tonic, int mode) {
    // (the scale of its notes stays: the one of the key that was there, or sounding there)
    std::vector<int> scale;
    if(const auto* own = keyScaleAt(h, beat)) scale = *own;
    h.keys.erase(std::remove_if(h.keys.begin(), h.keys.end(), [&](const auto& k) { return std::abs(k.beat - beat) < 1e-6; }), h.keys.end());
    h.keys.push_back({beat, harmonybox::pc(tonic), std::clamp(mode, 0, harmonybox::NUM_MODES - 1), scale});
    std::sort(h.keys.begin(), h.keys.end(), [](const auto& x, const auto& y) { return x.beat < y.beat; });
}

// The scale the key at `beat` reads its notes in (empty: its mode's), written on the key that starts there
// (made there when none does).
inline void putKeyScale(Data& h, double beat, const std::vector<int>& steps) {
    const auto key = keyAt(h, beat);
    putKey(h, beat, key.tonic, key.mode);
    for(auto& k : h.keys) if(std::abs(k.beat - beat) < 1e-6) k.scale = steps;
}

// The key that starts at `beat` (or the one sounding there, begun at `beat`)
// takes another tonic and its chords go with it: every region that starts
// from `beat` up to the next key moves by the same interval, so the numerals
// stay and the song is heard in the new key. The mode stays. putKey alone
// renames the key under chords that stay where they are.
inline void moveKey(Data& h, double beat, int tonic) {
    const auto was = keyAt(h, beat);
    const int delta = harmonybox::pc(tonic - was.tonic);
    double until = 1e300;
    for(const auto& k : h.keys) if(k.beat > beat + 1e-6) { until = k.beat; break; }
    if(delta != 0)
        for(auto& c : h.chords) {
            if(c.beat < beat - 1e-6 || c.beat >= until - 1e-6) continue;
            c.root = harmonybox::pc(c.root + delta);
            if(c.bass >= 0) c.bass = harmonybox::pc(c.bass + delta);
        }
    putKey(h, beat, tonic, was.mode);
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
    if(chord->scale && follow == 1) {   // a scale region: itself
        for(int v : scaleSteps(*chord)) degrees.push_back(static_cast<float>(v));
        return;
    }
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
        if(chord->scale) for(int v : scaleSteps(*chord)) scale |= static_cast<uint16_t>(1u << harmonybox::pc(c.root + v));
        else for(float d : harmonybox::chordScale(c, key)) scale |= static_cast<uint16_t>(1u << harmonybox::pc(c.root + static_cast<int>(d)));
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
    std::vector<Substitute> out;
    if(data.scale) return out;   // (a scale has none)
    const auto c = toChord(data);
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

// ---- The chord map: the chords near one, to find a progression by ear ----
// Around a centre chord, in a key, three rings:
//  1. the key's own chords (its function: tonic, subdominant, dominant);
//  2. its colours: secondary dominants, chords borrowed from the parallel
//     mode, the Neapolitan, and the centre's substitutes;
//  3. moves from the centre: the Neo-Riemannian P, L, R (one note moves)
//     and its chromatic mediants (a third away, common-tone or none).
// No chord twice, and never the centre itself. `likely`: 0..1, how well it
// follows the centre (a dominant's resolution, the common progressions'
// steps, the functional pull tonic → subdominant → dominant → tonic).
struct MapChord {
    harmonybox::Chord chord;
    int ring = 1;
    std::string relation;
    float likely = 0.0f;
};
// A chord's function in a key: 0 tonic, 1 subdominant, 2 dominant; -1 a
// root outside the key's scale.
inline int functionIn(const harmonybox::Chord& c, const harmonybox::Key& key) {
    const auto& steps = harmonybox::modeScale(key.mode);
    for(int d = 0; d < 7; ++d)
        if(harmonybox::pc(key.tonic + steps[d]) == harmonybox::pc(c.root)) return (d == 0 || d == 2 || d == 5) ? 0 : (d == 1 || d == 3) ? 1 : 2;
    return -1;
}
// How well each candidate follows `centre` (0..1): half the functional
// pull (tonic → subdominant → dominant → tonic), half how often the common
// progressions (progressions()) take that step; a dominant going down a
// fifth is the strongest, its tritone resolution (down a semitone) next.
inline std::vector<float> likelyAfter(const harmonybox::Chord& centre, const std::vector<harmonybox::Chord>& candidates, const harmonybox::Key& key) {
    using harmonybox::pc;
    auto kind = [](const harmonybox::Chord& c) { return c.isDiminished() ? 2 : c.isMinor() ? 1 : 0; };
    auto alike = [&](const harmonybox::Chord& a, const harmonybox::Chord& b) { return pc(a.root) == pc(b.root) && kind(a) == kind(b); };
    // The common progressions' steps (round each loop) from a chord like the centre.
    std::vector<int> counts(candidates.size(), 0);
    int most = 0;
    for(const auto& [name, numerals] : progressions()) {
        std::vector<harmonybox::Chord> chords;
        std::istringstream words(numerals);
        for(std::string w; words >> w;) { harmonybox::Chord c; if(parseRoman(w, key, c)) chords.push_back(c); }
        for(size_t i = 0; i < chords.size(); ++i) {
            const auto& a = chords[i];
            const auto& b = chords[(i + 1) % chords.size()];
            if(!alike(a, centre) || alike(a, b)) continue;
            for(size_t m = 0; m < candidates.size(); ++m) if(alike(candidates[m], b)) most = std::max(most, ++counts[m]);
        }
    }
    static const float pull[3][3] = {{0.15f, 0.7f, 0.35f}, {0.15f, 0.15f, 0.7f}, {1.0f, 0.1f, 0.1f}};
    const int from = functionIn(centre, key);
    std::vector<float> out(candidates.size(), 0.0f);
    for(size_t m = 0; m < candidates.size(); ++m) {
        const auto& c = candidates[m];
        if(c.same(centre)) continue;
        const int to = functionIn(c, key);
        const float functional = from >= 0 && to >= 0 ? pull[from][to] : 0.2f;
        const float common = most > 0 ? static_cast<float>(counts[m]) / static_cast<float>(most) : 0.0f;
        float likely = 0.5f * functional + 0.5f * common;
        if(centre.isDominant()) {
            if(pc(c.root - centre.root) == 5) likely = std::max(likely, 1.0f);
            else if(pc(c.root - centre.root) == 11) likely = std::max(likely, 0.7f);
        }
        out[m] = std::clamp(likely, 0.0f, 1.0f);
    }
    return out;
}
inline std::vector<MapChord> chordMap(const harmonybox::Chord& centre, const harmonybox::Key& key, bool sevenths) {
    using harmonybox::pc;
    std::vector<MapChord> out;
    auto add = [&](const harmonybox::Chord& c, int ring, const std::string& relation) {
        if(c.same(centre)) return;
        for(const auto& m : out) if(m.chord.same(c)) return;
        out.push_back({c, ring, relation, 0.0f});
    };
    auto make = [](int root, const std::string& quality) { return harmonybox::makeChord(pc(root), quality); };
    // 1. The key's chords.
    static const char* const functionNames[3] = {"Tonic function", "Subdominant function", "Dominant function"};
    const auto diatonic = diatonicChords(key, sevenths);
    for(const auto& c : diatonic) add(c, 1, functionNames[std::max(0, functionIn(c, key))]);
    // 2. Colours. A secondary dominant (V7) of each of the key's chords but
    // the tonic (whose dominant is the key's own) and a diminished one.
    for(size_t d = 1; d < diatonic.size(); ++d) {
        if(diatonic[d].isDiminished()) continue;
        add(make(diatonic[d].root + 7, "7"), 2, "Secondary dominant: V7 of " + harmonybox::roman(diatonic[d], key));
    }
    // Borrowed: the parallel mode's chords (major ↔ natural minor) the key has not.
    harmonybox::Key parallel = key;
    parallel.mode = harmonybox::minorMode(key.mode) ? harmonybox::MODE_MAJOR : harmonybox::MODE_MINOR;
    for(const auto& c : diatonicChords(parallel, sevenths))
        if(std::none_of(diatonic.begin(), diatonic.end(), [&](const auto& k) { return k.same(c); }))
            add(c, 2, std::string("Borrowed from ") + (parallel.mode == harmonybox::MODE_MAJOR ? "major" : "minor"));
    add(make(key.tonic + 1, sevenths ? "maj7" : ""), 2, "Neapolitan (bII)");
    if(centre.isDominant()) add(make(centre.root + 6, "7"), 2, "Tritone substitute");
    // 3. Moves from the centre, on its triad (a seventh's 1-3-5).
    const bool major = centre.has(4) && centre.has(7), minor = centre.has(3) && centre.has(7) && !centre.has(4);
    if(major || minor) {
        const std::string majorQ = sevenths ? "maj7" : "", minorQ = sevenths ? "m7" : "m";
        const int r = centre.root;
        if(major) {
            add(make(r, minorQ), 3, "P: parallel minor (the third falls)");
            add(make(r + 9, minorQ), 3, "R: relative minor (the fifth rises)");
            add(make(r + 4, minorQ), 3, "L: leading-tone exchange (the root falls)");
        } else {
            add(make(r, majorQ), 3, "P: parallel major (the third rises)");
            add(make(r + 3, majorQ), 3, "R: relative major (the root falls)");
            add(make(r + 8, majorQ), 3, "L: leading-tone exchange (the fifth rises)");
        }
        const std::string q = major ? majorQ : minorQ;
        add(make(r + 4, q), 3, "Chromatic mediant: a major third up");
        add(make(r + 8, q), 3, "Chromatic mediant: a major third down");
        add(make(r + 3, q), 3, "Chromatic mediant: a minor third up");
        add(make(r + 9, q), 3, "Chromatic mediant: a minor third down");
    }
    std::vector<harmonybox::Chord> candidates;
    for(const auto& m : out) candidates.push_back(m.chord);
    const auto likely = likelyAfter(centre, candidates, key);
    for(size_t m = 0; m < out.size(); ++m) out[m].likely = likely[m];
    return out;
}

// ---- The chord map's other tabs ----

// The Tonnetz: pitch classes on a triangular lattice, fifths to the right,
// major thirds up and to the right (so minor thirds up and to the left).
// Node (i, j) is origin + 7i + 4j. Each up-triangle (i, j), (i+1, j),
// (i, j+1) is the major triad on node (i, j); each down-triangle (i+1, j),
// (i, j+1), (i+1, j+1) the minor triad on node (i, j+1). Neighbouring
// triangles share two notes: P, L and R are its three edges.
inline int tonnetzNote(int origin, int i, int j) { return harmonybox::pc(origin + 7 * i + 4 * j); }
inline harmonybox::Chord tonnetzTriad(int origin, int i, int j, bool up) {
    return up ? harmonybox::makeChord(tonnetzNote(origin, i, j), "") : harmonybox::makeChord(tonnetzNote(origin, i, j + 1), "m");
}
// The origin that puts a chord's triad (a seventh's 1-3-5) on triangle
// (0, 0): up for a major one, down for a minor one. False: neither.
inline bool tonnetzOrigin(const harmonybox::Chord& c, int& origin, bool& up) {
    const bool major = c.has(4) && c.has(7), minor = c.has(3) && c.has(7) && !c.has(4);
    if(!major && !minor) return false;
    up = major;
    origin = harmonybox::pc(major ? c.root : c.root - 4);
    return true;
}

// The function grid: the chords a key can use, in columns by function (0
// tonic, 1 subdominant, 2 dominant) and rows by where they come from (0 the
// key, 1 borrowed from the parallel mode, 2 secondary dominants and
// substitutes). No chord twice.
struct GridChord { harmonybox::Chord chord; int column = 0, row = 0; std::string label; };
inline std::vector<GridChord> functionGrid(const harmonybox::Key& key, bool sevenths) {
    using harmonybox::pc;
    std::vector<GridChord> out;
    auto add = [&](const harmonybox::Chord& c, int column, int row, const std::string& label) {
        for(const auto& g : out) if(g.chord.same(c)) return;
        out.push_back({c, column, row, label});
    };
    auto columnOfDegree = [](int d) { return (d == 0 || d == 2 || d == 5) ? 0 : (d == 1 || d == 3) ? 1 : 2; };
    const auto diatonic = diatonicChords(key, sevenths);
    for(int d = 0; d < static_cast<int>(diatonic.size()); ++d) add(diatonic[d], columnOfDegree(d), 0, harmonybox::roman(diatonic[d], key));
    harmonybox::Key parallel = key;
    parallel.mode = harmonybox::minorMode(key.mode) ? harmonybox::MODE_MAJOR : harmonybox::MODE_MINOR;
    const auto borrowed = diatonicChords(parallel, sevenths);
    for(int d = 0; d < static_cast<int>(borrowed.size()); ++d)
        if(std::none_of(diatonic.begin(), diatonic.end(), [&](const auto& k) { return k.same(borrowed[d]); }))
            add(borrowed[d], columnOfDegree(d), 1, harmonybox::roman(borrowed[d], key));
    auto make = [](int root, const std::string& quality) { return harmonybox::makeChord(pc(root), quality); };
    // A secondary dominant is named by the degree it leads to (V7/V, V7/ii),
    // whatever sevenths the grid shows.
    const auto triads = sevenths ? diatonicChords(key, false) : diatonic;
    for(size_t d = 1; d < diatonic.size(); ++d)
        if(!diatonic[d].isDiminished()) add(make(diatonic[d].root + 7, "7"), 2, 2, "V7/" + harmonybox::roman(triads[d], key));
    add(make(key.tonic + 1, "7"), 2, 2, "subV7");
    add(make(key.tonic + 11, "dim7"), 2, 2, "vii°7");
    add(make(key.tonic + 1, sevenths ? "maj7" : ""), 1, 2, "N (bII)");
    add(make(key.tonic + 5, sevenths ? "m7" : "m"), 1, 2, "iv");
    add(make(key.tonic, sevenths ? "maj7" : "6"), 0, 2, harmonybox::minorMode(key.mode) ? "I (Picardy)" : "I6");
    return out;
}

// Bartók's axis system (Lendvai): the circle of fifths split into three
// interleaved axes, each a function: tonic (I, bIII, #IV, VI), dominant (V,
// bVII, bII, III) and subdominant (IV, II, bVI, VII).
// On each axis the principal branch is a pole and its counterpole a
// tritone away (C and F#), the secondary branch the two a minor third off
// (A and Eb); chords on one axis stand in for each other.
// axis: 0 tonic, 1 subdominant, 2 dominant (as functionIn); branch: 0
// principal, 1 secondary; pole: the root itself on the principal branch
// (C for the tonic axis), false its counterpole or a secondary root.
struct AxisPlace { int axis = 0, branch = 0; bool pole = false; };
inline AxisPlace axisOf(int root, const harmonybox::Key& key) {
    const int fifths = harmonybox::pc((root - key.tonic) * 7);   // steps round the circle of fifths from the tonic
    AxisPlace place;
    // Positions 0, 3, 6, 9 tonic; 1, 4, 7, 10 dominant; 2, 5, 8, 11 subdominant
    // (F is 11, a fifth below: so the subdominant's pole is 11, not 2).
    const int r = fifths % 3;
    place.axis = r == 0 ? 0 : r == 1 ? 2 : 1;
    const int pole = place.axis == 0 ? 0 : place.axis == 2 ? 1 : 11;
    const int from = harmonybox::pc(fifths - pole);   // 0, 3, 6 or 9 steps from the pole
    place.branch = from == 0 || from == 6 ? 0 : 1;
    place.pole = from == 0;
    return place;
}
inline std::string axisLabel(const AxisPlace& place) {
    static const char* const axes[3] = {"Tonic axis", "Subdominant axis", "Dominant axis"};
    return std::string(axes[std::clamp(place.axis, 0, 2)]) + (place.branch == 0 ? (place.pole ? ", its pole" : ", its counterpole (a tritone from the pole)")
                                                                               : ", the secondary branch (a minor third from the pole)");
}
// The wheel: a major and a minor chord on each of the 12 roots (with
// sevenths: a dominant seventh on the dominant axis, maj7 on the others;
// m7), in circle-of-fifths order from the tonic.
struct AxisChord { harmonybox::Chord chord; AxisPlace place; int step = 0; bool minor = false; };
inline std::vector<AxisChord> axisWheel(const harmonybox::Key& key, bool sevenths) {
    std::vector<AxisChord> out;
    for(int step = 0; step < 12; ++step) {
        const int root = harmonybox::pc(key.tonic + 7 * step);
        const auto place = axisOf(root, key);
        out.push_back({harmonybox::makeChord(root, sevenths ? (place.axis == 2 ? "7" : "maj7") : ""), place, step, false});
        out.push_back({harmonybox::makeChord(root, sevenths ? "m7" : "m"), place, step, true});
    }
    return out;
}

// Modal interchange: the chord on each degree (0..6) of each mode
// (harmonybox::Mode order) on the same tonic. Row [mode][degree].
inline std::vector<std::vector<harmonybox::Chord>> modalInterchange(int tonic, bool sevenths) {
    std::vector<std::vector<harmonybox::Chord>> rows;
    for(int mode = 0; mode < harmonybox::NUM_MODES; ++mode) {
        harmonybox::Key key;
        key.tonic = harmonybox::pc(tonic);
        key.mode = mode;
        rows.push_back(diatonicChords(key, sevenths));
    }
    return rows;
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

// Progressions saved elsewhere, to write on the Harmony track (the row's
// Load menu): ChordBox's snapshots, banks and presets, which the audio addon
// (ofxOceanodeSuperCollider) lists; empty: none here. An item's length is in
// beats (0: one bar). load() fills the chords and the key they are in, and
// `note` says what did not come along (empty: all of it); false: unreadable.
struct ProgressionItem { harmonybox::Chord chord; double beats = 0.0; };
struct ProgressionSource {
    std::string group, name;   // its submenu ("ChordBox snapshots") and its entry
    std::function<bool(std::vector<ProgressionItem>& items, harmonybox::Key& key, std::string& note)> load;
};
inline std::function<std::vector<ProgressionSource>()>& progressionSources() {
    static std::function<std::vector<ProgressionSource>()> slot;
    return slot;
}
// `items` one after another from `start`, over what was there. `key` goes in
// at `start` when it is not the key there (with `forceKey`; without, only
// when the track has no key), and the song's key comes back after them.
// The written chords' start beats.
inline std::vector<double> writeProgression(Data& h, const std::vector<ProgressionItem>& items, const harmonybox::Key& key,
                                            double start, double bar, bool forceKey) {
    std::vector<double> written;
    if(items.empty()) return written;
    bar = std::max(1e-6, bar);
    h.shown = true;
    double end = start;
    for(const auto& item : items) end += item.beats > 1e-6 ? item.beats : bar;
    const auto there = keyAt(h, start);
    const auto afterwards = keyAt(h, end);   // the key after them, as it was
    const bool hadKeys = !h.keys.empty();
    if(!hadKeys || (forceKey && (there.tonic != harmonybox::pc(key.tonic) || there.mode != key.mode))) {
        putKey(h, hadKeys ? start : 0.0, key.tonic, key.mode);
        // Only for these bars: the song's key comes back after them.
        const auto now = keyAt(h, end);
        if(hadKeys && (now.tonic != afterwards.tonic || now.mode != afterwards.mode)) putKey(h, end, afterwards.tonic, afterwards.mode);
    }
    double at = start;
    for(const auto& item : items) {
        const double length = item.beats > 1e-6 ? item.beats : bar;
        putChord(h, fromChord(item.chord, at, length));
        written.push_back(at);
        at += length;
    }
    return written;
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
// lines: from the chord's bass, a slash bass or else its root). With no chord there, the key's
// scale from its tonic.
inline std::vector<int> followSteps(const Data& h, double beat, int as, int& root) {
    std::vector<int> steps;
    const auto key = keyAt(h, beat);
    const auto* chord = chordAt(h, beat);
    if(as == 2) {
        // (From the chord's bass: a slash bass, or the tone an inversion puts
        // there, else its root. A pedal under Db/C stays a C when the chord
        // above it changes.)
        root = chord == nullptr ? key.tonic
             : harmonybox::pc(chord->bass >= 0 && !chord->scale ? chord->bass : chord->root);
        for(int s = 0; s < 12; ++s) steps.push_back(s);
        return steps;
    }
    // (A key with a scale of its own for its notes: that scale, between chords and under them. A region that
    // is itself a scale still says its own; the chord's tones stay the chord's.)
    if(const auto* own = keyScaleAt(h, beat); own != nullptr && (chord == nullptr || (as == 1 && !chord->scale))) {
        root = key.tonic;
        return *own;
    }
    if(chord == nullptr) {
        root = key.tonic;
        for(int v : harmonybox::modeScale(key.mode)) steps.push_back(v);
        return steps;
    }
    const auto c = toChord(*chord);
    root = c.root;
    if(as == 1 && chord->scale) steps = scaleSteps(*chord);
    else if(as == 1) for(float d : harmonybox::chordScale(c, key)) steps.push_back(static_cast<int>(d));
    else for(int p : c.pcs()) steps.push_back(harmonybox::pc(p - c.root));
    std::sort(steps.begin(), steps.end());
    steps.erase(std::unique(steps.begin(), steps.end()), steps.end());
    if(steps.empty() || steps.front() != 0) steps.insert(steps.begin(), 0);
    return steps;
}
// A chord's tones as places count them: root, third, fifth, seventh (a
// triad: three), each found whatever extensions the chord adds -- so a
// note's degree means the same function in every chord. (Sorted pitch
// classes would put a 9th under the third: a third written over Cm7 would
// land on the D of a Cm9.) No third: a sus fourth or second; no fifth: a
// flat or sharp one, else the fifth it implies; a sixth stands in for the
// seventh (m6, dim7). Extensions (9, 11, 13) are no place.
inline std::vector<int> chordSlots(const harmonybox::Chord& c) {
    auto find = [&](std::initializer_list<int> wanted) {
        for(int w : wanted) for(int v : c.iv) if(v == w) return w;   // as voiced, within the octave
        for(int w : wanted) for(int v : c.iv) if(harmonybox::pc(v) == w) return w;
        return -1;
    };
    std::vector<int> slots{0};
    int third = find({3, 4});
    if(third < 0) third = find({5, 2});
    if(third >= 0) slots.push_back(third);
    const int fifth = find({7, 6, 8});
    slots.push_back(fifth >= 0 ? fifth : 7);
    const int seventh = find({10, 11, 9});
    if(seventh >= 0) slots.push_back(seventh);
    std::sort(slots.begin(), slots.end());
    slots.erase(std::unique(slots.begin(), slots.end()), slots.end());
    return slots;
}
// The steps a following note's place counts (placeOf / pitchOf), from
// `root`: the chord's tones as slots (as 0; a scale stack's own notes), its
// scale (1), a lane's own stack on the chord's root (64 and up), or, for a
// bass line (2), the chord's scale counted from the chord's bass -- a written
// third stays a third whatever the chord's quality; what is between steps
// stays as the semitones above the step under it. With no chord, the key's
// scale from its tonic.
inline std::vector<int> placeSteps(const Data& h, double beat, int as, int& root) {
    const auto* chord = chordAt(h, beat);
    if(as >= 64) {
        // A lane's own stack (ofxOceanodeTimelineLane::followAs): on the chord's
        // root (the key's tonic between chords), along the key there.
        const auto key = keyAt(h, beat);
        root = chord == nullptr ? key.tonic : harmonybox::pc(chord->root);
        return foldedSteps(stackIntervals(key, root, (as - 64) / 8, (as - 64) % 8));
    }
    if(as == 1 || chord == nullptr) return followSteps(h, beat, 1, root);
    if(as == 0) {
        const auto c = toChord(*chord);
        root = c.root;
        // (A scale stack's tones are its notes: no third or fifth to look for.)
        return chord->isStack() ? foldedSteps(c.iv) : chordSlots(c);
    }
    int scaleRoot = 0;
    const auto scale = followSteps(h, beat, 1, scaleRoot);
    const int bass = harmonybox::pc(chord->bass >= 0 && !chord->scale ? chord->bass : chord->root);
    std::vector<int> steps{0};
    for(int st : scale) steps.push_back(harmonybox::pc(scaleRoot + st - bass));
    std::sort(steps.begin(), steps.end());
    steps.erase(std::unique(steps.begin(), steps.end()), steps.end());
    root = bass;
    return steps;
}
// `pitch` at `beat` as a place: the step at or under it, the octave (from
// the root's pitch class) and the semitones above that step.
inline void placeOf(const Data& h, double beat, int as, int pitch, int& degree, int& octave, int& offset) {
    int root = 0;
    const auto steps = placeSteps(h, beat, as, root);
    const int rel = pitch - root;
    octave = static_cast<int>(std::floor(rel / 12.0));
    const int within = rel - 12 * octave;
    degree = 0;
    for(size_t i = 0; i < steps.size(); ++i) if(steps[i] <= within) degree = static_cast<int>(i);
    offset = within - steps[degree];
}
// The pitch of a place at `beat` (a degree past the steps carries on into
// the next octave).
inline int pitchOfUnclamped(const Data& h, double beat, int as, int degree, int octave, int offset) {
    int root = 0;
    const auto steps = placeSteps(h, beat, as, root);
    const int n = static_cast<int>(steps.size());
    if(n == 0) return root + 12 * octave + offset;
    const int carry = degree >= 0 ? degree / n : -((-degree + n - 1) / n);
    const int d = degree - carry * n;
    return root + 12 * (octave + carry) + steps[d] + offset;
}
inline int pitchOf(const Data& h, double beat, int as, int degree, int octave, int offset) {
    return std::clamp(pitchOfUnclamped(h, beat, as, degree, octave, offset), 0, 127);
}
// The place's pitch in the octave nearest `near` (the pitch the note was
// written at): it stays within a tritone of it, not up to an octave up from a
// root that rose. A tritone goes down. `octave` takes the octave it lands in.
inline int pitchNear(const Data& h, double beat, int as, int degree, int& octave, int offset, int near) {
    const int raw = pitchOfUnclamped(h, beat, as, degree, octave, offset);
    int k = static_cast<int>(std::ceil((near - raw - 6) / 12.0));
    while(raw + 12 * k > 127) --k;
    while(raw + 12 * k < 0) ++k;
    octave += k;
    return std::clamp(raw + 12 * k, 0, 127);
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

// ---- Live: the harmony as it sounds (Shift, Negative, Transpose, Inversion) ----
// The chords stay as written; what follows the harmony (Global Pitch, Follow
// lanes, the Arp, the Harmony node, a roll's shading) reads sounding(). The
// copy has the same chords in the same order, at the same beats:
// sounding.chords[i] is how chords[i] sounds (its keys may start with one
// at 0, the transposed C major before the first).

// `pitch` moved `steps` degrees along the key's scale, as far above its
// degree as it was (a borrowed note stays borrowed); octaves carry.
inline int shiftAlongKey(const harmonybox::Key& key, int pitch, int steps) {
    const auto& rel = harmonybox::modeScale(key.mode);
    const int r = pitch - key.tonic;
    const int octave = static_cast<int>(std::floor(r / 12.0));
    const int within = r - 12 * octave;
    int degree = 0;
    for(int i = 0; i < 7; ++i) if(rel[i] <= within) degree = i;
    const int offset = within - rel[degree];
    const int moved = degree + steps;
    const int carry = moved >= 0 ? moved / 7 : -((-moved + 6) / 7);
    return key.tonic + 12 * (octave + carry) + rel[moved - carry * 7] + offset;
}
// A pitch class mirrored around the key's axis, between its tonic's minor
// and major third (Global Pitch's Negative): in C, C<->G, E<->Eb.
inline int negativeOf(const harmonybox::Key& key, int p) { return harmonybox::pc(2 * key.tonic + 7 - p); }
// The key mirrored: its tonic, the mode of the mirrored scale (major <->
// minor, dorian <-> mixolydian; the nearest mode when it is none).
inline harmonybox::Key negativeKey(const harmonybox::Key& key) {
    uint16_t mirrored = 0;
    for(int v : harmonybox::modeScale(key.mode)) mirrored |= static_cast<uint16_t>(1u << harmonybox::pc(7 - v));
    int best = key.mode, bestDistance = 99;
    for(int m = 0; m < harmonybox::NUM_MODES; ++m) {
        uint16_t mask = 0;
        for(int v : harmonybox::modeScale(m)) mask |= static_cast<uint16_t>(1u << v);
        const int distance = harmonybox::maskCount(static_cast<uint16_t>(mask ^ mirrored));
        if(distance < bestDistance) { best = m; bestDistance = distance; }
    }
    harmonybox::Key out = key;
    out.mode = best;
    return out;
}
// One chord or scale as it sounds, in `key` (the written key at its beat).
inline ChordData soundingChord(const ChordData& written, const harmonybox::Key& key, const Data& h) {
    ChordData out = written;
    const int shift = std::clamp(h.degreeShift, -14, 14);
    if(written.scale) {
        int root = harmonybox::pc(written.root);
        std::vector<int> tones;
        for(int s : scaleSteps(written)) tones.push_back(root + s);
        if(shift != 0) {
            for(auto& t : tones) t = shiftAlongKey(key, t, shift);
            root = shiftAlongKey(key, root, shift);
        }
        if(h.negative) {
            for(auto& t : tones) t = negativeOf(key, t);
            root = negativeOf(key, root + 7);   // (the tonic's mirror: C major's tonic stays C, as C minor)
        }
        root = harmonybox::pc(root + h.transpose);
        std::vector<int> steps;
        for(int t : tones) steps.push_back(harmonybox::pc(t + h.transpose - root));
        out.root = root;
        out.intervals = steps;
        out.intervals = scaleSteps(out);
        out.quality = scaleName(out.intervals);
        return out;
    }
    harmonybox::Chord chord = toChord(written);
    if(shift != 0 || h.negative) {
        int root = chord.root, bass = chord.bass;
        std::vector<int> tones;
        for(int v : chord.iv) tones.push_back(chord.root + v);
        if(shift != 0) {
            for(auto& t : tones) t = shiftAlongKey(key, t, shift);
            root = shiftAlongKey(key, root, shift);
            if(bass >= 0) bass = harmonybox::pc(shiftAlongKey(key, bass, shift));
        }
        if(h.negative) {
            // Its top tone's mirror is the new root (C -> Cm, G7 -> Dm7b5, Cmaj7 -> Abmaj7).
            const int top = tones.empty() ? root : *std::max_element(tones.begin(), tones.end());
            std::vector<int> pcs;
            for(int t : tones) pcs.push_back(negativeOf(key, t));
            const int newRoot = negativeOf(key, top);
            chord = harmonybox::fromPcs(pcs, newRoot);
            if(bass >= 0 && negativeOf(key, bass) != chord.root) chord.bass = negativeOf(key, bass);
        } else {
            std::vector<int> iv;
            for(int t : tones) { int v = t - root; while(v < 0) v += 12; if(v != 0) iv.push_back(v); }
            chord = harmonybox::fromIntervals(root, iv, bass);
        }
    }
    chord.root = harmonybox::pc(chord.root + h.transpose);
    if(chord.bass >= 0) chord.bass = harmonybox::pc(chord.bass + h.transpose);
    // Inversion: a chord tone as its bass (a written slash bass stays).
    if(h.inversion > 0 && written.bass < 0 && !chord.iv.empty()) {
        std::vector<int> pcs;
        for(int v : chord.iv) {
            const int p = harmonybox::pc(chord.root + v);
            if(std::find(pcs.begin(), pcs.end(), p) == pcs.end()) pcs.push_back(p);
        }
        const int n = h.inversion % static_cast<int>(pcs.size());
        if(n > 0) chord.bass = pcs[n];
    }
    out.root = chord.root;
    out.bass = chord.bass;
    out.intervals = chord.iv;
    out.quality = chord.quality;
    return out;
}
// ---- Another mode on the same tonic ----

// `pitch` as the same degree of `key` in another mode, as far above its
// degree as it was (a borrowed note stays borrowed); octaves stay.
inline int remodePitch(const harmonybox::Key& key, int mode, int pitch) {
    const auto& from = harmonybox::modeScale(key.mode);
    const auto& to = harmonybox::modeScale(mode);
    const int r = pitch - key.tonic;
    const int octave = static_cast<int>(std::floor(r / 12.0));
    const int within = r - 12 * octave;
    int degree = 0;
    for(int i = 0; i < 7; ++i) if(from[i] <= within) degree = i;
    return key.tonic + 12 * octave + to[degree] + (within - from[degree]);
}
// A chord or scale written in `key`, as the same degrees of its tonic's
// other `mode`: C major's Em (iii) is C phrygian's Eb (III), its G7 a Gm7b5.
// A scale stack stays a stack (its notes in the new mode); a scale region
// takes the new mode's notes from its own degree.
inline ChordData remodeChord(const ChordData& written, const harmonybox::Key& key, int mode) {
    mode = std::clamp(mode, 0, harmonybox::NUM_MODES - 1);
    ChordData out = written;
    if(mode == key.mode || written.isMarkov()) return out;
    const int base = key.tonic + harmonybox::pc(written.root - key.tonic);   // (its root, at or above the tonic)
    const int root = remodePitch(key, mode, base);
    out.root = harmonybox::pc(root);
    out.intervals.clear();
    for(int v : written.scale ? scaleSteps(written) : toChord(written).iv) {
        int moved = remodePitch(key, mode, base + v) - root;
        while(moved < 0) moved += 12;
        if(std::find(out.intervals.begin(), out.intervals.end(), moved) == out.intervals.end()) out.intervals.push_back(moved);
    }
    if(written.scale) {
        out.intervals = scaleSteps(out);
        out.quality = scaleName(out.intervals);
        return out;
    }
    if(written.bass >= 0) {
        out.bass = harmonybox::pc(remodePitch(key, mode, key.tonic + harmonybox::pc(written.bass - key.tonic)));
        if(out.bass == out.root) out.bass = -1;
    }
    std::vector<int> above;
    for(int v : out.intervals) if(v != 0) above.push_back(v);
    const auto named = harmonybox::fromIntervals(out.root, above, out.bass);
    out.quality = named.quality;
    if(!written.isStack()) out.intervals = named.iv;   // (a stack keeps its notes in the order it stacks them)
    return out;
}

// ---- Drawn as it plays: Markov regions and Variation ----
// What a draw depends on besides the harmony: the loop pass, the transport's
// generation (a play or a seek) and the session's salt, as the timeline's
// other rolls (ofxOceanodeTimelinePlayContext). Roll{}: the reference draw
// that edits read (reharmonize, the tools): pass 0 of generation 0.
struct Roll { uint64_t pass = 0, generation = 0, salt = 0; };
inline Roll rollOf(const ofxOceanodeTimelinePlayContext& context) { return {context.pass, context.generation, context.salt}; }

inline uint64_t mixHash(uint64_t x) {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}
inline uint64_t mixHash(uint64_t a, uint64_t b, uint64_t c = 0, uint64_t d = 0) {
    return mixHash(mixHash(mixHash(mixHash(a) ^ b) ^ (c * 0x9e3779b97f4a7c15ULL)) ^ (d * 0xc2b2ae3d27d4eb4fULL));
}
inline double unitOf(uint64_t h) { return static_cast<double>(h >> 11) * (1.0 / 9007199254740992.0); }
// Whether a Variation part counts in passes.
inline bool countsPasses(const Data& h) {
    const auto& v = h.variation;
    return (v.transposes() && v.transposeUnit == 2) || (v.inverts() && v.inversionUnit == 2) || (v.sequences() && v.sequenceUnit == 2) ||
           (v.remodes() && v.modeUnit == 2);
}
// The key draws start from. Seed above 0: the seed (the same draws every
// pass); 0: the salt and the generation, and the pass when perPass (each
// pass draws anew).
inline uint64_t drawBase(const Data& h, const Roll& roll, bool perPass) {
    if(h.seed > 0) return mixHash(static_cast<uint64_t>(h.seed), 0x5EEDULL);
    return mixHash(roll.salt ^ 0xA11CEULL, roll.generation, perPass ? roll.pass + 1 : 0);
}
// A signed move of 1..range/quantize quantize-steps (0 when none fits).
inline int signedDraw(int range, int quantize, uint64_t h) {
    quantize = std::max(1, quantize);
    const int most = std::max(0, range) / quantize;
    if(most <= 0) return 0;
    const int m = 1 + std::min(most - 1, static_cast<int>(unitOf(h) * most));
    return ((h >> 7) & 1ULL) ? m * quantize : -m * quantize;
}
// A step's chord or scale at `beat` in `key`: a numeral read in the key
// (`ii7`, `bVII`, `ii:phrygian`), else a chord or scale name (ChordBox's
// reading where its libraries are loaded, then the row's). False when it
// reads as neither.
inline bool stateChord(const std::string& textIn, const harmonybox::Key& key, double beat, double length, ChordData& out) {
    std::string text;
    for(char ch : textIn) if(!std::isspace(static_cast<unsigned char>(ch)) || !text.empty()) text += ch;
    while(!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.pop_back();
    if(text.empty()) return false;
    size_t i = 0;
    while(i < text.size() && (text[i] == 'b' || text[i] == '#')) ++i;
    const bool numeral = i < text.size() && std::string("IiVv").find(text[i]) != std::string::npos;
    if(parseStack(text, key, beat, length, out)) return true;   // (before the name libraries: "C:stack4x3" is the row's own)
    // Not a numeral: a chord or scale name as ChordBox reads it, where its
    // libraries are loaded (ofxOceanodeChordNames::shared()).
    ofxOceanodeChordNames::Reading read;
    if(!numeral && ofxOceanodeChordNames::shared().read(text, read)) {
        if(read.scale) { out = fromScale(read.root, read.steps, beat, length); return true; }
        std::vector<int> iv;
        for(int v : read.steps) if(v != 0) iv.push_back(v);
        out = fromChord(harmonybox::fromIntervals(read.root, iv, read.bass), beat, length);
        return true;
    }
    return parseRegion(text, key, beat, length, out);
}
// What a step's dropdown offers in `key`: the key's chords on its seven
// degrees (triads, then sevenths) and its scale from each degree, as the
// numerals they are written as (each reads back as itself).
inline std::vector<std::pair<std::string, std::vector<std::string>>> stepChoices(const harmonybox::Key& key) {
    std::vector<std::string> triads, sevenths, scales;
    for(const auto& c : diatonicChords(key, false)) triads.push_back(harmonybox::roman(c, key));
    for(const auto& c : diatonicChords(key, true)) sevenths.push_back(harmonybox::roman(c, key));
    const auto& rel = harmonybox::modeScale(key.mode);
    for(int d = 0; d < 7; ++d) {
        std::vector<int> steps;
        for(int j = 0; j < 7; ++j) steps.push_back(harmonybox::pc(rel[(d + j) % 7] - rel[d]));
        std::sort(steps.begin(), steps.end());
        const std::string name = scaleName(steps);
        if(name.empty() || name[0] == '[') continue;
        const std::string text = triads[d] + ":" + name;
        int root = 0;
        std::vector<int> read;
        if(parseScale(text, key, root, read) && harmonybox::pc(root) == harmonybox::pc(key.tonic + rel[d])) scales.push_back(text);
    }
    // (Scale stacks in fourths: a chord of four notes a fourth apart on each degree; any other size
    // and step is typed, "ii:stack5x2".)
    static const char* degrees[7] = {"I", "II", "III", "IV", "V", "VI", "VII"};
    std::vector<std::string> fourths;
    for(const char* degree : degrees) fourths.push_back(std::string(degree) + ":stack4x3");
    return {{"Chords of the key", triads}, {"Sevenths", sevenths}, {"Scales of the key", scales}, {"Fourths (scale stacks)", fourths}};
}
// A weighted pick among weights (a row), -1 when they are all 0.
inline int weightedPick(const std::vector<float>& weights, size_t count, uint64_t h) {
    double sum = 0.0;
    for(size_t i = 0; i < count && i < weights.size(); ++i) sum += std::max(0.0f, weights[i]);
    if(sum <= 1e-9) return -1;
    const double threshold = unitOf(h) * sum;
    double acc = 0.0;
    for(size_t i = 0; i < count && i < weights.size(); ++i) {
        acc += std::max(0.0f, weights[i]);
        if(threshold < acc) return static_cast<int>(i);
    }
    return static_cast<int>(std::min(count, weights.size())) - 1;
}
// What a step's pool could take next, for its first chord or scale in
// `key`: the other chords of the key with the same function (tonic I iii vi,
// subdominant ii IV, dominant V vii; sevenths when the first is one), then
// its substitutes (relative and parallel, the tritone substitute of a
// dominant). Each as the text a choice holds, typed unless it is one of
// the key's listed choices; none already in the pool.
struct Suggestion { std::string group, text; bool typed = false; };
inline std::vector<Suggestion> suggestAlternatives(const ofxOceanodeTimelineHarmonyMarkovState& st, const harmonybox::Key& key) {
    std::vector<Suggestion> out;
    ChordData first;
    if(!stateChord(st.text, key, 0.0, 1.0, first)) return out;
    const auto choices = stepChoices(key);
    auto listed = [&](const std::string& text) {
        for(const auto& group : choices)
            if(std::find(group.second.begin(), group.second.end(), text) != group.second.end()) return true;
        return false;
    };
    auto inPool = [&](const std::string& text) {
        if(text == st.text) return true;
        for(const auto& alt : st.alternatives) if(alt.text == text) return true;
        return false;
    };
    auto same = [&](const ChordData& a, const ChordData& b) { return a.scale == b.scale && harmonybox::pc(a.root) == harmonybox::pc(b.root) && a.intervals == b.intervals; };
    auto add = [&](const std::string& group, const std::string& text) {
        ChordData c;
        if(text.empty() || inPool(text) || !stateChord(text, key, 0.0, 1.0, c) || same(c, first)) return;
        for(const auto& o : out) if(o.text == text) return;
        out.push_back({group, text, !listed(text)});
    };
    // Same function: its degree in the key (the root on the key's scale).
    const auto& rel = harmonybox::modeScale(key.mode);
    int degree = -1;
    for(int d = 0; d < 7; ++d) if(harmonybox::pc(key.tonic + rel[d]) == harmonybox::pc(first.root)) degree = d;
    if(degree >= 0 && !first.scale) {
        static const int groupOf[7] = {0, 1, 0, 1, 2, 0, 2};
        const bool sevenths = toChord(first).iv.size() >= 4;
        const auto& texts = choices[sevenths ? 1 : 0].second;
        for(int d = 0; d < 7 && d < static_cast<int>(texts.size()); ++d)
            if(d != degree && groupOf[d] == groupOf[degree]) add("Same function in the key", texts[d]);
    }
    // Substitutes, as numerals where they read back the same, else as chords.
    for(const auto& sub : substitutes(first)) {
        if(sub.before) continue;
        const ChordData c = fromChord(sub.chord, 0.0, 1.0);
        std::string text = roman(c, key);
        ChordData back;
        if(!stateChord(text, key, 0.0, 1.0, back) || !same(back, c)) text = sub.chord.name(key.flats());
        add(sub.label, text);
    }
    return out;
}

// The chords Markov region `index` of `h` draws (as written: no Variation,
// no knobs), in slots of `step` beats from its start (the last cut at its
// end): slot 0 is its first step, each next slot drawn from the step before
// by its jumps (tilted by boldness), each step playing one of its pool.
// With drift below 1 a pass keeps each slot of the pass before but for a
// drift chance (counted from the start of a 1024-pass window, so it keeps no
// longer memory than that). The landing step, if any, takes the last slot.
// Consecutive slots that play the same chord join into one longer chord.
// `steps`, when given, takes the step each chord came from.
inline std::vector<ChordData> drawRegion(const Data& h, size_t index, const Roll& roll, std::vector<int>* steps = nullptr) {
    std::vector<ChordData> out;
    if(steps != nullptr) steps->clear();
    if(index >= h.chords.size() || !h.chords[index].isMarkov()) return out;
    const auto& region = h.chords[index];
    const auto& m = region.markov.front();
    const int n = static_cast<int>(m.states.size());
    if(n == 0) return out;
    const double step = std::max(1.0 / 24.0, m.step);
    const double end = region.beat + region.length;
    std::vector<double> starts;
    for(double t = region.beat; t < end - 1e-9 && starts.size() < 4096; t += step) starts.push_back(t);
    const int slots = static_cast<int>(starts.size());
    if(slots == 0) return out;
    const uint64_t place = static_cast<uint64_t>(std::llround(region.beat * 960.0));
    const bool drifting = m.drift < 1.0f - 1e-6f;
    // A pass's key: the old one-for-all when not drifting; else one per pass
    // (from the seed, or anew each generation).
    auto passKey = [&](uint64_t pass) {
        if(!drifting) return mixHash(drawBase(h, roll, true), place, 0x4D4BULL);
        const uint64_t from = h.seed > 0 ? mixHash(static_cast<uint64_t>(h.seed), 0x5EEDULL) : mixHash(roll.salt ^ 0xA11CEULL, roll.generation, 0);
        return mixHash(from, pass + 1, place, 0x4D4BULL);
    };
    // A step's pool pick (0: its first).
    auto poolPick = [&](int s, uint64_t key) {
        const auto& st = m.states[static_cast<size_t>(s)];
        if(st.alternatives.empty()) return 0;
        std::vector<float> pool{st.weight};
        for(const auto& alt : st.alternatives) pool.push_back(alt.weight);
        return std::max(0, weightedPick(pool, pool.size(), key));
    };
    auto textOf = [&](int s, int pick) -> const std::string& {
        const auto& st = m.states[static_cast<size_t>(s)];
        return pick > 0 && pick <= static_cast<int>(st.alternatives.size()) ? st.alternatives[static_cast<size_t>(pick - 1)].text : st.text;
    };
    // Pitch-class masks, for boldness (cached per slot: the key may change).
    std::map<std::pair<int, std::string>, uint16_t> masks;
    auto maskOf = [&](int slot, const std::string& text) -> uint16_t {
        const auto found = masks.find({slot, text});
        if(found != masks.end()) return found->second;
        ChordData c;
        uint16_t mask = 0;
        if(stateChord(text, keyAt(h, starts[static_cast<size_t>(slot)]), starts[static_cast<size_t>(slot)], step, c)) {
            if(c.scale) for(int v : scaleSteps(c)) mask |= static_cast<uint16_t>(1u << harmonybox::pc(c.root + v));
            else mask = toChord(c).mask();
        }
        masks[{slot, text}] = mask;
        return mask;
    };
    // The step after `s` (playing `text`) into `slot`, by its jumps tilted by boldness.
    auto nextStep = [&](int s, const std::string& text, int slot, uint64_t key) {
        const auto& st = m.states[static_cast<size_t>(s)];
        std::vector<float> w(static_cast<size_t>(n), 0.0f);
        for(int j = 0; j < n && j < static_cast<int>(st.weights.size()); ++j) w[static_cast<size_t>(j)] = std::max(0.0f, st.weights[static_cast<size_t>(j)]);
        const float b = std::clamp(m.boldness, -1.0f, 1.0f);
        if(std::abs(b) > 1e-4f) {
            const uint16_t now = maskOf(slot - 1, text);
            for(int j = 0; j < n; ++j) {
                if(w[static_cast<size_t>(j)] <= 0.0f) continue;
                const uint16_t next = maskOf(slot, m.states[static_cast<size_t>(j)].text);
                const int size = std::max(1, harmonybox::maskCount(next));
                const float shared = static_cast<float>(harmonybox::maskCount(static_cast<uint16_t>(now & next))) / static_cast<float>(size);
                w[static_cast<size_t>(j)] *= std::pow(4.0f, -b * (2.0f * shared - 1.0f));
            }
        }
        const int pick = weightedPick(w, static_cast<size_t>(n), key);
        return pick < 0 ? (s + 1) % n : pick;
    };
    std::vector<int> state(static_cast<size_t>(slots), 0), pick(static_cast<size_t>(slots), 0);
    // One pass: slot k drawn again (always on the first pass drawn).
    auto drawPass = [&](uint64_t key, bool first) {
        for(int k = 0; k < slots; ++k) {
            if(!first && unitOf(mixHash(key, static_cast<uint64_t>(k), 0xD21FULL)) >= m.drift) continue;
            const size_t kk = static_cast<size_t>(k);
            state[kk] = k == 0 ? 0 : nextStep(state[kk - 1], textOf(state[kk - 1], pick[kk - 1]), k, mixHash(key, static_cast<uint64_t>(k - 1), 0x3CULL));
            pick[kk] = poolPick(state[kk], mixHash(key, static_cast<uint64_t>(k), 0xA17ULL));
        }
    };
    if(!drifting) drawPass(passKey(0), true);
    else {
        const uint64_t window = 1024, from = (roll.pass / window) * window;
        for(uint64_t q = from; q <= roll.pass; ++q) drawPass(passKey(q), q == from);
    }
    // The landing.
    if(m.landing >= 0 && m.landing < n && state[static_cast<size_t>(slots - 1)] != m.landing) {
        state[static_cast<size_t>(slots - 1)] = m.landing;
        pick[static_cast<size_t>(slots - 1)] = poolPick(m.landing, mixHash(passKey(roll.pass), static_cast<uint64_t>(slots - 1), 0xA17ULL));
    }
    for(int k = 0; k < slots; ++k) {
        const double t = starts[static_cast<size_t>(k)], length = std::min(step, end - t);
        ChordData chord;
        if(!stateChord(textOf(state[static_cast<size_t>(k)], pick[static_cast<size_t>(k)]), keyAt(h, t), t, length, chord)) continue;
        chord.beat = t;
        chord.length = length;
        chord.drawnFrom = static_cast<int>(index);
        // The same chord again, right after: one longer chord.
        if(!out.empty()) {
            auto& last = out.back();
            if(std::abs(last.beat + last.length - t) < 1e-9 && last.scale == chord.scale && last.root == chord.root &&
               last.bass == chord.bass && last.intervals == chord.intervals) { last.length += length; continue; }
        }
        out.push_back(chord);
        if(steps != nullptr) steps->push_back(state[static_cast<size_t>(k)]);
    }
    return out;
}
// The written chords with each Markov region drawn: a region's first chord
// in its place (same index), the rest after the written ones. A region that
// draws nothing leaves an empty chord-less span (a zero-length entry).
inline Data drawnCopy(const Data& h, const Roll& roll) {
    Data out = h;
    std::vector<ChordData> extra;
    for(size_t i = 0; i < h.chords.size(); ++i) {
        if(!h.chords[i].isMarkov()) continue;
        auto drawn = drawRegion(h, i, roll);
        if(drawn.empty()) {
            ChordData none = h.chords[i];
            none.markov.clear();
            none.length = 0.0;   // (chordAt finds nothing in it)
            none.drawnFrom = static_cast<int>(i);
            out.chords[i] = none;
            continue;
        }
        out.chords[i] = drawn.front();
        extra.insert(extra.end(), drawn.begin() + 1, drawn.end());
    }
    out.chords.insert(out.chords.end(), extra.begin(), extra.end());
    return out;
}
// Variation over `d` (written and drawn chords; its keys `h`'s): each chord
// moved and inverted by what its period drew, plus the sequencer's sum. A
// chromatic move takes the keys with it (a key begins wherever the move
// changes), so the numerals stay; a diatonic one moves along the key.
inline void applyVariation(Data& d, const Data& h, const Roll& roll) {
    const auto& v = h.variation;
    if(!v.on()) return;
    std::vector<size_t> order;
    for(size_t i = 0; i < d.chords.size(); ++i) if(d.chords[i].length > 1e-9) order.push_back(i);
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return d.chords[a].beat < d.chords[b].beat; });
    auto period = [&](int unit, double every, size_t ordinal, double beat) -> int64_t {
        every = std::max(1.0 / 24.0, every);
        if(unit == 0) return static_cast<int64_t>(std::floor(static_cast<double>(ordinal) / std::max(1.0, std::round(every)) + 1e-9));
        if(unit == 1) return static_cast<int64_t>(std::floor(beat / every + 1e-9));
        return static_cast<int64_t>(std::floor(static_cast<double>(roll.pass) / std::max(1.0, std::round(every)) + 1e-9));
    };
    auto baseFor = [&](int unit) { return drawBase(h, roll, unit != 2); };
    const Data keysOnly = h;   // (the written keys: what the moves read)
    struct Mark { double beat; int move; int mode; };   // at each chord, in order: semitones, and its drawn mode (-1: the key's)
    std::vector<Mark> chromaticFrom;
    // What one period's random transpose draws (0: its chance said no).
    auto transposeDraw = [&](int64_t p) {
        const uint64_t b = mixHash(baseFor(v.transposeUnit), static_cast<uint64_t>(p), 0x7A0ULL);
        if(unitOf(b) >= v.transposeChance) return 0;
        const int amount = signedDraw(v.transposeRange, v.transposeQuantize, mixHash(b, 0x7A1ULL));
        return v.transposeDirection == 1 ? std::abs(amount) : v.transposeDirection == 2 ? -std::abs(amount) : amount;
    };
    for(size_t ordinal = 0; ordinal < order.size(); ++ordinal) {
        auto& chord = d.chords[order[ordinal]];
        int chromatic = 0, diatonic = 0, invert = 0, mode = -1;
        if(v.transposes()) {
            const int64_t p = period(v.transposeUnit, v.transposeEvery, ordinal, chord.beat);
            int amount = 0;
            if(v.transposeAccumulate) {
                // Every move so far adds up (from the pass's first period; passes counted: from the first
                // pass), round the octave or the scale.
                for(int64_t q = std::max<int64_t>(0, p - 4095); q <= p; ++q) amount += transposeDraw(q);
                amount %= v.transposeDiatonic ? 7 : 12;
            } else amount = transposeDraw(p);
            (v.transposeDiatonic ? diatonic : chromatic) += amount;
        }
        if(v.remodes()) {
            const int64_t p = period(v.modeUnit, v.modeEvery, ordinal, chord.beat);
            const uint64_t b = mixHash(baseFor(v.modeUnit), static_cast<uint64_t>(p), 0x30DEULL);
            const size_t pick = std::min(v.modes.size() - 1, static_cast<size_t>(unitOf(b) * static_cast<double>(v.modes.size())));
            mode = std::clamp(v.modes[pick], 0, harmonybox::NUM_MODES - 1);
        }
        if(v.sequences()) {
            const int64_t advances = std::max<int64_t>(0, period(v.sequenceUnit, v.sequenceEvery, ordinal, chord.beat));
            const int64_t n = static_cast<int64_t>(v.sequence.size());
            int64_t full = 0;
            for(int x : v.sequence) full += x;
            int64_t sum = (advances / n) * full;
            for(int64_t i = 0; i < advances % n; ++i) sum += v.sequence[static_cast<size_t>(i)];
            if(v.sequenceModulo > 0) { sum %= v.sequenceModulo; if(sum < 0) sum += v.sequenceModulo; }
            (v.sequenceDiatonic ? diatonic : chromatic) += static_cast<int>(sum);
        }
        if(v.inverts()) {
            const int64_t p = period(v.inversionUnit, v.inversionEvery, ordinal, chord.beat);
            const uint64_t b = mixHash(baseFor(v.inversionUnit), static_cast<uint64_t>(p), 0x1A0ULL);
            if(unitOf(b) < v.inversionChance)
                invert = 1 + std::min(v.inversionRange - 1, static_cast<int>(unitOf(mixHash(b, 0x1A1ULL)) * v.inversionRange));
        }
        // The mode first: the chord as the same degrees of the drawn mode, and the moves in that key.
        auto key = keyAt(keysOnly, chord.beat);
        if(mode >= 0 && mode != key.mode) {
            chord = remodeChord(chord, key, mode);
            key.mode = mode;
        } else mode = -1;
        chromaticFrom.push_back({chord.beat, chromatic, mode});
        if(chromatic == 0 && diatonic == 0 && invert == 0) continue;
        Data moves;
        moves.transpose = chromatic;
        moves.degreeShift = std::clamp(diatonic, -14, 14);
        moves.inversion = invert;
        const double beat = chord.beat, length = chord.length;
        const int from = chord.drawnFrom;
        chord = soundingChord(chord, key, moves);
        chord.beat = beat; chord.length = length; chord.drawnFrom = from;
    }
    // The keys, moved with the chromatic moves: at each written key and each
    // chord, the key there moved by the chord's (or the last one's) move.
    if(std::none_of(chromaticFrom.begin(), chromaticFrom.end(), [](const auto& x) { return x.move != 0 || x.mode >= 0; })) return;
    std::vector<double> marks{0.0};
    for(const auto& k : h.keys) marks.push_back(k.beat);
    for(const auto& x : chromaticFrom) marks.push_back(x.beat);
    std::sort(marks.begin(), marks.end());
    marks.erase(std::unique(marks.begin(), marks.end(), [](double a, double b) { return std::abs(a - b) < 1e-9; }), marks.end());
    std::vector<ofxOceanodeTimelineHarmonyKey> keys;
    for(double mark : marks) {
        int move = 0, mode = -1;
        for(const auto& x : chromaticFrom) { if(x.beat > mark + 1e-9) break; move = x.move; mode = x.mode; }
        const auto key = keyAt(keysOnly, mark);
        ofxOceanodeTimelineHarmonyKey moved{mark, harmonybox::pc(key.tonic + move), mode >= 0 ? mode : key.mode};
        if(const auto* own = keyScaleAt(keysOnly, mark)) moved.scale = *own;   // (a key's own notes scale goes with it)
        if(!keys.empty() && keys.back().tonic == moved.tonic && keys.back().mode == moved.mode && keys.back().scale == moved.scale) continue;
        keys.push_back(moved);
    }
    d.keys = std::move(keys);
}

// The whole harmony as it sounds (its own knobs back at 0: not applied twice).
inline Data soundingCopy(const Data& h) {
    Data out = h;
    out.transpose = out.degreeShift = out.inversion = 0;
    out.negative = false;
    for(size_t i = 0; i < h.chords.size(); ++i) out.chords[i] = soundingChord(h.chords[i], keyAt(h, h.chords[i].beat), h);
    for(auto& k : out.keys) {
        harmonybox::Key key;
        key.tonic = harmonybox::pc(k.tonic);
        key.mode = std::clamp(k.mode, 0, harmonybox::NUM_MODES - 1);
        if(h.negative) key = negativeKey(key);
        k.tonic = harmonybox::pc(key.tonic + h.transpose);
        k.mode = key.mode;
    }
    // (Before any key, C major: transposed, a key of its own at 0.)
    if(h.transpose != 0 || h.negative) {
        if(out.keys.empty() || out.keys.front().beat > 1e-9) {
            harmonybox::Key c;
            if(h.negative) c = negativeKey(c);
            out.keys.insert(out.keys.begin(), {0.0, harmonybox::pc(h.transpose), c.mode});
        }
    }
    return out;
}
// What sounding() depends on, as one number: the keys, the chords, the knobs.
inline uint64_t soundingHash(const Data& h) {
    uint64_t r = 1469598103934665603ULL;
    auto mix = [&r](uint64_t v) { r ^= v; r *= 1099511628211ULL; };
    mix(static_cast<uint64_t>(h.transpose + 100)); mix(static_cast<uint64_t>(h.degreeShift + 100));
    mix(static_cast<uint64_t>(h.inversion + 100)); mix(h.negative ? 2 : 1);
    for(const auto& k : h.keys) {
        mix(static_cast<uint64_t>(std::llround(k.beat * 960.0))); mix(static_cast<uint64_t>(k.tonic * 16 + k.mode + 7));
        for(int v : k.scale) mix(static_cast<uint64_t>(v + 301));
    }
    auto mixFloat = [&mix](double x) { mix(static_cast<uint64_t>(std::llround(x * 960000.0))); };
    for(const auto& c : h.chords) {
        mix(static_cast<uint64_t>(std::llround(c.beat * 960.0)));
        mix(static_cast<uint64_t>(std::llround(c.length * 960.0)));
        mix(static_cast<uint64_t>(c.root * 31 + c.bass + 7 + (c.scale ? 1000 : 0)));
        for(int v : c.intervals) mix(static_cast<uint64_t>(v + 101));
        if(c.isStack()) mix(static_cast<uint64_t>(0x57AC0 + c.stackSize * 8 + c.stackStep));
        for(char ch : c.quality) mix(static_cast<uint64_t>(static_cast<unsigned char>(ch)));
        for(const auto& m : c.markov) {
            mix(0x4D4BULL); mixFloat(m.step); mixFloat(m.drift); mix(static_cast<uint64_t>(m.landing + 2)); mixFloat(m.boldness);
            for(const auto& st : m.states) {
                for(char ch : st.text) mix(static_cast<uint64_t>(static_cast<unsigned char>(ch)));
                mix(0xFFULL);
                for(float w : st.weights) mixFloat(w);
                mixFloat(st.weight);
                for(const auto& alt : st.alternatives) {
                    for(char ch : alt.text) mix(static_cast<uint64_t>(static_cast<unsigned char>(ch)));
                    mix(0xFEULL); mixFloat(alt.weight);
                }
            }
        }
    }
    const auto& v = h.variation;
    if(v.on()) {
        mix(static_cast<uint64_t>(h.seed) + 0x5EEDULL);
        mixFloat(v.transposeChance); mix(static_cast<uint64_t>(v.transposeRange * 64 + v.transposeQuantize));
        mix(static_cast<uint64_t>(v.transposeDiatonic ? 2 : 1) + static_cast<uint64_t>(v.transposeUnit) * 8); mixFloat(v.transposeEvery);
        mixFloat(v.inversionChance); mix(static_cast<uint64_t>(v.inversionRange + 11 + v.inversionUnit * 64)); mixFloat(v.inversionEvery);
        for(int x : v.sequence) mix(static_cast<uint64_t>(x + 100));
        mix(static_cast<uint64_t>(v.sequenceUnit + 8 * v.sequenceModulo) + (v.sequenceDiatonic ? 4096 : 0)); mixFloat(v.sequenceEvery);
        if(v.transposeAccumulate || v.transposeDirection != 0) mix(static_cast<uint64_t>(0xACC0 + v.transposeDirection * 2 + (v.transposeAccumulate ? 1 : 0)));
        if(v.remodes()) {
            mix(static_cast<uint64_t>(0x30DE0 + v.modeUnit)); mixFloat(v.modeEvery);
            for(int m : v.modes) mix(static_cast<uint64_t>(m + 401));
        }
    } else if(h.hasMarkov()) mix(static_cast<uint64_t>(h.seed) + 0x5EEDULL);
    return r;
}
// What of a Roll changes what a live harmony plays (0: nothing).
// Whether a Markov region drifts (its passes change from one to the next).
inline bool markovDrifts(const Data& h) {
    for(const auto& c : h.chords) for(const auto& m : c.markov) if(m.drift < 1.0f - 1e-6f) return true;
    return false;
}
inline uint64_t rollKey(const Data& h, const Roll& roll) {
    if(!h.live()) return 0;
    if(h.seed > 0) return countsPasses(h) || markovDrifts(h) ? mixHash(roll.pass + 1, 0x9A55ULL) : 0;
    return mixHash(roll.salt ^ 0xA11CEULL, roll.generation, roll.pass + 1);
}
// `h` itself when nothing changes how it sounds, else its sounding copy in
// `scratch` (which must outlive what reads it): Markov regions drawn,
// Variation applied (for the pass `roll` says), then the knobs. Each frame
// asks several times (the followers, the Follow lanes, the tools, the row,
// each roll): the theory runs once per change, the others copy what it found
// (per thread: an arp's engine reads it too).
inline const Data& soundingAt(const Data& h, Data& scratch, const Roll& roll) {
    if(!h.transformed() && !h.live()) return h;
    struct Cached { uint64_t hash = 0; Data data; };
    thread_local std::vector<Cached> cache;
    const uint64_t hash = soundingHash(h) ^ (rollKey(h, roll) * 0x9E3779B97F4A7C15ULL);
    for(const auto& c : cache)
        if(c.hash == hash) { scratch = c.data; return scratch; }
    if(h.live()) {
        Data drawn = drawnCopy(h, roll);
        applyVariation(drawn, h, roll);
        scratch = soundingCopy(drawn);
        scratch.variation = {};   // (applied: a copy read again stays as it is)
    } else scratch = soundingCopy(h);
    if(cache.size() >= 16) cache.erase(cache.begin());
    cache.push_back({hash, scratch});
    return scratch;
}
// The reference: what edits read (pass 0 of generation 0). With a seed above
// 0 and nothing counted in passes, what every pass plays.
inline const Data& sounding(const Data& h, Data& scratch) { return soundingAt(h, scratch, Roll{}); }

} // namespace ofxOceanodeTimelineHarmonyTheory
