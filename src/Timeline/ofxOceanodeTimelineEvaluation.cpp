// Evaluation: what every binding holds at a beat (collectActiveValues), the
// beats at which it can change (collectChangeBeats), piano voicing and
// mutation, the evaluation indexes and the play context rolls.

#include "Timeline/ofxOceanodeTimeline.h"
#include "Timeline/ofxOceanodeTimelineHarmony.h"
#include "Timeline/ofxOceanodeTimelinePianoToolSupport.h"

#include "Managers/ofxOceanodeContainer.h"
#include "Managers/PresetSaveCleanup.h"
#include "ofxOceanodeParameter.h"
#include "Nodes/ofxOceanodeNodeModel.h"
#include "ofxOceanodeTimelineChanceControls.h"
#include "Nodes/Default_Nodes/Base/baseOscillator.h"

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <cctype>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <locale.h>
#include <cstring>
#if defined(__APPLE__)
#include <xlocale.h>
#endif
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <array>
#include <set>
#include <type_traits>
#include "Timeline/ofxOceanodeTimelineInternal.h"

using namespace ofxOceanodeTimelineDetail;

namespace {

// (sequence and track: the clip's, for its timeline's Density; without them its own chance alone.)
bool clipSourceBeat(const ofxOceanodeTimelineClip& clip, const ofxOceanodeTimelinePlayContext& context,
                    double globalBeat, double& sourceBeat, const ofxOceanodeTimelineSequence* sequence = nullptr,
                    const ofxOceanodeTimelineTrack* track = nullptr) {
    if(clip.muted || (track != nullptr ? ofxOceanodeTimelineClipSilenced(sequence, *track, clip, context)
                                       : ofxOceanodeTimelineClipChanceSilenced(clip, context))) return false;
    if(!clipCoversBeat(clip, globalBeat)) return false;

    sourceBeat = ofxOceanodeTimelineClipTime::timelineToSourceBeat(clip, globalBeat);
    return true;
}

// The last value of a clip is its left-hand endpoint, before a repeat wraps.
// Evaluate that exact position, rather than the last frame before the boundary.
double curveEndSourceBeat(const ofxOceanodeTimelineClip& clip, double endBeat) {
    using namespace ofxOceanodeTimelineClipTime;
    const double content = sourceDuration(clip);
    const double source = (endBeat - clip.startBeat) / effectiveStretch(clip) + playedOffset(clip);
    double phase = std::fmod(source, content);
    if(source > 0.0 && (phase < kEpsilon || content - phase < kEpsilon)) phase = content;
    return phase;
}

std::string mapNormalizedLaneValue(const ofxOceanodeTimelineLane& lane,
                                   const ofxOceanodeTimelineParameterBinding& binding,
                                   const std::string& normalizedValue) {
    const bool vectorFloat = binding.valueType == typeid(std::vector<float>).name();
    const bool vectorInt = binding.valueType == typeid(std::vector<int>).name();
    // a gain on a decibel axis
    if((binding.valueType == typeid(float).name() || vectorFloat) &&
       ofxOceanodeTimelineScale::isDecibels(lane, &binding)) {
        std::string result;
        automationText::forEachToken(normalizedValue, [&](const char* begin, const char* end) {
            if(!result.empty()) result += ",";
            automationText::appendFloat(result, ofxOceanodeTimelineScale::normalizedToGain(
                lane, static_cast<float>(automationText::parse(begin, end))));
        });
        return result.empty() ? normalizedValue : result;
    }
    const bool multiCurve = lane.type == ofxOceanodeTimelineLaneType::MultiCurve;
    const bool curve = lane.type == ofxOceanodeTimelineLaneType::Curve || multiCurve;
    if(curve && (vectorFloat || vectorInt)) {
        std::string result;
        bool first = true;
        automationText::forEachToken(normalizedValue, [&](const char* begin, const char* end) {
            const float normalized = static_cast<float>(automationText::parse(begin, end));
            float mapped = lane.valueMin + normalized * (lane.valueMax - lane.valueMin);
            if(lane.curveClamp) {
                mapped = ofClamp(mapped, std::min(lane.valueMin, lane.valueMax),
                                 std::max(lane.valueMin, lane.valueMax));
            }
            if(!first) result += ",";
            first = false;
            if(vectorInt) automationText::appendInt(result, std::lround(mapped));
            else automationText::appendFloat(result, mapped);
        });
        return result.empty() ? normalizedValue : result;
    }

    // A single value takes a Multi Curve's first curve.
    const float normalized = static_cast<float>(multiCurve
        ? automationText::parse(normalizedValue.substr(0, normalizedValue.find(',')))
        : automationText::parse(normalizedValue));
    float mapped = lane.valueMin + normalized * (lane.valueMax - lane.valueMin);
    if(curve && lane.curveClamp) {
        mapped = ofClamp(mapped, std::min(lane.valueMin, lane.valueMax),
                         std::max(lane.valueMin, lane.valueMax));
    }
    if(binding.valueType == typeid(float).name()) return automationText::formatFloat(mapped);
    if(binding.valueType == typeid(int).name()) return automationText::formatInt(std::lround(mapped));
    if(binding.valueType == typeid(bool).name()) return normalized >= 0.5f ? "1" : "0";
    return normalizedValue;
}

// Clamps a combined automation value back to the target parameter's own
// min/max. Needed because Add/Multiply/Min/Max blending has no natural
// ceiling/floor of its own the way a single Replace binding does -- several
// bindings driving one parameter can sum or multiply past its range even
// though every individual contributor stayed within its lane's own bounds.
// Text and bool values have no meaningful notion of "range" here and pass
// through unchanged.
std::string clampValueToParameterRange(ofxOceanodeAbstractParameter& parameter,
                                       const std::string& value,
                                       const std::string& valueType) {
    // A binding saved for another type (the node's own "On" switch found under
    // the path of a synth's "on" control): no range of that type to read here.
    if(parameter.valueType() != valueType) return value;
    auto clampComponent = [](double v, double lo, double hi) {
        if(lo > hi) std::swap(lo, hi); // a misconfigured/inverted range shouldn't force everything to one value
        return ofClamp(v, lo, hi);
    };
    if(valueType == typeid(float).name()) {
        auto& target = parameter.cast<float>().getParameter();
        const float raw = static_cast<float>(automationText::parse(value));
        const float clamped = clampComponent(raw, target.getMin(), target.getMax());
        return clamped == raw ? value : automationText::formatFloat(clamped); // in range: unchanged
    }
    if(valueType == typeid(int).name()) {
        auto& target = parameter.cast<int>().getParameter();
        const int raw = static_cast<int>(automationText::parse(value));
        const double clamped = clampComponent(raw, target.getMin(), target.getMax());
        return automationText::formatInt(std::lround(clamped));
    }
    if(valueType == typeid(std::vector<float>).name() || valueType == typeid(std::vector<int>).name()) {
        const bool isInt = valueType == typeid(std::vector<int>).name();
        std::vector<double> minimum;
        std::vector<double> maximum;
        if(isInt) {
            auto& target = parameter.cast<std::vector<int>>().getParameter();
            for(auto v : target.getMin()) minimum.push_back(v);
            for(auto v : target.getMax()) maximum.push_back(v);
        } else {
            auto& target = parameter.cast<std::vector<float>>().getParameter();
            for(auto v : target.getMin()) minimum.push_back(v);
            for(auto v : target.getMax()) maximum.push_back(v);
        }
        if(minimum.empty() || maximum.empty()) return value;
        std::string result;
        result.reserve(value.size());
        size_t i = 0;
        automationText::forEachToken(value, [&](const char* begin, const char* end) {
            const double clamped = clampComponent(automationText::parse(begin, end),
                                                  minimum[i % minimum.size()], maximum[i % maximum.size()]);
            if(i++ > 0) result += ",";
            if(isInt) automationText::appendInt(result, std::lround(clamped));
            else automationText::appendFloat(result, static_cast<float>(clamped));
        });
        return result;
    }
    return value;
}

// epoch: the clip start being played, so a roll differs from one play,
// seek or loop pass to the next (see ofxOceanodeTimelinePlayContext).
bool stepProbabilityPasses(const ofxOceanodeTimelineStep& step, double cycle, int seed, uint64_t epoch = 0) {
    const float probability = ofClamp(step.probability, 0.0f, 1.0f);
    if(probability <= 0.0f) return false;
    if(probability >= 1.0f) return true;

    // The result must remain stable while the playhead is inside a step. A
    // per-frame ofRandom() roll would make automation flicker at audio/frame
    // rate. This small integer hash gives one repeatable roll per step/cycle.
    const int64_t start = static_cast<int64_t>(std::llround(step.startBeat * 960.0));
    const int64_t cycleIndex = static_cast<int64_t>(std::llround(cycle));
    uint64_t hash = static_cast<uint64_t>(start) ^ (static_cast<uint64_t>(cycleIndex) * 0x9e3779b97f4a7c15ULL);
    hash ^= static_cast<uint64_t>(static_cast<uint32_t>(seed)) * 0xd6e8feb86659fd93ULL;
    hash ^= epoch * 0x94d049bb133111ebULL;
    hash ^= hash >> 30;
    hash *= 0xbf58476d1ce4e5b9ULL;
    hash ^= hash >> 27;
    hash *= 0x94d049bb133111ebULL;
    hash ^= hash >> 31;
    const float roll = static_cast<float>(hash & 0xffffULL) / 65535.0f;
    return roll < probability;
}

// scale: what the lane's chance curve leaves of it (ofxOceanodeTimelinePianoChanceAt).
bool pianoProbabilityPasses(const ofxOceanodeTimelinePianoNote& note, double cycle, int seed, uint64_t epoch = 0,
                            float scale = 1.0f) {
    const float probability = ofClamp(note.probability, 0.0f, 1.0f) * scale;
    if(probability <= 0.0f) return false;
    if(probability >= 1.0f) return true;
    const int64_t start = static_cast<int64_t>(std::llround(note.startBeat * 960.0));
    const int64_t pitch = static_cast<int64_t>(note.pitch);
    const int64_t cycleIndex = static_cast<int64_t>(std::llround(cycle));
    uint64_t hash = static_cast<uint64_t>(start) ^ (static_cast<uint64_t>(pitch) * 0x9e3779b97f4a7c15ULL);
    hash ^= static_cast<uint64_t>(cycleIndex) * 0xbf58476d1ce4e5b9ULL;
    hash ^= static_cast<uint64_t>(static_cast<uint32_t>(seed)) * 0xd6e8feb86659fd93ULL;
    hash ^= epoch * 0x94d049bb133111ebULL;
    hash ^= hash >> 30;
    hash *= 0xbf58476d1ce4e5b9ULL;
    hash ^= hash >> 27;
    hash *= 0x94d049bb133111ebULL;
    hash ^= hash >> 31;
    return static_cast<float>(hash & 0xffffULL) / 65535.0f < probability;
}

// What a Piano Roll lane's level shape (ofxOceanodeTimelineLane::pianoShapeKind)
// makes of a note's level at source beat `at`: a factor of its velocity, 1
// without a shape. The note sounds from noteStart to noteEnd. Its rolls (is
// it shaped at all; where a Swell's top comes) are by the note's start, so a
// chord's notes move together, and by repeat and clip start like the note
// chances. chanceScale: the track's Level Chance control.
static float pianoShapeRoll(const ofxOceanodeTimelineLane& lane, double noteStart, double cycle, uint64_t epoch, uint64_t stream) {
    uint64_t hash = static_cast<uint64_t>(std::llround(noteStart * 960.0)) * 0x9e3779b97f4a7c15ULL;
    hash ^= static_cast<uint64_t>(std::llround(cycle)) * 0xbf58476d1ce4e5b9ULL;
    hash ^= static_cast<uint64_t>(static_cast<uint32_t>(lane.probabilitySeed)) * 0xd6e8feb86659fd93ULL;
    hash ^= epoch * 0x94d049bb133111ebULL;
    hash ^= stream * 0x2545f4914f6cdd1dULL;
    hash ^= hash >> 30; hash *= 0xbf58476d1ce4e5b9ULL;
    hash ^= hash >> 27; hash *= 0x94d049bb133111ebULL;
    hash ^= hash >> 31;
    return static_cast<float>(hash & 0xffffffULL) / 16777216.0f;
}
// Whether a note's level shape moves it at all in this pass (its chance, as pianoShapeFactor rolls it).
static bool pianoShapeSwells(const ofxOceanodeTimelineLane& lane, double noteStart, double cycle, uint64_t epoch, float chanceScale) {
    if(lane.pianoShapeKind == 0) return true;
    const float chance = ofClamp(lane.pianoShapeChance * chanceScale, 0.0f, 1.0f);
    return chance >= 1.0f || pianoShapeRoll(lane, noteStart, cycle, epoch, 1) < chance;
}
float pianoShapeFactor(const ofxOceanodeTimelineLane& lane, double noteStart, double noteEnd, double at,
                       double cycle, uint64_t epoch, float chanceScale) {
    if(lane.pianoShapeKind == 0) return 1.0f;
    const float low = ofClamp(lane.pianoShapeLow, 0.0f, 1.0f);
    auto roll = [&](uint64_t stream) { return pianoShapeRoll(lane, noteStart, cycle, epoch, stream); };
    const float chance = ofClamp(lane.pianoShapeChance * chanceScale, 0.0f, 1.0f);
    if(chance < 1.0f && roll(1) >= chance) return low;
    const float u = static_cast<float>(std::clamp((at - noteStart) / std::max(1e-6, noteEnd - noteStart), 0.0, 1.0));
    float shape = 0.0f;
    if(lane.pianoShapeKind == 2) {
        // (The Oscillator node's own shape, set up as ofxOceanodeTimelineLfo::evaluate does.)
        baseOscillator oscillator;
        oscillator.phaseOffset_Param = 0.0f; oscillator.pow_Param = lane.pianoShapePow; oscillator.pulseWidth_Param = lane.pianoShapePulseWidth;
        oscillator.quant_Param = 0; oscillator.scale_Param = 1.0f; oscillator.offset_Param = 0.0f; oscillator.randomAdd_Param = 0.0f;
        oscillator.biPow_Param = lane.pianoShapeBiPow; oscillator.waveSelect_Param = 0; oscillator.amplitude_Param = 1.0f; oscillator.invert_Param = 0.0f;
        oscillator.skew_Param = lane.pianoShapeSkew; oscillator.roundness_Param = lane.pianoShapeRoundness;
        shape = oscillator.computeFunc(u >= 1.0f ? 0.999999f : u);
    } else {
        const float lo = ofClamp(std::min(lane.pianoShapeAttackMin, lane.pianoShapeAttackMax), 0.0f, 1.0f);
        const float hi = ofClamp(std::max(lane.pianoShapeAttackMin, lane.pianoShapeAttackMax), 0.0f, 1.0f);
        const float attack = hi > lo ? lo + (hi - lo) * roll(2) : lo;
        const float end = ofClamp(lane.pianoShapeEnd, 0.0f, 1.0f);
        if(u < attack) shape = u / attack;
        else {
            const float down = (u - attack) / std::max(1e-6f, 1.0f - attack);
            shape = end + (1.0f - end) * std::pow(std::max(0.0f, 1.0f - down), ofClamp(lane.pianoShapeFall, 0.05f, 8.0f));
        }
    }
    return low + (1.0f - low) * ofClamp(shape, 0.0f, 1.0f);
}

// A lane whose notes follow a harmony drawn as it plays (Markov regions,
// Variation): re-pitched in each pass from their places (repeatNotes), so it
// plays through the per-repeat path. (Not a lane a tool writes: the Arp
// follows the reference draw.)
bool followsLiveHarmony(const ofxOceanodeTimelineLane& lane, const ofxOceanodeTimelineSequence* sequence) {
    if(sequence == nullptr || lane.type != ofxOceanodeTimelineLaneType::PianoRoll || lane.pianoHarmony != 3 || !sequence->harmony.live())
        return false;
    if(lane.pianoToolState.is_object())
        for(const auto& [name, state] : lane.pianoToolState.items())
            if(state.is_object() && state.value("on", false)) return false;
    return true;
}

// Some note of the lane can actually change: the lane deviates at random, or
// a note has a mutation amount and its group's rules can change something.
bool pianoLaneMutates(const ofxOceanodeTimelineLane& lane, const ofxOceanodeTimelineSequence* sequence = nullptr) {
    return followsLiveHarmony(lane, sequence) || lane.randomDeviates() || ofxOceanodeTimelinePianoToolRerolls(lane) || std::any_of(lane.pianoNotes.begin(), lane.pianoNotes.end(), [&](const auto& note) {
        return note.mutation > 0.0f && lane.mutationStrength > 0.0f && ofxOceanodeTimelineMutationRulesFor(lane, note.mutationGroup).active();
    });
}

// A note as it plays in one repeat (cycle) of one clip start (epoch): itself
// unless its mutation roll passes; then each aspect changes, by its group's
// rules, with its own strength (a chance) and draws how far.
// Pitch moves to another allowed pitch class within the range; offset and
// length stay on the lane's grid.
ofxOceanodeTimelinePianoNote mutatedPianoNote(const ofxOceanodeTimelinePianoNote& note,
                                              const ofxOceanodeTimelineLane& lane, size_t index,
                                              int64_t cycle, uint64_t epoch, double sourceLength,
                                              const ofxOceanodeTimelineHarmony* harmony = nullptr,
                                              const ofxOceanodeTimelineClip* clip = nullptr) {
    const float amount = ofClamp(note.mutation, 0.0f, 1.0f) * ofClamp(lane.mutationStrength, 0.0f, 1.0f);
    if(amount <= 0.0f) return note;
    const auto rules = ofxOceanodeTimelineMutationRulesFor(lane, note.mutationGroup);
    if(!rules.active()) return note;
    // splitmix64 stream, keyed on the note and the repeat being played.
    uint64_t state = static_cast<uint64_t>(std::llround(note.startBeat * 960.0)) ^
        (static_cast<uint64_t>(note.pitch) << 40) ^ (static_cast<uint64_t>(index) * 0x9e3779b97f4a7c15ULL) ^
        (static_cast<uint64_t>(cycle) * 0xbf58476d1ce4e5b9ULL) ^ (epoch * 0x94d049bb133111ebULL) ^
        (static_cast<uint64_t>(static_cast<uint32_t>(lane.probabilitySeed)) << 20);
    auto unit = [&]() {
        uint64_t z = (state += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        z ^= z >> 31;
        return static_cast<double>(z >> 11) * (1.0 / 9007199254740992.0);
    };
    if(unit() >= amount) return note;
    auto mutated = note;
    const double grid = std::max(1.0 / 96.0, lane.beatsPerStep);
    if(unit() < rules.pitchStrength && rules.pitchRange > 0) {
        std::vector<int> candidates;
        const int range = std::min(rules.pitchRange, 48);
        if(rules.pitchUnit > 0 && harmony != nullptr && clip != nullptr) {
            // Steps of the harmony sounding at the note: its scale or its
            // chord tones, from the place the note has in it.
            namespace theory = ofxOceanodeTimelineHarmonyTheory;
            const int as = rules.pitchUnit == 2 ? 0 : 1;
            const double beat = ofxOceanodeTimelineClipTime::sourceToTimelineBeat(*clip, note.startBeat, cycle);
            int degree = 0, octave = 0, offset = 0;
            theory::placeOf(*harmony, beat, as, note.pitch, degree, octave, offset);
            const int steps = std::min(range, 24);
            for(int k = -steps; k <= steps; ++k) {
                if(k == 0 || (rules.pitchDirection == 1 && k < 0) || (rules.pitchDirection == 2 && k > 0)) continue;
                const int pitch = theory::pitchOf(*harmony, beat, as, degree + k, octave, 0);
                if(lane.randomInRange && (pitch < lane.rangeLow() || pitch > lane.rangeHigh())) continue;
                if(pitch != note.pitch && std::find(candidates.begin(), candidates.end(), pitch) == candidates.end())
                    candidates.push_back(pitch);
            }
            if(!candidates.empty())
                mutated.pitch = candidates[std::min(candidates.size() - 1, static_cast<size_t>(unit() * candidates.size()))];
        } else {
        const int lowest = rules.pitchDirection == 1 ? note.pitch : note.pitch - range;
        const int highest = rules.pitchDirection == 2 ? note.pitch : note.pitch + range;
        // Drifting pitch stays on the keys the roll shows.
        const bool drifting = lane.mutationDrift > 0.0f;
        int floor = drifting ? std::clamp(lane.pianoLowPitch, 0, 127) : 0;
        int ceiling = drifting ? std::clamp(lane.pianoHighPitch, floor, 127) : 127;
        if(lane.randomInRange) { floor = std::max(floor, lane.rangeLow()); ceiling = std::min(ceiling, lane.rangeHigh()); }
        for(int pitch = std::max(floor, lowest); pitch <= std::min(ceiling, highest); ++pitch)
            if(pitch != note.pitch && (rules.scaleMask >> (pitch % 12)) & 1) candidates.push_back(pitch);
        if(!candidates.empty())
            mutated.pitch = candidates[std::min(candidates.size() - 1, static_cast<size_t>(unit() * candidates.size()))];
        }
    }
    // A direction: 0 either way, 1 up / later only, 2 down / earlier only.
    auto sign = [&](int direction) { return direction == 1 ? 1.0 : direction == 2 ? -1.0 : (unit() < 0.5 ? -1.0 : 1.0); };
    // Grid steps: a multiple of the quantum up to the steps (at least one quantum).
    auto stepsOf = [&](int steps, int quantum) {
        quantum = std::clamp(quantum, 1, 64);
        const int multiples = std::max(1, std::min(steps, 64) / quantum);
        return quantum * (1 + std::min(multiples - 1, static_cast<int>(unit() * multiples)));
    };
    if(unit() < rules.offsetStrength && rules.offsetSteps > 0) {
        const double shift = sign(rules.offsetDirection) * stepsOf(rules.offsetSteps, rules.offsetQuantum) * grid;
        mutated.startBeat = ofClamp(note.startBeat + shift, 0.0, std::max(0.0, sourceLength - grid));
    }
    if(unit() < rules.lengthStrength && rules.lengthSteps > 0) {
        const double change = sign(rules.lengthDirection) * stepsOf(rules.lengthSteps, rules.lengthQuantum) * grid;
        mutated.durationBeats = std::max(grid, note.durationBeats + change);
        if(lane.mutationDrift > 0.0f) mutated.durationBeats = std::min(mutated.durationBeats, std::max(grid, sourceLength));
    }
    if(unit() < rules.velocityStrength && rules.velocityRange > 0.0f)
        mutated.velocity = ofClamp(note.velocity + static_cast<float>(rules.velocityDirection == 0
            ? unit() * 2.0 - 1.0 : sign(rules.velocityDirection) * unit()) * rules.velocityRange, 0.0f, 1.0f);
    return mutated;
}

// The lane's random deviation (Random tab) of one repeat, on the notes as
// they play (mutated): octave, then pitch. A move that would leave 0..127
// goes the other way when both are allowed, else is not taken. Then position,
// duration and velocity, each by any amount up to its range (position stays
// inside the clip's content). Monophonic: a note that then runs into a later
// one ends there.
void deviatePianoNotes(const ofxOceanodeTimelineLane& lane, std::vector<ofxOceanodeTimelinePianoNote>& notes,
                       int64_t cycle, uint64_t epoch, double sourceLength) {
    if(!lane.randomDeviates()) return;
    const double grid = std::max(1.0 / 96.0, lane.beatsPerStep);
    constexpr double shortest = 1.0 / 96.0;
    const bool onScale = lane.pianoScaleEnabled && lane.pianoScaleSnap && (lane.pianoScaleMask & 0xFFF) != 0;
    // Where moved notes may go: anywhere, or the keys the roll shows.
    const int lowest = lane.randomInRange ? lane.rangeLow() : 0;
    const int highest = lane.randomInRange ? lane.rangeHigh() : 127;
    for(size_t n = 0; n < notes.size(); ++n) {
        auto& note = notes[n];
        // splitmix64 stream, keyed on the note and the repeat being played.
        uint64_t state = (static_cast<uint64_t>(n) * 0x9e3779b97f4a7c15ULL) ^
            (static_cast<uint64_t>(cycle) * 0xbf58476d1ce4e5b9ULL) ^ (epoch * 0x94d049bb133111ebULL) ^
            (static_cast<uint64_t>(static_cast<uint32_t>(lane.probabilitySeed)) << 20) ^ 0x5bd1e995a7c3f00dULL;
        auto unit = [&]() {
            uint64_t z = (state += 0x9e3779b97f4a7c15ULL);
            z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
            z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
            z ^= z >> 31;
            return static_cast<double>(z >> 11) * (1.0 / 9007199254740992.0);
        };
        if(unit() < lane.randomOctave && lane.randomOctaveRange > 0) {
            const int range = std::min(lane.randomOctaveRange, 4);
            const int octaves = 1 + std::min(range - 1, static_cast<int>(unit() * range));
            int sign = lane.randomOctaveDirection == 1 ? 1 : lane.randomOctaveDirection == 2 ? -1 : (unit() < 0.5 ? -1 : 1);
            auto fits = [&](int pitch) { return pitch >= lowest && pitch <= highest; };
            // The move drawn; else the other way when both are allowed; else
            // fewer octaves (on the keys the roll shows, when it stays on them).
            int pitch = -1;
            for(int o = octaves; o >= 1 && pitch < 0; --o) {
                if(fits(note.pitch + sign * o * 12)) pitch = note.pitch + sign * o * 12;
                else if(lane.randomOctaveDirection == 0 && fits(note.pitch - sign * o * 12)) pitch = note.pitch - sign * o * 12;
                if(!lane.randomInRange) break;
            }
            if(pitch >= 0) note.pitch = pitch;
        }
        if(unit() < lane.randomPitch && lane.randomPitchRange > 0) {
            const int range = std::min(lane.randomPitchRange, 24);
            const int from = lane.randomPitchDirection == 1 ? note.pitch : note.pitch - range;
            const int to = lane.randomPitchDirection == 2 ? note.pitch : note.pitch + range;
            std::vector<int> candidates;
            for(int pitch = std::max(lowest, from); pitch <= std::min(highest, to); ++pitch)
                if(pitch != note.pitch && (!onScale || (lane.pianoScaleMask >> (pitch % 12)) & 1)) candidates.push_back(pitch);
            if(!candidates.empty())
                note.pitch = candidates[std::min(candidates.size() - 1, static_cast<size_t>(unit() * candidates.size()))];
        }
        // (After octave and pitch, whose rolls stay as they were.)
        // -1..1 either way, 0..1 up only, -1..0 down only.
        auto spread = [&](int direction) { return direction == 1 ? unit() : direction == 2 ? -unit() : unit() * 2.0 - 1.0; };
        if(unit() < lane.randomOffset && lane.randomOffsetRange > 0)
            note.startBeat = ofClamp(note.startBeat + spread(lane.randomOffsetDirection) * std::min(lane.randomOffsetRange, 400) * 0.01 * grid,
                                     0.0, std::max(0.0, sourceLength - shortest));
        if(unit() < lane.randomLength && lane.randomLengthRange > 0)
            note.durationBeats = std::max(shortest, note.durationBeats +
                                          spread(lane.randomLengthDirection) * std::min(lane.randomLengthRange, 400) * 0.01 * grid);
        if(unit() < lane.randomVelocity && lane.randomVelocityRange > 0)
            note.velocity = ofClamp(note.velocity + static_cast<float>(spread(lane.randomVelocityDirection)) *
                                    std::min(lane.randomVelocityRange, 100) * 0.01f, 0.0f, 1.0f);
    }
    if(!lane.mutationMonophonic || !lane.randomDeviatesTiming()) return;
    for(auto& note : notes) {
        double end = note.startBeat + note.durationBeats;
        for(const auto& other : notes)
            if(other.startBeat > note.startBeat + 1e-9 && other.startBeat < end) end = other.startBeat;
        note.durationBeats = std::max(shortest, end - note.startBeat);
    }
}

// A lane's notes as they play in one repeat. Monophonic: a note shifted onto
// another's start keeps its written timing, and a note that runs into the
// next one ends there, when either of them was shifted or lengthened.
std::vector<ofxOceanodeTimelinePianoNote> mutatedPianoNotes(const ofxOceanodeTimelineLane& lane,
                                                            const std::vector<ofxOceanodeTimelinePianoNote>& written,
                                                            int64_t cycle, uint64_t epoch, double sourceLength,
                                                            const ofxOceanodeTimelineHarmony* harmony = nullptr,
                                                            const ofxOceanodeTimelineClip* clip = nullptr) {
    std::vector<ofxOceanodeTimelinePianoNote> out(written.size());
    for(size_t n = 0; n < written.size(); ++n)
        out[n] = mutatedPianoNote(written[n], lane, n, cycle, epoch, sourceLength, harmony, clip);
    if(!lane.mutationMonophonic) return out;
    constexpr double eps = 1e-9;
    auto retimed = [&](size_t n) {
        return out[n].startBeat != written[n].startBeat || out[n].durationBeats != written[n].durationBeats;
    };
    for(size_t n = 0; n < out.size(); ++n) {
        if(out[n].startBeat == written[n].startBeat) continue;
        for(size_t m = 0; m < out.size(); ++m) {
            if(m == n || std::abs(out[m].startBeat - out[n].startBeat) > eps) continue;
            out[n].startBeat = written[n].startBeat;
            out[n].durationBeats = written[n].durationBeats;
            break;
        }
    }
    std::vector<double> ends(out.size());
    for(size_t i = 0; i < out.size(); ++i) {
        ends[i] = out[i].startBeat + out[i].durationBeats;
        for(size_t j = 0; j < out.size(); ++j) {
            if(out[j].startBeat <= out[i].startBeat + eps || out[j].startBeat >= ends[i]) continue;
            if(retimed(i) || retimed(j)) ends[i] = out[j].startBeat;
        }
    }
    for(size_t i = 0; i < out.size(); ++i)
        out[i].durationBeats = std::max(1.0 / 96.0, ends[i] - out[i].startBeat);
    return out;
}

// Avoid repeats (the lane's option): a line keeps the moves it was written
// with: two notes in a row (a legato overlap at the tail still counts)
// written on different pitches never sound the same one, which a
// mutation or the harmony being followed could do (both landing on one chord
// tone). The later note steps on, the way it was written to move: to the next
// place of the harmony it follows, else a semitone. Repeats written as repeats
// stay (a bass on its root).
void keepWrittenMoves(const ofxOceanodeTimelineLane& lane, const std::vector<ofxOceanodeTimelinePianoNote>& asWritten,
                      std::vector<ofxOceanodeTimelinePianoNote>& notes, int64_t repeat, bool follows,
                      const ofxOceanodeTimelineHarmony* harmony, const ofxOceanodeTimelineClip* clip) {
    if(!lane.mutationAvoidRepeats || notes.size() < 2 || notes.size() != asWritten.size()) return;
    std::vector<size_t> order(notes.size());
    for(size_t n = 0; n < order.size(); ++n) order[n] = n;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return notes[a].startBeat < notes[b].startBeat; });
    namespace theory = ofxOceanodeTimelineHarmonyTheory;
    for(size_t k = 1; k < order.size(); ++k) {
        const size_t i = order[k - 1], j = order[k];
        // A chord, not a line: the later note starts while the earlier one is
        // still in its first half. A legato line only overlaps at the tail.
        if(notes[j].startBeat < notes[i].startBeat + notes[i].durationBeats * 0.5 - 1e-6) continue;
        if(asWritten[j].pitch == asWritten[i].pitch || notes[j].pitch != notes[i].pitch) continue;
        const int written = asWritten[j].pitch > asWritten[i].pitch ? 1 : -1;
        int moved = -1;
        for(int dir : {written, -written}) {
            int pitch = notes[j].pitch + dir;
            if(follows && harmony != nullptr && clip != nullptr) {
                const int as = lane.pianoFollowAs == 0 ? 0 : lane.pianoFollowAs == 3 ? lane.followAs() : 1;
                const double beat = ofxOceanodeTimelineClipTime::sourceToTimelineBeat(*clip, notes[j].startBeat, repeat);
                int degree = 0, octave = 0, offset = 0;
                theory::placeOf(*harmony, beat, as, notes[j].pitch, degree, octave, offset);
                pitch = theory::pitchOf(*harmony, beat, as, degree + dir, octave, 0);
                if(pitch == notes[i].pitch) pitch = theory::pitchOf(*harmony, beat, as, degree + 2 * dir, octave, 0);
            }
            if(pitch == notes[i].pitch || pitch < 0 || pitch > 127) continue;
            if(lane.randomInRange && (pitch < lane.rangeLow() || pitch > lane.rangeHigh())) continue;
            moved = pitch;
            break;
        }
        if(moved >= 0) notes[j].pitch = moved;
    }
}

// localBeat is the clip's source beat, which starts over in every repeat of
// the clip; clipRepeat says which repeat it is, so each one rolls its own
// probabilities (as piano notes do).
bool evaluateStepSequencer(const ofxOceanodeTimelineLane& lane,
                           double localBeat,
                           std::string& value,
                           double retriggerGap = 0.0,
                           int64_t clipRepeat = 0,
                           double contentLength = 0.0,
                           uint64_t epoch = 0) {
    if(lane.behavior == "Mute") return false;
    const double cellLength = std::max(1.0 / 24.0, lane.beatsPerStep);
    const double patternLength = std::max(cellLength, lane.stepCount * cellLength);
    const double patternsPerRepeat = std::max(1.0, std::ceil(contentLength / patternLength - 1e-9));
    const double cycle = static_cast<double>(clipRepeat) * patternsPerRepeat +
                         std::floor(std::max(0.0, localBeat) / patternLength);
    const double patternBeat = positiveModulo(localBeat, patternLength);
    auto startOf = [](const ofxOceanodeTimelineStep& s) { return std::max(0.0, s.startBeat); };
    auto endOf = [&](const ofxOceanodeTimelineStep& s) {
        return std::max(0.0, s.startBeat) + (s.durationBeats > kEpsilon ? s.durationBeats : cellLength);
    };
    // Only gate steps (no value, or 1) retrigger: repeated value steps (a scene
    // index, say) must not dip to 0 between them.
    auto isGate = [](const ofxOceanodeTimelineStep& s) { return s.value.empty() || s.value == "1"; };
    auto same = [&](const ofxOceanodeTimelineStep& a, const ofxOceanodeTimelineStep& b) {
        return isGate(a) && isGate(b);
    };

    const auto& steps = lane.step.steps;
    for(size_t index = 0; index < steps.size(); ++index) {
        const auto& step = steps[index];
        const double start = startOf(step);
        if(patternBeat + kEpsilon < start || patternBeat >= endOf(step) - kEpsilon) continue;
        if(inRetriggerGap(steps, index, patternBeat, retriggerGap, startOf, endOf, same, patternLength)) continue;
        const bool useProbability = lane.probabilityEnabled && lane.behavior == "Probability";
        if(useProbability && !stepProbabilityPasses(step, cycle, lane.probabilitySeed, epoch)) return false;
        value = !isGate(step) ? step.value
              : step.velocity >= 1.0f ? "1"
              : automationText::formatFloat(ofClamp(step.velocity, 0.0f, 1.0f));
        return true;
    }
    return false;
}

// MultiSlider ("step value"): unlike evaluateStepSequencer above (sparse --
// only fires where a step was explicitly placed, and that step's height is
// a fire *probability*), every cell here always has a value -- the whole
// point is a dense, always-on per-step value grid, like a bar of tiny
// vertical sliders. Always returns a value; there is no "not playing" case
// short of the clip itself not being active (already handled by the
// caller's clipSourceBeat check before this is ever called).
bool evaluateMultiSlider(const ofxOceanodeTimelineLane& lane, double localBeat, std::string& value) {
    const double cellLength = std::max(1.0 / 24.0, lane.beatsPerStep);
    const int stepCount = std::max(1, lane.stepCount);
    const double patternLength = cellLength * stepCount;
    const double patternBeat = positiveModulo(localBeat, patternLength);
    int index = static_cast<int>(std::floor(patternBeat / cellLength));
    index = std::min(std::max(index, 0), stepCount - 1);
    const float raw = index < static_cast<int>(lane.multiSliderValues.size()) ? lane.multiSliderValues[index] : 0.0f;
    // A cell holds a REAL value in the lane's own valueMin..valueMax units
    // (that is the whole point of this lane type, and what the editor writes
    // and the previews read). Every lane evaluator here returns a normalized
    // 0..1 value that the caller maps back through the lane's range, so undo
    // the range here rather than handing the raw value over as if it were
    // already normalized -- doing that clamped anything above 1 and then
    // re-expanded it to valueMax, so a 0..127 lane answered 127 for every
    // cell a user could actually paint. No clamp: the round trip is then
    // exact for values outside the range too.
    const float span = lane.valueMax - lane.valueMin;
    value = automationText::formatFloat(std::abs(span) < 1e-9f ? 0.0f : (raw - lane.valueMin) / span);
    return true;
}

// MultiValue / MultiGate: find whichever region in this one row is active
// at localBeat (regions never overlap within a row -- both the old
// standalone nodes and this lane's own controller-side create/move
// interactions prevent that), matching valueTrack.h/gateTrack.h's own
// per-lane region scan.
bool evaluateMultiValueRow(const std::vector<ofxOceanodeTimelineValueRegion>& row, double localBeat, float& value) {
    for(const auto& region : row) {
        if(localBeat >= region.startBeat && localBeat < region.end()) {
            value = region.value;
            return true;
        }
    }
    return false;
}

// Whether one gate block reaches one target (lane.targetProbability): one
// stable roll per block, row, repeat and clip start (see stepProbabilityPasses).
bool toggleTargetPasses(const ofxOceanodeTimelineLane& lane, const std::string& path, float probability,
                        double regionStart, int row, int64_t cycle, uint64_t epoch) {
    if(probability <= 0.0f) return false;
    if(probability >= 1.0f) return true;
    uint64_t hash = 0xcbf29ce484222325ULL; // FNV-1a of the path
    for(const unsigned char c : path) { hash ^= c; hash *= 0x100000001b3ULL; }
    hash ^= static_cast<uint64_t>(std::llround(regionStart * 960.0)) * 0x9e3779b97f4a7c15ULL;
    hash ^= (static_cast<uint64_t>(cycle) << 8 | static_cast<uint64_t>(row & 0xff)) * 0xbf58476d1ce4e5b9ULL;
    hash ^= static_cast<uint64_t>(static_cast<uint32_t>(lane.probabilitySeed)) * 0xd6e8feb86659fd93ULL;
    hash ^= epoch * 0x94d049bb133111ebULL;
    hash ^= hash >> 30;
    hash *= 0xbf58476d1ce4e5b9ULL;
    hash ^= hash >> 27;
    hash *= 0x94d049bb133111ebULL;
    hash ^= hash >> 31;
    return static_cast<float>(hash & 0xffffULL) / 65535.0f < probability;
}

double pianoNoteEnd(const ofxOceanodeTimelinePianoNote& note) {
    return note.startBeat + std::max(1.0 / 24.0, note.durationBeats);
}

// Gives every note a voice slot (see ofxOceanodeTimelinePianoVoicing). Notes
// are taken in start order; a note takes the free slot that has been free the
// longest (so releases ring out), a new slot when the count is open (voices
// 0), or else steals the slot whose note started first, which ends there. A
// kit's slot is fixed by the key.
// sounding: when given, only those notes take a voice (the others play
// nowhere, so they neither steal a slot nor set its pitch).
// slotBusyUntil: per slot, the source beat (of this clip) where a note of an
// earlier clip of the same instrument still sounding at this clip's start
// ends (-inf: none). Such a slot is busy until then, and a note that has to
// take it right where that note ends opens after the retrigger gap, as one
// following a note of its own clip does.
void computePianoVoicing(const ofxOceanodeTimelineClip& clip, const ofxOceanodeTimelineLane& lane,
                         int voices, bool kit, ofxOceanodeTimelinePianoVoicing& out,
                         const std::vector<double>* noteEnds = nullptr,
                         const std::vector<uint8_t>* sounding = nullptr,
                         const std::vector<double>* slotBusyUntil = nullptr) {
    constexpr double eps = 1e-6;
    const auto& notes = lane.pianoNotes;
    const size_t count = notes.size();
    out = ofxOceanodeTimelinePianoVoicing();
    out.kit = kit;
    out.slot.assign(count, -1);
    out.end.resize(count);
    out.retrigger.assign(count, 0);
    out.wrapRetrigger.assign(count, 0);
    for(size_t i = 0; i < count; ++i) {
        out.end[i] = noteEnds == nullptr ? pianoNoteEnd(notes[i]) : (*noteEnds)[i];
        if(notes[i].probability < 1.0f || notes[i].mutation > 0.0f) out.chance = true;
    }
    if(lane.randomDeviates() || ofxOceanodeTimelineHasPianoChanceCurve(lane) || ofxOceanodeTimelinePianoToolRerolls(lane) ||
       !lane.relationTrackId.empty()) out.chance = true;

    std::vector<size_t> order(count);
    for(size_t i = 0; i < count; ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        if(std::abs(notes[a].startBeat - notes[b].startBeat) > eps) return notes[a].startBeat < notes[b].startBeat;
        return notes[a].pitch < notes[b].pitch;
    });

    std::vector<long long> current;   // note sounding in each slot (-1: none yet)
    std::vector<double> freeSince;    // when each slot's last note ended
    auto ensureSlot = [&](int s) {
        if(s < static_cast<int>(current.size())) return;
        current.resize(s + 1, -1);
        freeSince.resize(s + 1, -std::numeric_limits<double>::infinity());
    };
    if(voices > 0 && !kit) ensureSlot(voices - 1);
    // Slots an earlier clip still holds where this one starts.
    std::vector<double> inherited;
    if(slotBusyUntil != nullptr && !kit) {
        inherited = *slotBusyUntil;
        if(!inherited.empty()) ensureSlot(static_cast<int>(inherited.size()) - 1);
        inherited.resize(current.size(), -std::numeric_limits<double>::infinity());
        for(size_t s = 0; s < inherited.size(); ++s) freeSince[s] = inherited[s];
    }
    auto inheritedUntil = [&](int s) {
        return current[s] < 0 && s < static_cast<int>(inherited.size()) ? inherited[s]
                                                                         : -std::numeric_limits<double>::infinity();
    };

    for(const size_t n : order) {
        if(sounding != nullptr && !(*sounding)[n]) continue;
        if(notes[n].slide) continue;   // moves the sounding notes: takes no voice
        const double start = notes[n].startBeat;
        int chosen = -1;
        if(kit) {
            const int s = notes[n].pitch - kKitBaseNote;
            if(s < 0 || (voices > 0 && s >= voices)) continue;
            ensureSlot(s);
            chosen = s;
        } else {
            for(int s = 0; s < static_cast<int>(current.size()); ++s) {
                const bool free = current[s] < 0 ? inheritedUntil(s) <= start + eps
                                                 : out.end[current[s]] <= start + eps;
                if(!free) continue;
                const double since = current[s] < 0 ? freeSince[s] : out.end[current[s]];
                const double best = chosen < 0 ? 0.0
                    : (current[chosen] < 0 ? freeSince[chosen] : out.end[current[chosen]]);
                if(chosen < 0 || since < best - eps) chosen = s;
            }
            if(chosen < 0 && voices <= 0) {
                chosen = static_cast<int>(current.size());
                ensureSlot(chosen);
                inherited.resize(current.size(), -std::numeric_limits<double>::infinity());
            }
            if(chosen < 0) {
                // Every slot busy: steal the one whose note started first (an
                // earlier clip's note before any of this one's).
                auto startedAt = [&](int s) {
                    return current[s] < 0 ? -std::numeric_limits<double>::infinity() : notes[current[s]].startBeat;
                };
                for(int s = 0; s < static_cast<int>(current.size()); ++s)
                    if(chosen < 0 || startedAt(s) < startedAt(chosen) - eps) chosen = s;
            }
        }
        // Where an earlier clip's note still sounds in that slot: a gap first.
        if(inheritedUntil(chosen) >= start - eps) out.retrigger[n] = 1;
        const long long previous = current[chosen];
        if(previous >= 0) {
            if(out.end[previous] > start) out.end[previous] = std::max(notes[previous].startBeat, start);
            if(out.end[previous] >= start - eps) out.retrigger[n] = 1;
            freeSince[chosen] = out.end[previous];
        }
        current[chosen] = static_cast<long long>(n);
        out.slot[n] = chosen;
    }

    out.width = std::max(1, voices > 0 ? voices : static_cast<int>(current.size()));
    out.slotNotes.assign(std::max<size_t>(current.size(), static_cast<size_t>(out.width)), {});
    for(const size_t n : order)
        if(out.slot[n] >= 0) out.slotNotes[out.slot[n]].push_back(n);
    // A repeating clip: a slot whose last note runs into the content end
    // touches its first note of the next repeat.
    if(clip.repeatContent) {
        const double length = ofxOceanodeTimelineClipTime::sourceDuration(clip);
        for(const auto& slotNotes : out.slotNotes) {
            if(slotNotes.empty()) continue;
            const size_t first = slotNotes.front();
            if(notes[first].startBeat > eps) continue;
            for(const size_t n : slotNotes)
                if(out.end[n] >= length - eps) { out.wrapRetrigger[first] = 1; break; }
        }
    }
}

// A copy's contribution to its rolls. Never called for the main timeline
// (instanceKey 0), whose rolls stay exactly what they were before copies.
uint64_t instanceRollMix(uint64_t instanceKey) {
    uint64_t z = instanceKey + 0x9e3779b97f4a7c15ULL;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}
} // namespace

uint64_t ofxOceanodeTimelinePlayContext::epoch() const {
    uint64_t value = (generation * 0x9e3779b97f4a7c15ULL) ^ (pass * 0xd6e8feb86659fd93ULL) ^ salt;
    if(instanceKey != 0) value ^= instanceRollMix(instanceKey);
    return value;
}

static bool chanceSilenced(float probability, const std::string& id,
                          const ofxOceanodeTimelinePlayContext& context) {
    const float chance = ofClamp(probability, 0.0f, 1.0f);
    if(chance >= 1.0f) return false;
    if(chance <= 0.0f) return true;
    // Same mixer as the step/note rolls: stable for the whole pass,
    // so the frame path and the scheduler agree on it.
    uint64_t hash = std::hash<std::string>{}(id) ^ context.salt;
    hash ^= context.generation * 0xbf58476d1ce4e5b9ULL;
    hash ^= context.pass * 0xd6e8feb86659fd93ULL;
    if(context.instanceKey != 0) hash ^= instanceRollMix(context.instanceKey);
    hash ^= hash >> 30;
    hash *= 0xbf58476d1ce4e5b9ULL;
    hash ^= hash >> 27;
    hash *= 0x94d049bb133111ebULL;
    hash ^= hash >> 31;
    return static_cast<float>(hash & 0xffffULL) / 65535.0f >= chance;
}

bool ofxOceanodeTimelineClipChanceSilenced(const ofxOceanodeTimelineClip& clip,
                                           const ofxOceanodeTimelinePlayContext& context) {
    // (A linked clip rolls as the clip it follows: the same draw.)
    // (A track's Clip Chance control scales the chance of each of its clips.)
    return chanceSilenced(clip.chance * ofxOceanodeTimelineChanceControls::clip(clip.id), clip.chanceLink.empty() ? clip.id : clip.chanceLink, context);
}

bool ofxOceanodeTimelineLaneChanceSilenced(const ofxOceanodeTimelineLane& lane,
                                           const ofxOceanodeTimelinePlayContext& context) {
    // (A track's Level Chance control scales the chance of its lanes that are not notes.)
    return chanceSilenced(lane.chance * ofxOceanodeTimelineChanceControls::valueLane(lane.id), lane.id, context);
}

float ofxOceanodeTimelineDensityDraw(uint64_t identity, uint64_t epoch) {
    // (A stream of its own: an item's density draw says nothing of its chance draw.)
    uint64_t hash = identity * 0x9e3779b97f4a7c15ULL ^ epoch * 0xd6e8feb86659fd93ULL ^ 0xD3E5171DE5ULL;
    hash ^= hash >> 30; hash *= 0xbf58476d1ce4e5b9ULL;
    hash ^= hash >> 27; hash *= 0x94d049bb133111ebULL;
    hash ^= hash >> 31;
    return static_cast<float>(hash & 0xffffffULL) / 16777216.0f;
}

bool ofxOceanodeTimelineClipSilenced(const ofxOceanodeTimelineSequence* sequence, const ofxOceanodeTimelineTrack& track,
                                     const ofxOceanodeTimelineClip& clip, const ofxOceanodeTimelinePlayContext& context,
                                     bool* byDensity) {
    const bool lost = ofxOceanodeTimelineClipChanceSilenced(clip, context);
    if(sequence == nullptr || sequence->turns.density.neutral()) return lost;
    const float density = ofxOceanodeTimelineDensityFor(*sequence, track, clip.startBeat, 1);
    if(density == 1.0f) return lost;
    // (Linked clips share the draw, as they share their chance draw.)
    const float draw = ofxOceanodeTimelineDensityDraw(std::hash<std::string>{}(clip.chanceLink.empty() ? clip.id : clip.chanceLink), context.epoch());
    if(density < 1.0f) {
        // (Where the track cuts phrases of its own, those are what thins: pianoClipHeldBack.)
        if(lost || track.ownPhrases() || draw < density) return lost;
        if(byDensity != nullptr) *byDensity = true;
        return true;
    }
    // Filling: a clip its chance left out comes back (one whose chance is 0 never plays).
    return lost && !(clip.chance > 0.0f && ofxOceanodeTimelineChanceControls::clip(clip.id) > 0.0f && draw < density - 1.0f);
}

// Whether a note sounds in a pass. One roll, as ever, for its own chance
// (`own`: what the lane's chance curve and the track's Chance leave of its
// probability) and what Relations, Turns and its phrase leave of it
// (`relation`); then its timeline's Density: below 1 a note that passed may
// be held back (byDensity), above 1 one that lost its own chance may come
// back, where `relation` alone lets the same roll through.
static bool pianoNoteSounds(uint64_t epoch, const ofxOceanodeTimelineSequence* sequence, const ofxOceanodeTimelineTrack& track,
                            const ofxOceanodeTimelineClip& clip, const ofxOceanodeTimelineLane& part,
                            const ofxOceanodeTimelinePianoNote& note, int64_t repeat, float own, float relation,
                            bool* byDensity = nullptr, bool* bySilence = nullptr) {
    const double cycle = static_cast<double>(repeat);
    // (The Dialogue's Silence first: in a window that won, nothing starts, whatever else would let it.)
    if(sequence != nullptr && sequence->turns.silence.on() &&
       sequence->turns.silence.holds(track.id, ofxOceanodeTimelineClipTime::sourceToTimelineBeat(clip, note.startBeat, repeat), epoch)) {
        if(bySilence != nullptr) *bySilence = true;
        return false;
    }
    const bool plays = pianoProbabilityPasses(note, cycle, part.probabilitySeed, epoch, own * relation);
    if(sequence == nullptr || sequence->turns.density.neutral()) return plays;
    const float density = ofxOceanodeTimelineDensityFor(*sequence, track,
                                                        ofxOceanodeTimelineClipTime::sourceToTimelineBeat(clip, note.startBeat, repeat), 0);
    if(density == 1.0f) return plays;
    uint64_t identity = std::hash<std::string>{}(part.id) ^ static_cast<uint64_t>(std::llround(note.startBeat * 960.0)) * 0xbf58476d1ce4e5b9ULL;
    identity ^= static_cast<uint64_t>(note.pitch) * 0x94d049bb133111ebULL ^ static_cast<uint64_t>(repeat) * 0x2545f4914f6cdd1dULL;
    const float draw = ofxOceanodeTimelineDensityDraw(identity, epoch);
    if(density < 1.0f) {
        if(!plays || draw < density) return plays;
        if(byDensity != nullptr) *byDensity = true;
        return false;
    }
    // (A note whose chance is 0, by itself, its curve or its track's Chance, never plays.)
    if(plays || draw >= density - 1.0f || own <= 0.0f || note.probability <= 0.0f) return plays;
    auto certain = note;
    certain.probability = 1.0f;
    return pianoProbabilityPasses(certain, cycle, part.probabilitySeed, epoch, relation);
}

bool ofxOceanodeTimelineCurveEdgeValue(const ofxOceanodeTimelineClip& clip, const ofxOceanodeTimelineLane& lane,
                                       bool atEnd, float& value) {
    if(lane.type != ofxOceanodeTimelineLaneType::Curve) return false;
    const double endBeat = clip.startBeat + std::max(1.0 / 24.0, clip.durationBeats);
    const double sourceBeat = atEnd ? curveEndSourceBeat(clip, endBeat)
                                    : ofxOceanodeTimelineClipTime::timelineToSourceBeat(clip, clip.startBeat);
    std::string text;
    if(!evaluateCurve(lane, sourceBeat, text)) return false;
    value = static_cast<float>(automationText::parse(text));
    return true;
}

std::vector<ofxOceanodeTimelineCurveChaseSegment> ofxOceanodeTimelineCurveChaseSegments(
        const ofxOceanodeTimelineTrack& track, const std::string& bindingId) {
    std::vector<ofxOceanodeTimelineCurveChaseSegment> segments;
    const auto binding = std::find_if(track.bindings.begin(), track.bindings.end(),
                                      [&](const auto& candidate) { return candidate.id == bindingId; });
    if(binding == track.bindings.end() || binding->bypass) return segments;
    std::vector<std::pair<const ofxOceanodeTimelineClip*, const ofxOceanodeTimelineLane*>> clips;
    for(const auto& clip : track.clips) {
        for(const auto& lane : clip.lanes)
            if(lane.pianoGateBindingId == bindingId) return {};
        if(clip.muted) continue;
        for(const auto& lane : clip.lanes)
            if(lane.type == ofxOceanodeTimelineLaneType::Curve && laneAudible(clip, lane) &&
               std::find(lane.bindingIds.begin(), lane.bindingIds.end(), bindingId) != lane.bindingIds.end()) {
                clips.emplace_back(&clip, &lane);
                break;
            }
    }
    std::stable_sort(clips.begin(), clips.end(),
                     [](const auto& a, const auto& b) { return a.first->startBeat < b.first->startBeat; });
    auto clipEnd = [](const ofxOceanodeTimelineClip& clip) {
        return clip.startBeat + std::max(1.0 / 24.0, clip.durationBeats);
    };
    float value = 0.0f;
    if(!clips.empty() && clips.front().first->startBeat > kEpsilon &&
       ofxOceanodeTimelineCurveEdgeValue(*clips.front().first, *clips.front().second, false, value))
        segments.push_back({0.0, clips.front().first->startBeat, clips.front().first, clips.front().second, value});
    // The clip ending latest so far holds the gap after it.
    size_t latest = 0;
    double latestEnd = -std::numeric_limits<double>::infinity();
    for(size_t i = 0; i < clips.size(); ++i) {
        if(clipEnd(*clips[i].first) >= latestEnd) { latest = i; latestEnd = clipEnd(*clips[i].first); }
        const double gapTo = i + 1 < clips.size() ? clips[i + 1].first->startBeat : std::numeric_limits<double>::infinity();
        if(gapTo <= latestEnd + kEpsilon) continue;
        if(ofxOceanodeTimelineCurveEdgeValue(*clips[latest].first, *clips[latest].second, true, value))
            segments.push_back({latestEnd, gapTo, clips[latest].first, clips[latest].second, value});
    }
    return segments;
}

ofxOceanodeTimelinePlayContext ofxOceanodeTimelineManager::playContextOf(const TimelineRef& ref) const {
    // The pass its engine plays (its transport wrapped in the timeline's own
    // loop): what its Follow lanes are drawn for.
    if(const auto* engine = engineFor(ref)) return engine->playContext;
    const auto transport = transportFor(ref);
    if(transport == nullptr) {
        ofxOceanodeTimelinePlayContext context;
        context.salt = clipChanceSalt;
        return context;
    }
    return playContextFor(transport->getState());
}

ofxOceanodeTimelinePlayContext ofxOceanodeTimelineManager::playContextFor(
        const ofxOceanodeTransportState& transport, uint64_t passOffset) const {
    ofxOceanodeTimelinePlayContext context;
    context.generation = transport.generation;
    context.pass = transport.loopCount + passOffset;
    context.salt = clipChanceSalt;
    return context;
}

std::vector<ofxOceanodeTimelineManager::PlayedSequence> ofxOceanodeTimelineManager::playedSequences(
        const ofxOceanodeTimelinePlayContext& context, double fromBeat, double toBeat) const {
    // The primary plays nothing itself: only an engine plays sequences.
    if(!isEngine()) return {};
    // The played timeline, through the identity map, as copy 0.
    std::vector<PlayedSequence> result{PlayedSequence{&playedSequence, {}, 0, resolverFor(playedSequence)}};
    if(playedMacros.empty()) return result;
    const bool atBeat = toBeat <= fromBeat;
    constexpr size_t kMaximumPlacements = 512;
    // Each placement's macro tracks place more (a macro inside a macro).
    for(size_t index = 0; index < result.size() && result.size() < kMaximumPlacements; ++index) {
        const PlayedSequence outer = result[index]; // the vector grows below
        const double from = outer.map.toSequence(std::max(fromBeat, outer.windowFrom));
        const double to = outer.map.toSequence(std::min(toBeat, outer.windowTo));
        if(to < from - kEpsilon) continue;
        const auto outerContext = outer.contextFrom(context);
        // The timeline this placement plays, as a Macro Morphing Track's
        // sources name the one holding their track.
        std::string morphHost;
        bool morphHostKnown = false;
        for(const auto& track : outer.sequence->tracks) {
            // A Macro Morphing Track places, clip by clip, the timelines of
            // the source each clip plays while that source is live.
            const bool morphTrack = track.isMorphTrack;
            if((!track.isMacroTrack() && !morphTrack) || !isTrackAudible(track)) continue;
            if(!morphTrack && playedMacroAt(track) == nullptr) continue;
            if(morphTrack && !morphHostKnown) {
                const auto* host = playedMacroOf(*outer.sequence);
                morphHost = host == nullptr ? timeSourceId(engineRef) : timeSourceId({host->canvas, host->timeline});
                morphHostKnown = true;
            }
            const size_t firstOfTrack = result.size();
            double latestStart = -std::numeric_limits<double>::infinity();
            for(const auto& clip : track.clips) {
                if(clip.muted || ofxOceanodeTimelineClipChanceSilenced(clip, outerContext)) continue;
                const double start = clip.startBeat;
                const double end = start + std::max(1.0 / 24.0, clip.durationBeats);
                if(atBeat ? (from < start - kEpsilon || from >= end - kEpsilon)
                          : (end < from - kEpsilon || start > to + kEpsilon)) continue;
                // Where two clips overlap the later one plays, as on any track
                // (a Macro Morphing Track plays both: the overlap is their
                // transition, and each drives its own source).
                if(atBeat && !morphTrack) {
                    if(start < latestStart) continue;
                    latestStart = start;
                    result.resize(firstOfTrack);
                }
                // Clip time as ofxOceanodeTimelineClipTime has it: each repeat
                // (a one-shot is one, stretched to fit) plays the content from
                // its offset to its end, then from 0 up to the offset. The
                // placed timeline follows the host's tempo through the clip's
                // stretch: one of its beats lasts `stretch` host beats.
                const double stretch = ofxOceanodeTimelineClipTime::effectiveStretch(clip);
                const double content = ofxOceanodeTimelineClipTime::sourceDuration(clip);
                const double offset = ofxOceanodeTimelineClipTime::contentOffset(clip);
                const double cycle = clip.repeatContent ? content * stretch : end - start;
                // A reversed clip plays the mirrored copy, its content read
                // from the end of this clip's content (sequence beat z here is
                // mirrorLength - content + z there).
                // (And the pattern it asks for: that pattern's copy.)
                const auto* played = morphTrack ? nullptr : playedMacroAt(track, clip.reversed, clip.placedPattern);
                if(played == nullptr && !morphTrack) continue;
                // The clip places the track's timeline and, a macro placed as
                // a whole, the timelines of that macro no track places.
                std::vector<const PlayedMacro*> carried;
                if(morphTrack) {
                    // (Nothing while its source is not live.)
                    if(clip.morphSource.empty()) continue;
                    for(const auto& other : playedMacros)
                        if(other.reversed == clip.reversed && other.pattern < 0 && other.morphSource == clip.morphSource &&
                           other.morphHost == morphHost) carried.push_back(&other);
                    if(carried.empty()) continue;
                } else {
                    carried.push_back(played);
                    for(const auto& other : playedMacros)
                        if(&other != played && other.reversed == played->reversed && other.pattern < 0 &&
                           other.canvas == played->canvas && other.inheritsFrom == played->timeline) carried.push_back(&other);
                }
                const double windowStart = std::max(from, start), windowEnd = std::min(to, end);
                const int64_t firstCycle = clip.repeatContent
                    ? static_cast<int64_t>(std::floor((windowStart - start) / cycle + 1e-9)) : 0;
                const int64_t lastCycle = clip.repeatContent
                    ? std::max(firstCycle, static_cast<int64_t>(std::floor((windowEnd - start) / cycle + 1e-9))) : 0;
                for(int64_t repeat = firstCycle; repeat <= std::min(lastCycle, firstCycle + 64); ++repeat) {
                    const double cycleStart = start + static_cast<double>(repeat) * cycle;
                    const double wrap = cycleStart + (content - offset) * stretch;
                    // (where sequence beat 0 sits, segment start, segment end)
                    const std::array<std::array<double, 3>, 2> segments{{
                        {cycleStart - offset * stretch, cycleStart, offset > 0.0 ? wrap : cycleStart + cycle},
                        {wrap, wrap, cycleStart + cycle}}};
                    for(size_t s = 0; s < (offset > 0.0 ? 2u : 1u); ++s) {
                        const double segmentFrom = std::max(segments[s][1], start);
                        const double segmentTo = std::min(segments[s][2], end);
                        if(segmentTo <= segmentFrom + kEpsilon) continue;
                        if(atBeat ? (from < segmentFrom - kEpsilon || from >= segmentTo - kEpsilon)
                                  : (segmentTo < from - kEpsilon || segmentFrom > to + kEpsilon)) continue;
                        for(const auto* target : carried) {
                            // A reversed clip reads each mirrored copy from
                            // the end of this clip's content.
                            const double mirrorShift = clip.reversed ? target->mirrorLength - content : 0.0;
                            PlayedSequence placement;
                            placement.sequence = target->sequence.get();
                            placement.map = outer.map.then({segments[s][0] - mirrorShift * stretch, stretch});
                            placement.windowFrom = std::max(outer.windowFrom, outer.map.toTimeline(segmentFrom));
                            placement.windowTo = std::min(outer.windowTo, outer.map.toTimeline(segmentTo));
                            placement.resolver = resolverFor(*placement.sequence);
                            placement.placedBy = &track;
                            placement.placedClip = &clip;
                            // Its own rolls per copy (macro track and clip), new
                            // ones each repeat, as each loop pass rolls anew.
                            uint64_t key = outer.instanceKey * 0x9e3779b97f4a7c15ULL;
                            key ^= std::hash<std::string>{}(track.id) + 0x632be59bd9b4e019ULL + (key << 6) + (key >> 2);
                            key ^= std::hash<std::string>{}(clip.id) + 0x8cb92ba72f3d8dd7ULL + (key << 6) + (key >> 2);
                            if(!target->inheritsFrom.empty()) // a carried timeline: rolls of its own
                                key ^= std::hash<std::string>{}(target->timeline) + 0x3c6ef372fe94f82bULL + (key << 6) + (key >> 2);
                            else if(target != carried.front()) { // a morph source's further timelines too
                                key ^= std::hash<std::string>{}(target->canvas) + 0x3c6ef372fe94f82bULL + (key << 6) + (key >> 2);
                                key ^= std::hash<std::string>{}(target->timeline) + 0x3c6ef372fe94f82bULL + (key << 6) + (key >> 2);
                            }
                            placement.instanceKey = key == 0 ? 1 : key;
                            placement.passMix = outer.passMix * 0xbf58476d1ce4e5b9ULL ^
                                                (static_cast<uint64_t>(repeat) + 1) * 0xd6e8feb86659fd93ULL;
                            result.push_back(placement);
                        }
                    }
                }
            }
        }
    }
    return result;
}

bool ofxOceanodeTimelineManager::macroPlayheadBeat(const ofxOceanodeContainer& macroContainer, double& beat) {
    if(container == nullptr) return false;
    // The timeline its nodes follow, else its first one.
    const std::string canvas = canvasIdOf(macroContainer);
    TimelineRef ref;
    if(!clipFollowTimeline(canvas, ref)) {
        const auto refs = timelinesOfCanvas(canvas);
        if(refs.empty()) return false;
        ref = refs.front();
    }
    return placedPlayheadBeat(ref, beat);
}

bool ofxOceanodeTimelineManager::isGatedMacroActive(const ofxOceanodeAbstractParameter& parameter) {
    if(parameter.getName() != "Active") return false;
    if(!isEngine()) {
        // Gated by any timeline playing: ask its engine, current with the timeline.
        for(const auto& player : players) {
            if(player->engine == nullptr) continue;
            syncPlayer(*player);
            if(player->engine->isGatedMacroActive(parameter)) return true;
        }
        return false;
    }
    ensureEvaluationIndexes();
    for(const auto* sequence : evaluatedSequences()) for(const auto& track : sequence->tracks) {
        if(!track.isMacroTrack() || !track.macroGate) continue;
        if(const auto* played = playedMacroAt(track))
            if(macroNodeParameter(*played->macroContainer, "Active") == &parameter) return true;
    }
    return false;
}

void ofxOceanodeTimelineManager::updateMacroGating(const ofxOceanodeTransportState& transport) {
    // What each macro should be: on (gated around a clip), and the clip
    // whose snapshot comes up next.
    std::map<const ofxOceanodeContainer*, bool> gatedOn;
    struct Upcoming { std::string key; int snapshot = -1; double order = 0.0; };
    std::map<const ofxOceanodeContainer*, Upcoming> upcoming;
    const double beat = transport.beatPosition;
    const double beatsPerMs = std::max(1.0f, transport.bpm) / 60000.0;
    const bool looping = loopEnabled && loopEndBeat > loopStartBeat + kEpsilon &&
                         beat >= loopStartBeat - kEpsilon && beat < loopEndBeat;
    // Main-timeline beat ranges, wrapped at the loop: what plays within
    // `before` of the playhead and `after` past it.
    // (from, to, loop passes ahead: +1 past the wrap, -1 before it)
    struct Range { double from, to; int pass; };
    auto ranges = [&](double before, double after) {
        std::vector<Range> out;
        double from = beat - before, to = beat + after;
        if(looping) {
            if(to > loopEndBeat) out.push_back({loopStartBeat, std::min(loopEndBeat, loopStartBeat + (to - loopEndBeat)), 1});
            if(from < loopStartBeat) out.push_back({std::max(loopStartBeat, loopEndBeat - (loopStartBeat - from)), loopEndBeat, -1});
            from = std::max(from, loopStartBeat);
            to = std::min(to, loopEndBeat);
        }
        out.push_back({from, to, 0});
        return out;
    };
    auto touches = [](const PlayedSequence& placement, const Range& range) {
        return placement.windowTo > range.from + kEpsilon && placement.windowFrom <= range.to + kEpsilon;
    };
    // Each macro track's windows around the playhead; the placements are
    // queried once over the widest of them (a placement's window does not
    // depend on the query, so the wider query holds every narrower one's).
    struct Gated { const ofxOceanodeTimelineTrack* track; const PlayedMacro* played; double preRoll, tail; };
    std::vector<Gated> gated;
    double widestTail = 0.0, widestPreRoll = 0.0;
    for(const auto* sequence : evaluatedSequences()) for(const auto& track : sequence->tracks) {
        if(!track.isMacroTrack()) continue;
        const auto* played = playedMacroAt(track);
        if(played == nullptr) continue;
        // Pre-roll covers the earliest negative latency inside the macro.
        float earliestMs = 0.0f;
        for(const auto& inner : played->sequence->tracks)
            earliestMs = std::min(earliestMs, ofClamp(trackLatencyWithFolders(inner) + played->outerLatencyMs,
                                                      -kMaxTrackLatencyOffsetMs, kMaxTrackLatencyOffsetMs));
        const double preRoll = std::max<double>(ofClamp(track.macroPreRollMs, 0.0f, kMaxMacroGateMs), -earliestMs) * beatsPerMs;
        const double tail = track.macroGate ? ofClamp(track.macroTailMs, 0.0f, kMaxMacroGateMs) * beatsPerMs : 0.0;
        gated.push_back({&track, played, preRoll, tail});
        widestTail = std::max(widestTail, tail);
        widestPreRoll = std::max(widestPreRoll, preRoll);
    }
    std::map<int, std::vector<PlayedSequence>> placementsByPass;
    if(!gated.empty())
        for(const auto& range : ranges(widestTail, widestPreRoll))
            placementsByPass[range.pass] = playedSequences(playContext, range.from, range.to);
    for(const auto& entry : gated) {
        const auto& track = *entry.track;
        const auto* played = entry.played;
        bool* on = track.macroGate ? &gatedOn[played->macroContainer] : nullptr;
        for(const auto& range : ranges(entry.tail, entry.preRoll)) {
            const auto found = placementsByPass.find(range.pass);
            if(found == placementsByPass.end()) continue;
            for(const auto& placement : found->second) {
                if(placement.placedBy != &track || !touches(placement, range)) continue;
                if(on != nullptr) *on = true;
                // The latest clip started or starting within the pre-roll
                // (not one that already ended); a clip running across the
                // loop start continues through the wrap, any other starts
                // again each pass.
                if(range.pass < 0 || (range.pass == 0 && placement.windowTo <= beat + kEpsilon)) continue;
                const auto* clip = placement.placedClip;
                const bool acrossWrap = looping && clip->startBeat < loopStartBeat - kEpsilon &&
                                        clip->startBeat + clip->durationBeats > loopStartBeat + kEpsilon;
                const std::string key = track.id + "/" + clip->id + "#" +
                    (acrossWrap ? std::string() : ofToString(static_cast<int64_t>(transport.loopCount) + range.pass));
                const double order = range.pass * 1e9 + placement.windowFrom;
                auto& next = upcoming[played->macroContainer];
                if(next.key.empty() || order > next.order) next = {key, clip->macroSnapshot, order};
            }
        }
    }
    // Only gated macros are switched; a macro no longer gated is switched back on.
    for(const auto& [macroContainer, on] : gatedOn) {
        auto* active = macroNodeParameter(*macroContainer, "Active");
        if(active == nullptr || active->valueType() != typeid(bool).name()) continue;
        auto& parameter = active->cast<bool>().getParameter();
        if(parameter.get() != on) parameter = on;
        if(on) gatedOffMacros.erase(macroContainer); else gatedOffMacros.insert(macroContainer);
    }
    for(auto it = gatedOffMacros.begin(); it != gatedOffMacros.end();) {
        if(gatedOn.count(*it) > 0) { ++it; continue; }
        const bool live = std::any_of(playedMacros.begin(), playedMacros.end(),
                                      [&](const auto& played) { return played.macroContainer == *it; });
        if(live)
            if(auto* active = macroNodeParameter(**it, "Active"); active != nullptr && active->valueType() == typeid(bool).name())
                active->cast<bool>().getParameter() = true;
        it = gatedOffMacros.erase(it);
    }
    // A clip's snapshot is recalled once, when it comes up (within the
    // pre-roll, so its values are in place when it starts).
    // Stopped, nothing is recalled: playing starts with the clip at the playhead.
    if(!transport.isPlaying) { recalledMacroClip.clear(); return; }
    for(auto it = recalledMacroClip.begin(); it != recalledMacroClip.end();)
        it = upcoming.count(it->first) > 0 ? std::next(it) : recalledMacroClip.erase(it);
    for(const auto& [macroContainer, next] : upcoming) {
        auto& recalled = recalledMacroClip[macroContainer];
        if(recalled == next.key) continue;
        recalled = next.key;
        if(next.snapshot < 0) continue;
        if(auto* slot = macroNodeParameter(*macroContainer, "Snapshot"); slot != nullptr && slot->valueType() == typeid(int).name())
            slot->cast<int>().getParameter() = next.snapshot;
    }
}

// Copies of the macro timelines the main timeline reaches (collectMacroSources
// finds them through the macro nodes).
void ofxOceanodeTimelineManager::rebuildPlayedMacros() {
    playedMacros.clear();
    std::vector<size_t> forwardIndex; // per source, its forward copy
    for(const auto& source : collectMacroSources()) {
        PlayedMacro played;
        played.macroContainer = source.macroContainer;
        played.canvas = source.canvas;
        played.timeline = source.timeline;
        played.inheritsFrom = source.inheritsFrom;
        played.morphSource = source.morphSource;
        played.morphHost = source.morphHost;
        played.sequence = std::make_unique<ofxOceanodeTimelineSequence>(*source.sequence);
        played.sequence->base = nullptr; // its paths are absolute now
        makeAbsolute(*played.sequence, source.canvas);
        const auto* parentCopy = source.parent < 0 ? nullptr : &playedMacros[forwardIndex[static_cast<size_t>(source.parent)]];
        const float outer = parentCopy == nullptr ? 0.0f : parentCopy->outerLatencyMs;
        const auto& parent = parentCopy == nullptr ? playedSequence : *parentCopy->sequence;
        played.outerLatencyMs = outer + trackLatencyWithFolders(parent.tracks[source.trackIndex]);
        // And mirrored, for reversed macro clips.
        PlayedMacro mirrored;
        mirrored.macroContainer = played.macroContainer;
        mirrored.canvas = played.canvas;
        mirrored.timeline = played.timeline;
        mirrored.inheritsFrom = played.inheritsFrom;
        mirrored.morphSource = played.morphSource;
        mirrored.morphHost = played.morphHost;
        mirrored.outerLatencyMs = played.outerLatencyMs;
        mirrored.reversed = true;
        mirrored.mirrorLength = macroTimelineLength(*source.sequence);
        mirrored.sequence = std::make_unique<ofxOceanodeTimelineSequence>(*played.sequence);
        mirrorSequence(*mirrored.sequence, mirrored.mirrorLength);
        forwardIndex.push_back(playedMacros.size());
        playedMacros.push_back(std::move(played));
        playedMacros.push_back(std::move(mirrored));
    }
    // Patterns: each pattern that clips placing a timeline ask for, other
    // than the one it is on, gets copies of its own (forward and mirrored),
    // made from the timeline as kept (switched, then made absolute: every
    // pattern's clips as written).
    std::map<std::pair<std::string, std::string>, std::set<int>> wanted;
    auto ask = [&](const ofxOceanodeTimelineTrack& track) {
        if(!track.isMacroTrack()) return;
        const std::pair<std::string, std::string> key{track.macroCanvas == "." ? std::string() : track.macroCanvas, track.macroTimeline};
        auto add = [&](const std::vector<ofxOceanodeTimelineClip>& clips) {
            for(const auto& clip : clips) if(clip.placedPattern >= 0) wanted[key].insert(clip.placedPattern);
        };
        add(track.clips);
        for(const auto& stored : track.patternClips) add(stored.second);
    };
    for(const auto& track : playedSequence.tracks) ask(track);
    const size_t defaults = playedMacros.size();
    for(size_t i = 0; i < defaults; ++i)
        if(!playedMacros[i].reversed) for(const auto& track : playedMacros[i].sequence->tracks) ask(track);
    if(wanted.empty()) return;
    const auto sources = collectMacroSources();
    for(size_t i = 0; i < sources.size() && 2 * i < defaults; ++i) {
        const auto& source = sources[i];
        // (Its fields by value: the copies below grow the list.)
        PlayedMacro forward;
        {
            const auto& own = playedMacros[forwardIndex[i]];
            forward.macroContainer = own.macroContainer;
            forward.canvas = own.canvas;
            forward.timeline = own.timeline;
            forward.inheritsFrom = own.inheritsFrom;
            forward.morphSource = own.morphSource;
            forward.outerLatencyMs = own.outerLatencyMs;
        }
        const auto found = wanted.find({forward.canvas, forward.timeline});
        if(found == wanted.end() || !forward.morphSource.empty()) continue;
        for(const int pattern : found->second) {
            if(pattern == source.sequence->pattern) continue; // the copy above is that pattern
            PlayedMacro copy;
            copy.macroContainer = forward.macroContainer;
            copy.canvas = forward.canvas;
            copy.timeline = forward.timeline;
            copy.inheritsFrom = forward.inheritsFrom;
            copy.outerLatencyMs = forward.outerLatencyMs;
            copy.pattern = pattern;
            auto switched = *source.sequence;
            switched.switchPattern(pattern);
            const double length = macroTimelineLength(switched);
            copy.sequence = std::make_unique<ofxOceanodeTimelineSequence>(std::move(switched));
            copy.sequence->base = nullptr;
            makeAbsolute(*copy.sequence, source.canvas);
            PlayedMacro mirrored;
            mirrored.macroContainer = copy.macroContainer;
            mirrored.canvas = copy.canvas;
            mirrored.timeline = copy.timeline;
            mirrored.inheritsFrom = copy.inheritsFrom;
            mirrored.outerLatencyMs = copy.outerLatencyMs;
            mirrored.pattern = pattern;
            mirrored.reversed = true;
            mirrored.mirrorLength = length;
            mirrored.sequence = std::make_unique<ofxOceanodeTimelineSequence>(*copy.sequence);
            mirrorSequence(*mirrored.sequence, mirrored.mirrorLength);
            playedMacros.push_back(std::move(copy));
            playedMacros.push_back(std::move(mirrored));
        }
    }
}

double ofxOceanodeTimelineManager::macroTimelineLength(const ofxOceanodeTimelineSequence& macroSequence) const {
    double end = 0.0;
    for(const auto& track : macroSequence.tracks)
        for(const auto& clip : track.clips) end = std::max(end, clip.startBeat + clip.durationBeats);
    return std::max(beatsPerBarOf(macroSequence), end);
}

double ofxOceanodeTimelineManager::macroTimelineLength(const ofxOceanodeTimelineSequence& macroSequence, int pattern) const {
    if(pattern < 0 || pattern == macroSequence.pattern) return macroTimelineLength(macroSequence);
    double end = 0.0;
    for(const auto& track : macroSequence.tracks) {
        const auto found = track.patternClips.find(pattern);
        if(found == track.patternClips.end()) continue;
        for(const auto& clip : found->second) end = std::max(end, clip.startBeat + clip.durationBeats);
    }
    return std::max(beatsPerBarOf(macroSequence), end);
}

double ofxOceanodeTimelineManager::beatsPerBarOf(const ofxOceanodeTimelineSequence& sequence) const {
    // An engine's played copy: its adopted meter. As kept by the primary: the
    // global transport's meter while the timeline follows it, else its own.
    if(isEngine() ? isPlayedSequence(sequence) : followsGlobalTransport(sequence)) return getBeatsPerBar();
    return sequence.play.timeSignatureNumerator * (4.0 / std::max(1, sequence.play.timeSignatureDenominator));
}

ofxOceanodeTimelineSequence ofxOceanodeTimelineManager::reversedMacroTimeline(
        const ofxOceanodeTimelineSequence& macroSequence) const {
    auto mirrored = macroSequence;
    mirrorSequence(mirrored, macroTimelineLength(macroSequence));
    return mirrored;
}

void ofxOceanodeTimelineManager::mirrorSequence(ofxOceanodeTimelineSequence& sequence, double length) const {
    for(auto& track : sequence.tracks)
        for(auto& clip : track.clips) {
            clip.startBeat = length - clip.startBeat - std::max(1.0 / 24.0, clip.durationBeats);
            if(track.isMacroTrack() || track.isMorphTrack) {
                clip.contentOffsetBeats = reversedContentOffset(clip, ofxOceanodeTimelineClipTime::contentOffset(clip));
                clip.reversed = !clip.reversed;
            } else if(!track.isWaveTrack) mirrorClipContent(clip);
        }
}

const ofxOceanodeTimelineManager::PlayedMacro* ofxOceanodeTimelineManager::playedMacroOf(
        const ofxOceanodeTimelineSequence& sequence) const {
    for(const auto& played : playedMacros) if(played.sequence.get() == &sequence) return &played;
    return nullptr;
}

const ofxOceanodeTimelineManager::PlayedMacro* ofxOceanodeTimelineManager::playedMacroAt(const std::string& canvas,
                                                                                         const std::string& timeline,
                                                                                         bool reversed, int pattern) const {
    const PlayedMacro* own = nullptr;
    for(const auto& played : playedMacros) {
        if(played.canvas != canvas || played.timeline != timeline || played.reversed != reversed) continue;
        if(pattern >= 0 && played.pattern == pattern) return &played;
        if(played.pattern < 0 && own == nullptr) {
            own = &played;
            if(pattern < 0) return own;
        }
    }
    return own;
}

// A played track's macroCanvas is absolute ("." the root canvas: copies of
// the root's timelines keep it relative).
const ofxOceanodeTimelineManager::PlayedMacro* ofxOceanodeTimelineManager::playedMacroAt(
        const ofxOceanodeTimelineTrack& track, bool reversed, int pattern) const {
    return playedMacroAt(track.macroCanvas == "." ? std::string() : track.macroCanvas, track.macroTimeline, reversed, pattern);
}

std::vector<ofxOceanodeTimelineSequence*> ofxOceanodeTimelineManager::evaluatedSequences() const {
    std::vector<ofxOceanodeTimelineSequence*> sequences;
    // The primary plays nothing itself: only an engine evaluates sequences.
    if(!isEngine()) return sequences;
    sequences.reserve(playedMacros.size() + 1);
    for(const auto& played : playedMacros) sequences.push_back(played.sequence.get());
    sequences.push_back(const_cast<ofxOceanodeTimelineSequence*>(&playedSequence));
    return sequences;
}

const ofxOceanodeTimelineSequence& ofxOceanodeTimelineManager::sequenceOf(const ofxOceanodeTimelineTrack& track) const {
    const std::less<const ofxOceanodeTimelineTrack*> before;
    auto owns = [&](const ofxOceanodeTimelineSequence& sequence) {
        return !sequence.tracks.empty() && !before(&track, sequence.tracks.data()) &&
               before(&track, sequence.tracks.data() + sequence.tracks.size());
    };
    if(owns(playedSequence)) return playedSequence;
    for(const auto& played : playedMacros) if(owns(*played.sequence)) return *played.sequence;
    for(const auto& timeline : rootTimelines.timelines) if(owns(*timeline)) return *timeline;
    for(const auto& entry : macroSequences)
        for(const auto& timeline : entry.timelines->timelines) if(owns(*timeline)) return *timeline;
    return playedSequence;
}

bool ofxOceanodeTimelineManager::isClipChanceSilenced(const ofxOceanodeTimelineClip& clip) const {
    return ofxOceanodeTimelineClipChanceSilenced(clip, playContext);
}

void ofxOceanodeTimelineManager::invalidateEvaluationIndexes() {
    evaluationIndexesValid = false;
    ++rollRevision;
    ++ofxOceanodeTimelineDensityEdited();   // (the tracks Density touches, and their order, may have changed)
    // (Bindings may have changed: what was missing is looked up again.)
    missingTargets.clear();
    sourceSignatures.clear();
    combinedValues.clear();
    {
        auto& cache = primary != nullptr ? primary->parameterCache : parameterCache;
        for(auto it = cache.begin(); it != cache.end();) {
            if(it->second.parameter == nullptr) it = cache.erase(it); else ++it;
        }
    }
    placedTimelinesValid = false;
    bindingsByPathCache.clear();
    trackByIdCache.clear();
    trackEvaluationIndexes.clear();
    pianoPitchRangesCache.clear();
    pianoInputPriorityCache.clear();
    pianoRoleGroupsCache.clear();
    zeroWhenInactiveBindingsCache.clear();
    continuouslyEvaluatedPathsCache.clear();
    stateCapturePathsCache.clear();
    globalChannelsCache.clear();
    globalChannelsValid = false;
    playback.clearRolls();
    parameterTrackColorCache.clear();
    parameterTrackColorCacheFrame = std::numeric_limits<uint64_t>::max();
}

void ofxOceanodeTimelineManager::rebuildEvaluationIndexes() {
    bindingsByPathCache.clear();
    trackByIdCache.clear();
    trackEvaluationIndexes.clear();
    pianoPitchRangesCache.clear();
    // Roles are rediscovered below; a path no longer routed to a piano lane
    // must lose its lead and its place ahead of the other paths.
    pianoInputPriorityCache.clear();
    pianoRoleGroupsCache.clear();
    zeroWhenInactiveBindingsCache.clear();
    restWhenInactiveCache.clear();
    continuouslyEvaluatedPathsCache.clear();
    stateCapturePathsCache.clear();
    // (Its entries point into the played copies remade below.)
    globalChannelsCache.clear();
    globalChannelsValid = false;
    playback.clearRolls();
    rebuildPlayedMacros();
    const auto sequences = evaluatedSequences();

    size_t bindingCount = 0, trackCount = 0;
    for(const auto* sequence : sequences) {
        trackCount += sequence->tracks.size();
        for(const auto& track : sequence->tracks) bindingCount += track.bindings.size();
    }
    bindingsByPathCache.reserve(bindingCount);
    trackByIdCache.reserve(playedSequence.tracks.size());
    trackEvaluationIndexes.reserve(trackCount);

    // Track ids are per sequence: lookups by id are the main timeline's.
    for(auto& track : playedSequence.tracks) trackByIdCache.emplace(track.id, &track);
    for(auto* sequence : sequences) for(auto& track : sequence->tracks) {
        auto& index = trackEvaluationIndexes[&track];
        index.bindingById.reserve(track.bindings.size());
        index.clipOrder.reserve(track.clips.size());
        for(auto& binding : track.bindings) {
            index.bindingById.emplace(binding.id, &binding);
            bindingsByPathCache[binding.parameterPath].push_back(&binding);
        }
        for(size_t clipIndex = 0; clipIndex < track.clips.size(); ++clipIndex)
            index.clipOrder.emplace(&track.clips[clipIndex], clipIndex);
    }
    // Inside played macro timelines, gates, toggles and steps rest (as a
    // chance-skipped clip's do) wherever no clip of theirs plays.
    for(const auto& played : playedMacros) for(const auto& track : played.sequence->tracks) {
        for(const auto& clip : track.clips) for(const auto& lane : clip.lanes) {
            const bool multiRow = lane.type == ofxOceanodeTimelineLaneType::MultiGate ||
                                  lane.type == ofxOceanodeTimelineLaneType::MultiValue;
            if(!multiRow && lane.type != ofxOceanodeTimelineLaneType::Step) continue;
            const std::string rest = multiRow
                ? joinAutomationValues(std::vector<std::string>(static_cast<size_t>(std::max(1, lane.multiRowCount)), "0"))
                : "0";
            for(const auto& bindingId : lane.bindingIds)
                if(const auto* binding = bindingInTrack(track, bindingId))
                    restWhenInactiveCache.emplace(binding, multiRow ? rest : mapNormalizedLaneValue(lane, *binding, rest));
        }
    }

    // These properties depend only on the timeline structure. Cache them once
    // for the current update instead of rediscovering them for the playhead and
    // again for every scheduler lookahead probe.
    for(const auto* sequence : sequences) for(const auto& track : sequence->tracks) {
        // A Mute Track's gates rest open wherever no block of it plays: outside
        // its clips, stopped, and while it is itself muted (a strip never stays
        // silent because the track that silenced it went quiet).
        if(track.isMuteTrack)
            for(const auto& binding : track.bindings) zeroWhenInactiveBindingsCache.emplace(&binding);
        // An FX Track's copy, muted or soloed out: its dry strip open, its
        // effects' strips closed, its values at rest.
        if(track.fxRole != 0)
            for(const auto& binding : track.bindings) {
                const auto suffix = binding.id.substr(binding.id.rfind('#') + 1);
                if(suffix == "dry") zeroWhenInactiveBindingsCache.emplace(&binding);
                else if(suffix.rfind("fx:", 0) == 0) restWhenInactiveCache.emplace(&binding, "1");
                else restWhenInactiveCache.emplace(&binding, binding.defaultValue);
            }
        if(!isTrackAudible(track)) continue;
        const auto trackIt = trackEvaluationIndexes.find(&track);
        if(trackIt == trackEvaluationIndexes.end()) continue;
        const auto bindingFor = [&](const std::string& bindingId) -> const ofxOceanodeTimelineParameterBinding* {
            const auto bindingIt = trackIt->second.bindingById.find(bindingId);
            return bindingIt == trackIt->second.bindingById.end() ? nullptr : bindingIt->second;
        };
        for(const auto& binding : track.bindings)
            if(binding.hasLiveOverride) continuouslyEvaluatedPathsCache.emplace(binding.parameterPath);
        // In start order: a piano lane's voices follow what the clips before it
        // still sound where it starts (pianoSlotsHeldAtStart).
        std::vector<const ofxOceanodeTimelineClip*> clipsInTime;
        clipsInTime.reserve(track.clips.size());
        for(const auto& clip : track.clips) clipsInTime.push_back(&clip);
        std::stable_sort(clipsInTime.begin(), clipsInTime.end(),
                         [](const auto* a, const auto* b) { return a->startBeat < b->startBeat; });
        for(const auto* clipInTime : clipsInTime) {
            const auto& clip = *clipInTime;
            if(clip.muted) continue;
            for(const auto& lane : clip.lanes) {
                if(!laneAudible(clip, lane)) continue;
                if(ofxOceanodeTimelineIsLfoLane(lane.type)) {
                    // An oscillator changes all the time, like a curve.
                    for(const auto& bindingId : lane.bindingIds)
                        if(const auto* binding = bindingFor(bindingId))
                            continuouslyEvaluatedPathsCache.emplace(binding->parameterPath);
                    continue;
                }
                if(lane.type == ofxOceanodeTimelineLaneType::Curve ||
                   lane.type == ofxOceanodeTimelineLaneType::MultiCurve) {
                    for(const auto& bindingId : lane.bindingIds)
                        if(const auto* binding = bindingFor(bindingId)) {
                            continuouslyEvaluatedPathsCache.emplace(binding->parameterPath);
                            // only Curve lanes capture state
                            if(clip.isStateCapture && lane.type == ofxOceanodeTimelineLaneType::Curve)
                                stateCapturePathsCache.emplace(binding->parameterPath);
                        }
                    continue;
                }
                if(lane.type == ofxOceanodeTimelineLaneType::MultiGate && chordLaneInstrument(track, lane)) {
                    // A Chords lane plays notes, like a piano gate: outside its
                    // clips and while stopped its chords are released.
                    for(const auto& bindingId : lane.bindingIds)
                        if(const auto* binding = bindingFor(bindingId)) zeroWhenInactiveBindingsCache.emplace(binding);
                    continue;
                }
                if(lane.type == ofxOceanodeTimelineLaneType::DrumGrid) {
                    // Pitch is prepared ahead of Gate, both scheduled together;
                    // outside its clips the gate is off and the pitch holds.
                    std::vector<std::string> rolePaths;
                    for(const auto& role : {std::make_pair(&lane.pianoPitchBindingId, 0),
                                           std::make_pair(&lane.drumDurationBindingId, 0),
                                           std::make_pair(&lane.drumFilterBindingId, 0),
                                           std::make_pair(&lane.drumStutterBindingId, 0),
                                           std::make_pair(&lane.pianoGateBindingId, 3)}) {
                        if(const auto* binding = bindingFor(*role.first)) {
                            pianoInputPriorityCache[binding->parameterPath] = role.second;
                            if(!binding->bypass) rolePaths.push_back(binding->parameterPath);
                        }
                    }
                    if(rolePaths.size() > 1) pianoRoleGroupsCache.push_back(std::move(rolePaths));
                    int voices = 0, instrumentVoices = 0;
                    bool kit = false;
                    pianoLaneVoicesAndKit(track, lane, voices, kit, &instrumentVoices);
                    trackIt->second.drumOutputWidth[&lane] = instrumentVoices;
                    if(const auto* binding = bindingFor(lane.pianoGateBindingId))
                        zeroWhenInactiveBindingsCache.emplace(binding);
                    continue;
                }
                if(lane.type != ofxOceanodeTimelineLaneType::PianoRoll) continue;
                // Roles come from the routing, never parameter names. A piano
                // roll may target an arbitrary instrument's published inputs.
                std::vector<std::string> rolePaths;
                for(const auto& role : {std::make_pair(&lane.pianoPitchBindingId, 0),
                                       std::make_pair(&lane.pianoVelocityBindingId, 1),
                                       std::make_pair(&lane.pianoGateBindingId, 3)}) {
                    if(const auto* binding = bindingFor(*role.first)) {
                        pianoInputPriorityCache[binding->parameterPath] = role.second;
                        if(!binding->bypass) rolePaths.push_back(binding->parameterPath);
                    }
                }
                for(const auto& id : lane.expressionIds) {
                    if(const auto* binding = bindingFor(id)) {
                        pianoInputPriorityCache[binding->parameterPath] = 1;
                        if(!binding->bypass) rolePaths.push_back(binding->parameterPath);
                    }
                }
                if(rolePaths.size() > 1) pianoRoleGroupsCache.push_back(std::move(rolePaths));
                auto& voicing = trackIt->second.pianoVoicing[&lane];
                computeLaneVoicing(track, clip, lane, voicing);
                if(followsLiveHarmony(lane, sequence)) voicing.chance = true;
                if(const auto* binding = bindingFor(lane.pianoPitchBindingId); binding != nullptr && !voicing.kit) {
                    auto& range = pianoPitchRangesCache[binding->parameterPath];
                    range.valueType = binding->valueType;
                    range.low = std::min(range.low, static_cast<int>(ofClamp(lane.pianoLowPitch, 0, 127)));
                    range.high = std::max(range.high, static_cast<int>(ofClamp(lane.pianoHighPitch, 0, 127)));
                }
                // Outside its clips the gate is off; pitch and velocity hold
                // (a release still sounding keeps its note and its level).
                if(const auto* binding = bindingFor(lane.pianoGateBindingId))
                    zeroWhenInactiveBindingsCache.emplace(binding);
            }
            // Piano lanes driving the same roles are parts of one instrument.
            // Allocate their notes together so independent bass/melody editors
            // share voices rather than replacing or adding MIDI pitches.
            std::map<std::vector<std::string>, std::vector<const ofxOceanodeTimelineLane*>> parts;
            for(const auto& lane : clip.lanes) {
                if(laneAudible(clip, lane) && lane.type == ofxOceanodeTimelineLaneType::PianoRoll)
                    parts[{lane.pianoPitchBindingId, lane.pianoGateBindingId, lane.pianoVelocityBindingId}].push_back(&lane);
            }
            for(const auto& entry : parts) {
                if(entry.second.size() < 2) continue;
                auto playback = std::make_shared<SharedPianoPlayback>();
                playback->first = entry.second.front();
                playback->lane = *playback->first;
                playback->lane.pianoNotes.clear();
                playback->lane.pianoMonophonic = false;
                std::vector<double> ends;
                // A duplicated lane starts as a copy of its source: a note of
                // another part on the same start and key is the same note, not
                // a second voice. (Within one part, every note is kept.)
                const bool laneChance = std::any_of(entry.second.begin(), entry.second.end(),
                    [](const auto* part) { return part->chance < 1.0f; });
                std::set<std::pair<int64_t, int>> earlierParts;
                for(const auto* part : entry.second) {
                    for(const auto& id:part->expressionIds) {
                        auto& ids=playback->lane.expressionIds;
                        if(std::find(ids.begin(),ids.end(),id)==ids.end())ids.push_back(id);
                    }
                    const auto& local = trackIt->second.pianoVoicing.at(part);
                    std::vector<std::pair<int64_t, int>> thisPart;
                    for(size_t n = 0; n < part->pianoNotes.size(); ++n) {
                        const auto& note = part->pianoNotes[n];
                        const std::pair<int64_t, int> key{std::llround(note.startBeat * 96000.0), note.pitch};
                        if(!laneChance && earlierParts.count(key) > 0) continue;
                        thisPart.push_back(key);
                        playback->lane.pianoNotes.push_back(note);
                        playback->noteLanes.push_back(part);
                        playback->noteIndex.push_back(n);
                        // Preserve per-part mono note stealing before sharing
                        // the instrument's overall voice limit.
                        ends.push_back(local.end[n]);
                    }
                    earlierParts.insert(thisPart.begin(), thisPart.end());
                    trackIt->second.sharedPiano.emplace(part, playback);
                }
                int voices = 0, instrumentVoices = 0;
                bool kit = false;
                pianoLaneVoicesAndKit(track, playback->lane, voices, kit, &instrumentVoices);
                const auto held = pianoSlotsHeldAtStart(track, clip, playback->lane);
                computePianoVoicing(clip, playback->lane, voices, kit, playback->voicing, &ends, nullptr,
                                    held.empty() ? nullptr : &held);
                for(const auto* part : entry.second)
                    if(part->randomDeviates() || part->chance < 1.0f || ofxOceanodeTimelineHasPianoChanceCurve(*part) || !part->relationTrackId.empty() ||
                       ofxOceanodeTimelinePianoToolRerolls(*part) || followsLiveHarmony(*part, sequence))
                        playback->voicing.chance = true;
                playback->voicing.outputWidth = std::max(playback->voicing.width, instrumentVoices);
                playback->voicing.instrument = instrumentVoices > 0;
            }
        }
    }
    automationPathOrderCache.clear();
    automationPathOrderCache.reserve(bindingsByPathCache.size());
    for(const auto& entry : bindingsByPathCache) automationPathOrderCache.push_back(entry.first);
    const auto priority = [this](const std::string& path) {
        const auto it = pianoInputPriorityCache.find(path);
        return it == pianoInputPriorityCache.end() ? 2 : it->second;
    };
    std::sort(automationPathOrderCache.begin(), automationPathOrderCache.end(), [&](const auto& a, const auto& b) {
        const int pa = priority(a), pb = priority(b);
        return pa != pb ? pa < pb : a < b;
    });
    evaluationIndexesValid = true;
    rebuildParameterTrackColorCache();
}

void ofxOceanodeTimelineManager::refreshPlayOffsets() {
    bool changed = false;
    // An engine: the copies it plays. The primary plays nothing, but the
    // editors draw its root canvas's timelines (with paths from the root):
    // their clips take the offset too, so notes and handles show where they
    // sound. (A macro's timeline may be shared by several copies of it, each
    // with its own Step Offset: it is drawn as written.)
    std::vector<ofxOceanodeTimelineSequence*> sequences;
    if(isEngine()) sequences = evaluatedSequences();
    else for(auto& timeline : rootTimelines.timelines) sequences.push_back(timeline.get());
    for(auto* sequence : sequences) {
        if(sequence == nullptr) continue;
        for(auto& track : sequence->tracks) {
            // The notes node: what the first piano lane's gate (or pitch) plays.
            double offset = 0.0;
            bool found = false;
            for(const auto& clip : track.clips) {
                for(const auto& lane : clip.lanes) {
                    if(lane.type != ofxOceanodeTimelineLaneType::PianoRoll) continue;
                    for(const auto* id : {&lane.pianoGateBindingId, &lane.pianoPitchBindingId}) {
                        if(id->empty()) continue;
                        const auto* binding = bindingInTrack(track, *id);
                        auto* parameter = binding == nullptr ? nullptr : findParameterCached(binding->parameterPath);
                        auto* model = parameter == nullptr ? nullptr : parameter->getNodeModel();
                        ofxOceanodeTimelineInstrument instrument;
                        if(model != nullptr && model->getTimelineInstrument(instrument) && std::isfinite(instrument.playOffsetBeats))
                            offset = instrument.playOffsetBeats;
                        found = true;
                        break;
                    }
                    if(found) break;
                }
                if(found) break;
            }
            for(const auto& clip : track.clips)
                if(clip.playOffsetBeats != offset) {
                    clip.playOffsetBeats = offset;
                    changed = true;
                }
        }
    }
    // (The primary's are only drawn: nothing of its own to correct.)
    if(changed && isEngine()) {
        invalidateEvaluationIndexes();
        invalidateSchedule();
    }
}

void ofxOceanodeTimelineManager::pianoLaneVoicesAndKit(const ofxOceanodeTimelineTrack& track,
                                                       const ofxOceanodeTimelineLane& lane,
                                                       int& voices, bool& kit, int* instrumentVoices,
                                                       const std::string& pathsCanvas) const {
    voices = 0;
    kit = false;
    if(instrumentVoices != nullptr) *instrumentVoices = 0;
    const ofxOceanodeTimelineNoteGroup* group = nullptr;
    for(const auto* id : {&lane.pianoGateBindingId, &lane.pianoPitchBindingId, &lane.pianoVelocityBindingId})
        if(group == nullptr) group = findNoteGroupForBinding(track, *id);
    // The instrument the lane plays: the node of its gate (or pitch) parameter,
    // when that node says this parameter is one of its note inputs.
    for(const auto* id : {&lane.pianoGateBindingId, &lane.pianoPitchBindingId}) {
        if(id->empty()) continue;
        const auto* binding = bindingInTrack(track, *id);
        auto* parameter = binding == nullptr ? nullptr
            : findParameterCached(pathsCanvas.empty() ? binding->parameterPath : absolutePathIn(pathsCanvas, binding->parameterPath));
        auto* model = parameter == nullptr ? nullptr : parameter->getNodeModel();
        ofxOceanodeTimelineInstrument instrument;
        if(model == nullptr || !model->getTimelineInstrument(instrument)) continue;
        if(instrument.gate != parameter && instrument.pitch != parameter) continue;
        voices = std::max(0, instrument.voices);
        kit = instrument.kit;
        if(instrumentVoices != nullptr) *instrumentVoices = voices;
        break;
    }
    if(group != nullptr && group->voices > 0) voices = group->voices;
    if(lane.pianoMonophonic && !kit) voices = 1;
}

void ofxOceanodeTimelineManager::computeLaneVoicing(const ofxOceanodeTimelineTrack& track,
                                                    const ofxOceanodeTimelineClip& clip,
                                                    const ofxOceanodeTimelineLane& lane,
                                                    ofxOceanodeTimelinePianoVoicing& out,
                                                    const std::vector<uint8_t>* sounding) const {
    int voices = 0, instrumentVoices = 0;
    bool kit = false;
    pianoLaneVoicesAndKit(track, lane, voices, kit, &instrumentVoices);
    const auto held = pianoSlotsHeldAtStart(track, clip, lane);
    computePianoVoicing(clip, lane, voices, kit, out, nullptr, sounding, held.empty() ? nullptr : &held);
    out.outputWidth = std::max(out.width, instrumentVoices);
    out.instrument = instrumentVoices > 0;
}

std::vector<double> ofxOceanodeTimelineManager::pianoSlotsHeldAtStart(const ofxOceanodeTimelineTrack& track,
                                                                       const ofxOceanodeTimelineClip& clip,
                                                                       const ofxOceanodeTimelineLane& lane) const {
    std::vector<double> held;
    // A repeating clip's voicing serves every repeat, and a rotated one does
    // not start at its first source beat: those keep their own allocation.
    if(lane.pianoGateBindingId.empty() || clip.repeatContent ||
       ofxOceanodeTimelineClipTime::playedOffset(clip) > 0.0) return held;
    const auto trackIt = trackEvaluationIndexes.find(&track);
    if(trackIt == trackEvaluationIndexes.end()) return held;
    const auto& index = trackIt->second;
    constexpr double eps = 1e-6;
    const double start = clip.startBeat;
    const double sourcePerTimeline = 1.0 / std::max(1e-9, ofxOceanodeTimelineClipTime::effectiveStretch(clip));
    for(const auto& earlier : track.clips) {
        if(&earlier == &clip || earlier.muted || earlier.startBeat >= start - eps) continue;
        const double earlierEnd = earlier.startBeat + earlier.durationBeats;
        if(earlierEnd < start - eps) continue;
        const int64_t lastCycle = ofxOceanodeTimelineClipTime::cycleIndex(earlier, earlierEnd - eps);
        for(const auto& other : earlier.lanes) {
            if(other.type != ofxOceanodeTimelineLaneType::PianoRoll || !laneAudible(earlier, other) ||
               other.pianoGateBindingId != lane.pianoGateBindingId) continue;
            const ofxOceanodeTimelinePianoVoicing* voicing = nullptr;
            const std::vector<ofxOceanodeTimelinePianoNote>* notes = &other.pianoNotes;
            if(const auto it = index.sharedPiano.find(&other); it != index.sharedPiano.end() && it->second) {
                voicing = &it->second->voicing;
                notes = &it->second->lane.pianoNotes;
            } else if(const auto it = index.pianoVoicing.find(&other); it != index.pianoVoicing.end())
                voicing = &it->second;
            if(voicing == nullptr || voicing->kit || voicing->slot.size() != notes->size() ||
               voicing->end.size() != notes->size()) continue;
            for(size_t n = 0; n < notes->size(); ++n) {
                const int slot = voicing->slot[n];
                if(slot < 0) continue;
                // Its last play before that clip ends (a repeating clip's last repeat).
                for(int64_t cycle = lastCycle; cycle >= std::max<int64_t>(0, lastCycle - 1); --cycle) {
                    const double opens = ofxOceanodeTimelineClipTime::sourceToTimelineBeat(earlier, (*notes)[n].startBeat, cycle);
                    if(opens >= earlierEnd - eps || opens >= start - eps) continue;
                    const double ends = std::min(earlierEnd,
                        ofxOceanodeTimelineClipTime::sourceToTimelineBeat(earlier, voicing->end[n], cycle));
                    if(ends < start - eps) break;
                    if(held.size() <= static_cast<size_t>(slot))
                        held.resize(slot + 1, -std::numeric_limits<double>::infinity());
                    held[slot] = std::max(held[slot], (ends - start) * sourcePerTimeline);
                    break;
                }
            }
        }
    }
    return held;
}

const ofxOceanodeTimelineManager::PianoRepeatPlayback& ofxOceanodeTimelineManager::repeatPlayback(
        const ofxOceanodeTimelinePlayContext& context,
        const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineClip& clip,
        const ofxOceanodeTimelineLane& lane, const SharedPianoPlayback* shared, int64_t repeat,
        const ofxOceanodeTimelineSequence* sequence) const {
    // (A chance control moved: every roll remembered is of the old value.)
    if(const uint64_t serial = ofxOceanodeTimelineChanceControls::serial(); serial != playback.chanceSerial) {
        playback.clearRolls();
        playback.chanceSerial = serial;
    }
    // The track's chance controls: its notes' chance, and how much its Relations take.
    const auto controls = ofxOceanodeTimelineChanceControls::of(track.channelCanvas, track.channelSource);
    // A shared pool is cached under its first lane; the index rebuild that
    // regroups pools also clears this cache.
    const auto& owner = shared != nullptr && shared->first != nullptr ? *shared->first : lane;
    auto& cached = playback.repeatVoicing[PlayKey{context.instanceKey, owner.id}];
    const uint64_t mutationEpoch = context.epoch();
    const std::pair<uint64_t, int64_t> key{mutationEpoch, repeat};
    if(const auto it = cached.find(key); it != cached.end()) return it->second;
    // A few repeats around the playhead (the frame's and the scheduler's),
    // of the current clip start first.
    while(cached.size() >= 8) {
        auto farthest = cached.begin();
        auto distance = [&](const auto& entry) {
            return entry.first.first != mutationEpoch ? std::numeric_limits<int64_t>::max()
                                                      : std::llabs(entry.first.second - repeat);
        };
        for(auto it = cached.begin(); it != cached.end(); ++it)
            if(distance(*it) > distance(*farthest)) farthest = it;
        cached.erase(farthest);
    }
    const double cycle = static_cast<double>(repeat);
    const double sourceLength = ofxOceanodeTimelineClipTime::sourceDuration(clip);
    // The harmony as it sounds in this pass, for mutation in harmony steps
    // and the notes that follow a harmony drawn as it plays.
    ofxOceanodeTimelineHarmony harmonyScratch;
    const ofxOceanodeTimelineHarmony* harmony = sequence != nullptr
        ? &ofxOceanodeTimelineHarmonyTheory::soundingAt(sequence->harmony, harmonyScratch, ofxOceanodeTimelineHarmonyTheory::rollOf(context))
        : nullptr;
    // Rolls use the notes as written; voices follow the notes as they play.
    // (`notes`: the part's written notes, or this repeat's own when a tool
    // drew another number of them.)
    auto soundingIn = [&](const ofxOceanodeTimelineLane& part, const std::vector<ofxOceanodeTimelinePianoNote>& notes) {
        std::vector<uint8_t> sounding(notes.size());
        if(ofxOceanodeTimelineLaneChanceSilenced(part, context)) return sounding;
        for(size_t n = 0; n < notes.size(); ++n)
            sounding[n] = pianoNoteSounds(mutationEpoch, sequence, track, clip, part, notes[n], repeat,
                                          ofxOceanodeTimelinePianoChanceAt(part, notes[n].startBeat) * controls.chance,
                                          pianoRelationScale(context, sequence, clip, part, repeat, notes[n].startBeat, controls.relation, &track)) ? 1 : 0;
        return sounding;
    };
    // resize: whether this repeat may play another number of notes than
    // written (a lane with voices of its own; a shared pool is indexed by
    // the written notes, so there the written ones play).
    auto mutate = [&](const ofxOceanodeTimelineLane& part, bool& changed, bool resize) {
        ofxOceanodeTimelineLane copy = part;
        copy.pianoNotes = repeatNotes(context, part, repeat, sourceLength, harmony, &clip, followsLiveHarmony(part, sequence));
        if(copy.pianoNotes.size() != part.pianoNotes.size()) {
            if(resize) { changed = true; return copy; }
            copy.pianoNotes = part.pianoNotes;
        }
        for(size_t n = 0; n < copy.pianoNotes.size(); ++n) {
            const auto& before = part.pianoNotes[n];
            const auto& after = copy.pianoNotes[n];
            changed = changed || after.pitch != before.pitch || after.startBeat != before.startBeat ||
                      after.durationBeats != before.durationBeats || after.velocity != before.velocity;
        }
        return copy;
    };
    PianoRepeatPlayback out;
    if(shared == nullptr) {
        out.lane = mutate(lane, out.mutated, true);
        const auto sounding = soundingIn(lane, out.lane.pianoNotes.size() == lane.pianoNotes.size() ? lane.pianoNotes : out.lane.pianoNotes);
        computeLaneVoicing(track, clip, out.mutated ? out.lane : lane, out.voicing, &sounding);
    } else {
        // As the indexes build a shared playback: each part's own stealing
        // first (among its sounding notes), then the instrument's voices.
        const auto& notes = shared->lane.pianoNotes;
        std::vector<uint8_t> sounding(notes.size());
        std::vector<double> ends(notes.size());
        std::unordered_map<const ofxOceanodeTimelineLane*, std::pair<ofxOceanodeTimelineLane, ofxOceanodeTimelinePianoVoicing>> parts;
        out.lane = shared->lane;
        std::set<std::pair<int64_t, int>> earlierParts, thisPart;
        const ofxOceanodeTimelineLane* previousPart = nullptr;
        for(size_t m = 0; m < notes.size(); ++m) {
            const auto* part = shared->noteLanes[m];
            if(part != previousPart) {
                earlierParts.insert(thisPart.begin(), thisPart.end());
                thisPart.clear();
                previousPart = part;
            }
            const bool lanePlays = !ofxOceanodeTimelineLaneChanceSilenced(*part, context);
            const std::pair<int64_t, int> noteKey{std::llround(notes[m].startBeat * 96000.0), notes[m].pitch};
            const bool duplicate = earlierParts.count(noteKey) > 0;
            if(lanePlays) thisPart.insert(noteKey);
            auto [local, created] = parts.try_emplace(part);
            if(created) {
                bool partChanged = false;
                local->second.first = mutate(*part, partChanged, false);
                out.mutated = out.mutated || partChanged;
                const auto partSounding = soundingIn(*part, part->pianoNotes);
                computeLaneVoicing(track, clip, local->second.first, local->second.second, &partSounding);
            }
            out.lane.pianoNotes[m] = local->second.first.pianoNotes[shared->noteIndex[m]];
            sounding[m] = lanePlays && !duplicate &&
                pianoNoteSounds(mutationEpoch, sequence, track, clip, *part, notes[m], repeat,
                                ofxOceanodeTimelinePianoChanceAt(*part, notes[m].startBeat) * controls.chance,
                                pianoRelationScale(context, sequence, clip, *part, repeat, notes[m].startBeat, controls.relation, &track)) ? 1 : 0;
            ends[m] = local->second.second.end[shared->noteIndex[m]];
        }
        int voices = 0, instrumentVoices = 0;
        bool kit = false;
        pianoLaneVoicesAndKit(track, shared->lane, voices, kit, &instrumentVoices);
        const auto held = pianoSlotsHeldAtStart(track, clip, shared->lane);
        computePianoVoicing(clip, out.mutated ? out.lane : shared->lane, voices, kit, out.voicing, &ends, &sounding,
                            held.empty() ? nullptr : &held);
        out.voicing.outputWidth = std::max(out.voicing.width, instrumentVoices);
        out.voicing.instrument = instrumentVoices > 0;
    }
    if(!out.mutated) out.lane = ofxOceanodeTimelineLane();
    out.voicing.chance = true;
    return cached.emplace(key, std::move(out)).first->second;
}

bool ofxOceanodeTimelineManager::pianoRepeatNotes(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                  const std::string& clipId, const std::string& laneId, int64_t repeat,
                                                  std::vector<ofxOceanodeTimelinePianoNote>& out) const {
    // The engine playing that timeline rolls what is heard (its transport's
    // generation and pass, its drift chain): the preview asks it.
    if(auto* engine = const_cast<ofxOceanodeTimelineManager*>(this)->syncedEnginePlaying(sequence))
        return engine->pianoRepeatNotes(trackId, clipId, laneId, repeat, out);
    return pianoRepeatNotesIn(sequence, trackId, clipId, laneId, repeat, out);
}

bool ofxOceanodeTimelineManager::pianoRepeatNotes(const std::string& trackId, const std::string& clipId,
                                                  const std::string& laneId, int64_t repeat,
                                                  std::vector<ofxOceanodeTimelinePianoNote>& out) const {
    if(!isEngine() && !editTarget.timeline.empty()) {
        // Playback is an engine's: the one playing the edit target, current with it.
        auto* self = const_cast<ofxOceanodeTimelineManager*>(this);
        if(auto* engine = self->syncedEngine(editTarget)) return engine->pianoRepeatNotes(trackId, clipId, laneId, repeat, out);
    }
    return pianoRepeatNotesIn(editSequence(), trackId, clipId, laneId, repeat, out);
}

bool ofxOceanodeTimelineManager::pianoRepeatNotesIn(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                    const std::string& clipId, const std::string& laneId, int64_t repeat,
                                                    std::vector<ofxOceanodeTimelinePianoNote>& out,
                                                    const ofxOceanodeTimelinePlayContext* given) const {
    const auto* clip = getClip(sequence, trackId, clipId);
    const auto* lane = getLane(sequence, trackId, clipId, laneId);
    if(clip == nullptr || lane == nullptr || !pianoLaneMutates(*lane, &sequence)) return false;
    const auto& context = given != nullptr ? *given : playContext;
    const double sourceLength = ofxOceanodeTimelineClipTime::sourceDuration(*clip);
    ofxOceanodeTimelineHarmony harmonyScratch;
    out = repeatNotes(context, *lane, repeat, sourceLength,
                      &ofxOceanodeTimelineHarmonyTheory::soundingAt(sequence.harmony, harmonyScratch,
                                                                     ofxOceanodeTimelineHarmonyTheory::rollOf(context)),
                      clip, followsLiveHarmony(*lane, &sequence));
    return true;
}

ofxOceanodeTimelinePlayContext ofxOceanodeTimelineManager::passContext(const ofxOceanodeTimelineSequence& sequence) const {
    TimelineRef ref;
    return refOf(sequence, ref) ? playContextOf(ref) : playContext;
}

bool ofxOceanodeTimelineManager::pianoRepeatPlays(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                  const std::string& clipId, const std::string& laneId, int64_t repeat,
                                                  std::vector<ofxOceanodeTimelinePianoNote>& notes, std::vector<uint8_t>& sounding) const {
    // (Laid out here, for the pass its timeline is in: every roll is a function of the sequence and the pass.)
    const auto context = passContext(sequence);
    return pianoRepeatPlaysIn(sequence, trackId, clipId, laneId, repeat, notes, sounding, &context);
}

bool ofxOceanodeTimelineManager::pianoRepeatPlaysIn(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                    const std::string& clipId, const std::string& laneId, int64_t repeat,
                                                    std::vector<ofxOceanodeTimelinePianoNote>& notes, std::vector<uint8_t>& sounding,
                                                    const ofxOceanodeTimelinePlayContext* given, std::vector<uint8_t>* swells,
                                                    std::vector<std::pair<int, std::string>>* why) const {
    const auto* track = getTrack(sequence, trackId);
    const auto* clip = getClip(sequence, trackId, clipId);
    const auto* lane = getLane(sequence, trackId, clipId, laneId);
    if(track == nullptr || clip == nullptr || lane == nullptr || lane->type != ofxOceanodeTimelineLaneType::PianoRoll) return false;
    const auto& context = given != nullptr ? *given : playContext;
    bool rolls = pianoRepeatNotesIn(sequence, trackId, clipId, laneId, repeat, notes, &context);
    if(!rolls) notes = lane->pianoNotes;
    sounding.assign(notes.size(), 1);
    if(swells != nullptr) swells->assign(notes.size(), 1);
    if(why != nullptr) why->assign(notes.size(), {0, std::string()});
    bool clipByDensity = false;
    if(clip->muted || ofxOceanodeTimelineClipSilenced(&sequence, *track, *clip, context, &clipByDensity) || ofxOceanodeTimelineLaneChanceSilenced(*lane, context)) {
        std::fill(sounding.begin(), sounding.end(), 0);
        // (its clip, or the lane, did not play: by its chance, or held back by Density)
        if(why != nullptr) why->assign(notes.size(), {clipByDensity ? 5 : 2, std::string()});
        return true;
    }
    // (As repeatPlayback rolls them: from the notes as written, or this
    // repeat's own when a tool drew another number of them.)
    const auto controls = ofxOceanodeTimelineChanceControls::of(track->channelCanvas, track->channelSource);
    const auto& rolled = notes.size() == lane->pianoNotes.size() ? lane->pianoNotes : notes;
    const uint64_t epoch = context.epoch();
    for(size_t n = 0; n < rolled.size(); ++n) {
        bool byDensity = false, bySilence = false;
        sounding[n] = pianoNoteSounds(epoch, &sequence, *track, *clip, *lane, rolled[n], repeat,
                                      ofxOceanodeTimelinePianoChanceAt(*lane, rolled[n].startBeat) * controls.chance,
                                      pianoRelationScale(context, &sequence, *clip, *lane, repeat, rolled[n].startBeat, controls.relation, track),
                                      &byDensity, &bySilence) ? 1 : 0;
        rolls = rolls || sounding[n] == 0;
        if(why != nullptr && sounding[n] == 0) {
            // Why not: Density (the note passed everything else), a Turn, then its phrase, then another track,
            // else its own chance.
            auto& reason = (*why)[n];
            reason.first = bySilence ? 6 : byDensity ? 5 : 1;
            const double beat = ofxOceanodeTimelineClipTime::sourceToTimelineBeat(*clip, rolled[n].startBeat, repeat);
            if(reason.first == 1 && pianoPhraseThinned(context, sequence, *track, *clip, beat)) reason.first = 5;
            if(reason.first == 1) for(const auto& turn : sequence.turns.regions) {
                if(turn.mixerSolo || beat < turn.startBeat - 1e-9 || beat >= turn.startBeat + turn.durationBeats - 1e-9 || !turn.lists(track->id)) continue;
                const auto winners = turnWinnersIn(context, sequence, turn, beat);
                if(!winners.empty() && std::find(winners.begin(), winners.end(), track->id) == winners.end()) { reason = {3, winners.front()}; break; }
            }
            static const ofxOceanodeTimelineLane none;
            if(reason.first == 1 && track->gatesPhrases() && pianoClipHeldBack(context, sequence, *track, *clip, beat)) {
                std::string who;
                const float leaves = pianoRelationScale(context, &sequence, *clip, none, repeat, rolled[n].startBeat, controls.relation, track, 0, 1, nullptr, &who);
                reason = leaves < 1.0f && !who.empty() ? std::make_pair(4, who) : std::make_pair(2, std::string());
            } else if(reason.first == 1) {
                std::string who;
                const float leaves = pianoRelationScale(context, &sequence, *clip, *lane, repeat, rolled[n].startBeat, controls.relation, track, 0, 3, nullptr, &who);
                // (the other track is why when the note would have passed its own chance)
                if(!who.empty() && leaves < 1.0f &&
                   (leaves <= 0.0f || pianoProbabilityPasses(rolled[n], static_cast<double>(repeat), lane->probabilitySeed, epoch,
                                                             ofxOceanodeTimelinePianoChanceAt(*lane, rolled[n].startBeat) * controls.chance)))
                    reason = {4, who};
            }
        }
        if(swells != nullptr && lane->pianoShapeKind != 0)
            (*swells)[n] = pianoShapeSwells(*lane, notes[n].startBeat, static_cast<double>(repeat), epoch,
                                            ofxOceanodeTimelineChanceControls::noteLane(lane->id) *
                                            pianoRelationScale(context, &sequence, *clip, *lane, repeat, notes[n].startBeat, controls.relation, track, 0, 2)) ? 1 : 0;
    }
    return rolls;
}

const std::vector<ofxOceanodeTimelineManager::PianoPassNote>& ofxOceanodeTimelineManager::pianoPassNotes(
        const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineClip& clip,
        const ofxOceanodeTimelineLane& lane, int64_t repeat) const {
    const auto context = passContext(sequence);
    // (Edits clear what playback remembers, these with it; a chance control that moved does too.)
    if(const uint64_t serial = ofxOceanodeTimelineChanceControls::serial(); serial != playback.chanceSerial) {
        playback.clearRolls();
        playback.chanceSerial = serial;
    }
    auto& kept = playback.passNotes[PlayKey{static_cast<uint64_t>(repeat) + 0x5A55ULL, lane.id}];
    const uint64_t stamp = context.epoch() * 0x9e3779b97f4a7c15ULL + 1ULL;
    if(kept.stamp == stamp) return kept.notes;
    kept.stamp = stamp;
    kept.notes.clear();
    std::vector<ofxOceanodeTimelinePianoNote> notes;
    std::vector<uint8_t> sounding, swells;
    std::vector<std::pair<int, std::string>> why;
    pianoRepeatPlaysIn(sequence, track.id, clip.id, lane.id, repeat, notes, sounding, &context, &swells, &why);
    const bool audible = isTrackAudible(track);
    kept.notes.reserve(notes.size());
    for(size_t n = 0; n < notes.size(); ++n) {
        PianoPassNote played{notes[n], audible && n < sounding.size() && sounding[n] != 0, n >= swells.size() || swells[n] != 0};
        if(!played.sounds && n < why.size()) { played.why = why[n].first; played.by = why[n].second; }
        kept.notes.push_back(std::move(played));
    }
    return kept.notes;
}

uint64_t ofxOceanodeTimelineManager::rollStamp() const {
    return rollRevision * 0x9e3779b97f4a7c15ULL ^ ofxOceanodeTimelineChanceControls::serial() * 0xd6e8feb86659fd93ULL;
}

ofxOceanodeTimelineManager::DialogueStatistics ofxOceanodeTimelineManager::dialogueStatistics(const ofxOceanodeTimelineSequence& sequence,
                                                                                            int passes) const {
    DialogueStatistics out;
    std::vector<const ofxOceanodeTimelineTrack*> tracks;
    double end = 0.0;
    for(const auto& track : sequence.tracks) {
        bool notes = false;
        for(const auto& clip : track.clips) {
            const bool piano = std::any_of(clip.lanes.begin(), clip.lanes.end(), [](const auto& lane) { return ofxOceanodeTimelineLaneUsesNoteRoles(lane.type); });
            notes = notes || piano;
            if(piano) end = std::max(end, clip.startBeat + clip.durationBeats);
        }
        if(notes) tracks.push_back(&track);
    }
    const size_t n = tracks.size();
    if(n == 0 || end <= 0.0) return out;
    passes = std::clamp(passes, 1, 256);
    constexpr double grid = 0.25;
    const size_t cells = static_cast<size_t>(std::min(40000.0, std::ceil(end / grid)));
    std::vector<double> alone(n, 0.0), both(n * n, 0.0), started(n, 0.0);
    std::vector<std::vector<uint8_t>> sounds(n, std::vector<uint8_t>(cells));
    auto context = passContext(sequence);
    std::vector<ofxOceanodeTimelinePianoNote> notes;
    std::vector<uint8_t> sounding;
    std::vector<DrumPassHit> hits;
    for(int pass = 0; pass < passes; ++pass) {
        context.pass += 1;   // (the passes to come)
        for(size_t t = 0; t < n; ++t) {
            auto& row = sounds[t];
            std::fill(row.begin(), row.end(), 0);
            const auto& track = *tracks[t];
            if(!isTrackAudible(track)) continue;
            for(const auto& clip : track.clips) {
                const int repeats = clip.repeatContent ? std::max(1, static_cast<int>(std::ceil(clip.durationBeats / std::max(1e-6, ofxOceanodeTimelineClipTime::cycleDuration(clip))))) : 1;
                for(const auto& lane : clip.lanes) {
                    if(!ofxOceanodeTimelineLaneUsesNoteRoles(lane.type) || lane.muted) continue;
                    for(int repeat = 0; repeat < std::min(repeats, 512); ++repeat) {
                        if(lane.type == ofxOceanodeTimelineLaneType::DrumGrid) {
                            // (a Drum Grid's hits, each for the span it occupies)
                            drumHitsIn(context, sequence, track, clip, lane, repeat, hits);
                            for(const auto& hit : hits) {
                                if(!hit.sounds) continue;
                                started[t] += 1.0;
                                const double from = ofxOceanodeTimelineClipTime::sourceToTimelineBeat(clip, hit.start, repeat);
                                const double to = std::min(clip.startBeat + clip.durationBeats,
                                                           ofxOceanodeTimelineClipTime::sourceToTimelineBeat(clip, hit.start + hit.length, repeat));
                                if(from >= clip.startBeat + clip.durationBeats - 1e-9) continue;
                                const size_t first = static_cast<size_t>(std::max(0.0, std::floor(from / grid)));
                                for(size_t cell = first; cell < cells && cell * grid < to - 1e-9; ++cell) row[cell] = 1;
                            }
                            continue;
                        }
                        pianoRepeatPlaysIn(sequence, track.id, clip.id, lane.id, repeat, notes, sounding, &context);
                        for(size_t k = 0; k < notes.size(); ++k) {
                            if(k >= sounding.size() || !sounding[k] || notes[k].slide) continue;
                            started[t] += 1.0;
                            const double from = ofxOceanodeTimelineClipTime::sourceToTimelineBeat(clip, notes[k].startBeat, repeat);
                            const double to = std::min(clip.startBeat + clip.durationBeats,
                                                       ofxOceanodeTimelineClipTime::sourceToTimelineBeat(clip, notes[k].startBeat + notes[k].durationBeats, repeat));
                            const size_t first = static_cast<size_t>(std::max(0.0, std::floor(from / grid)));
                            for(size_t cell = first; cell < cells && cell * grid < to - 1e-9; ++cell) row[cell] = 1;
                        }
                    }
                }
            }
        }
        for(size_t cell = 0; cell < cells; ++cell)
            for(size_t a = 0; a < n; ++a) {
                if(!sounds[a][cell]) continue;
                alone[a] += 1.0;
                for(size_t b = a + 1; b < n; ++b) if(sounds[b][cell]) { both[a * n + b] += 1.0; both[b * n + a] += 1.0; }
            }
    }
    const double total = static_cast<double>(cells) * passes;
    out.passes = passes;
    out.share.resize(n); out.together.assign(n * n, 1.0f); out.notes.resize(n);
    for(size_t a = 0; a < n; ++a) out.notes[a] = static_cast<float>(started[a] / passes);
    for(size_t a = 0; a < n; ++a) { out.trackIds.push_back(tracks[a]->id); out.share[a] = static_cast<float>(alone[a] / total); }
    for(size_t a = 0; a < n; ++a)
        for(size_t b = 0; b < n; ++b) {
            if(a == b) continue;
            const double expected = (alone[a] / total) * (alone[b] / total);
            out.together[a * n + b] = expected > 1e-9 ? static_cast<float>((both[a * n + b] / total) / expected) : -1.0f;   // (-1: one of them never sounds)
        }
    // (These rolls were for other passes: the pass on show is laid out again when asked.)
    playback.clearRolls();
    return out;
}

bool ofxOceanodeTimelineManager::drumTrackInDialogue(const ofxOceanodeTimelineSequence* sequence, const ofxOceanodeTimelineTrack& track) const {
    if(sequence == nullptr) return false;
    if(!track.relations.empty() || track.gatesPhrases() || ofxOceanodeTimelineDensityRollsNotes(sequence, track)) return true;
    if(ofxOceanodeTimelineChanceControls::of(track.channelCanvas, track.channelSource).chance < 1.0f) return true;
    return std::any_of(sequence->turns.regions.begin(), sequence->turns.regions.end(), [&](const auto& turn) { return turn.lists(track.id); });
}

bool ofxOceanodeTimelineManager::drumHitSounds(const ofxOceanodeTimelinePlayContext& context, const ofxOceanodeTimelineSequence& sequence,
                                               const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineClip& clip,
                                               const ofxOceanodeTimelineLane& lane, const ofxOceanodeTimelineDrumRow& row,
                                               const ofxOceanodeTimelineDrumStep& step, int64_t repeat, int64_t cycle, double startBeat,
                                               int depth, const RelationAsk* ask, bool reading, bool* byDensity, bool* bySilence) const {
    const uint64_t epoch = context.epoch();
    const auto controls = ofxOceanodeTimelineChanceControls::of(track.channelCanvas, track.channelSource);
    // (Its own probability, where the lane rolls them at all.)
    auto written = step;
    if(!(lane.probabilityEnabled && lane.behavior != "Always")) written.probability = 1.0f;
    const double beat = ofxOceanodeTimelineClipTime::sourceToTimelineBeat(clip, startBeat, repeat);
    // (The Dialogue's Silence first: in a window that won, nothing starts.)
    if(sequence.turns.silence.on() && sequence.turns.silence.holds(track.id, beat, epoch)) {
        if(bySilence != nullptr) *bySilence = true;
        return false;
    }
    // Read by another track (pianoLevelAt): a hit that starts on the very beat a track up the chain of askers
    // is being decided at, on this same track, waits for it. The higher track goes first.
    bool tie = false;
    if(reading && ask != nullptr && (!track.relations.empty() || track.gatesPhrases()))
        for(const auto* up = ask; up != nullptr && !tie; up = up->parent)
            tie = up->track != nullptr && up->track->id == track.id && std::abs(up->beat - beat) < 1e-6;
    if(tie) {
        ++playback.relationTies;
        auto orderOf = [&](const ofxOceanodeTimelineTrack* other) {
            for(size_t n = 0; n < sequence.tracks.size(); ++n) if(sequence.tracks[n].id == other->id) return n;
            return sequence.tracks.size();
        };
        if(ask->track != nullptr && orderOf(&track) > orderOf(ask->track)) return false;
    }
    // What Relations, Turns and its phrase leave of it, as a note's.
    const float relation = !reading ? pianoRelationScale(context, &sequence, clip, lane, repeat, startBeat, controls.relation, &track)
                         : !tie && depth < kRelationDepth ? pianoRelationScale(context, &sequence, clip, lane, repeat, startBeat, controls.relation, &track, depth + 1, 0, ask)
                         : 1.0f;
    const float own = controls.chance;
    const bool plays = ofxOceanodeTimelineDrumGrid::probabilityPasses(lane, written, row.slot, cycle, epoch, own * relation);
    // The timeline's Density, as for a note (pianoNoteSounds): one draw of the hit's own, shared by a chance group.
    if(sequence.turns.density.neutral()) return plays;
    const float density = ofxOceanodeTimelineDensityFor(sequence, track, beat, 0);
    if(density == 1.0f) return plays;
    uint64_t identity = std::hash<std::string>{}(lane.id) ^ static_cast<uint64_t>(cycle) * 0x2545f4914f6cdd1dULL;
    if(step.chanceGroup > 0) identity ^= (static_cast<uint64_t>(step.chanceGroup) + 0x4000ULL) * 0xbf58476d1ce4e5b9ULL;
    else identity ^= static_cast<uint64_t>(std::llround(step.beat * 960.0)) * 0xbf58476d1ce4e5b9ULL ^ (static_cast<uint64_t>(row.slot) + 1ULL) * 0x94d049bb133111ebULL;
    const float draw = ofxOceanodeTimelineDensityDraw(identity, epoch);
    if(density < 1.0f) {
        if(!plays || draw < density) return plays;
        if(byDensity != nullptr) *byDensity = true;
        return false;
    }
    if(plays || draw >= density - 1.0f || own <= 0.0f || written.probability <= 0.0f) return plays;
    written.probability = 1.0f;
    return ofxOceanodeTimelineDrumGrid::probabilityPasses(lane, written, row.slot, cycle, epoch, relation);
}

const std::vector<ofxOceanodeTimelineManager::DrumPassHit>& ofxOceanodeTimelineManager::drumPassHits(
        const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineClip& clip,
        const ofxOceanodeTimelineLane& lane, int64_t repeat) const {
    const auto context = passContext(sequence);
    if(const uint64_t serial = ofxOceanodeTimelineChanceControls::serial(); serial != playback.chanceSerial) {
        playback.clearRolls();
        playback.chanceSerial = serial;
    }
    auto& kept = playback.passHits[PlayKey{static_cast<uint64_t>(repeat) + 0xD5A55ULL, lane.id}];
    const uint64_t stamp = context.epoch() * 0x9e3779b97f4a7c15ULL + 1ULL;
    if(kept.stamp == stamp) return kept.hits;
    kept.stamp = stamp;
    drumHitsIn(context, sequence, track, clip, lane, repeat, kept.hits);
    return kept.hits;
}

void ofxOceanodeTimelineManager::drumHitsIn(const ofxOceanodeTimelinePlayContext& context, const ofxOceanodeTimelineSequence& sequence,
                                            const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineClip& clip,
                                            const ofxOceanodeTimelineLane& lane, int64_t repeat, std::vector<DrumPassHit>& out) const {
    out.clear();
    if(lane.type != ofxOceanodeTimelineLaneType::DrumGrid) return;
    const uint64_t epoch = context.epoch();
    const double content = ofxOceanodeTimelineClipTime::sourceDuration(clip);
    const bool audible = isTrackAudible(track);
    bool clipByDensity = false;
    const bool clipOut = clip.muted || ofxOceanodeTimelineClipSilenced(&sequence, track, clip, context, &clipByDensity) ||
                         ofxOceanodeTimelineLaneChanceSilenced(lane, context);
    const bool decided = drumTrackInDialogue(&sequence, track);
    const bool rolls = lane.probabilityEnabled && lane.behavior != "Always";
    const auto controls = ofxOceanodeTimelineChanceControls::of(track.channelCanvas, track.channelSource);
    // (Copied: asking about a hit may ask a generator for another repeat's rows.)
    const std::vector<ofxOceanodeTimelineDrumRow> rows = ofxOceanodeTimelineDrumRowsPlayed(lane, repeat, epoch, content);
    std::vector<ofxOceanodeTimelineDrumGrid::WrittenHit> written;
    for(size_t r = 0; r < rows.size(); ++r) {
        const auto& row = rows[r];
        written.clear();
        ofxOceanodeTimelineDrumGrid::writtenHits(lane, row, repeat, content, written);
        const bool rowPlays = ofxOceanodeTimelineDrumGrid::rowAudible(lane, row);
        for(const auto& at : written) {
            const auto& step = row.steps[static_cast<size_t>(at.step)];
            DrumPassHit hit;
            hit.row = static_cast<int>(r); hit.slot = row.slot; hit.step = at.step; hit.pattern = at.pattern; hit.start = at.start;
            hit.length = std::max(1.0 / 96.0, step.length); hit.velocity = step.velocity;
            if(clipOut) { hit.sounds = false; hit.why = clip.muted ? 0 : clipByDensity ? 5 : 2; out.push_back(std::move(hit)); continue; }
            if(!decided) {
                hit.sounds = !rolls || ofxOceanodeTimelineDrumGrid::probabilityPasses(lane, step, row.slot, at.cycle, epoch);
                if(!hit.sounds) hit.why = 1;
            } else {
                bool byDensity = false, bySilence = false;
                hit.sounds = drumHitSounds(context, sequence, track, clip, lane, row, step, repeat, at.cycle, at.start, 0, nullptr, false, &byDensity, &bySilence);
                if(!hit.sounds) {
                    // Why not, as for a note (pianoRepeatPlaysIn): Silence, Density, a Turn, its phrase, another track, else its own chance.
                    hit.why = bySilence ? 6 : byDensity ? 5 : 1;
                    const double beat = ofxOceanodeTimelineClipTime::sourceToTimelineBeat(clip, at.start, repeat);
                    if(hit.why == 1 && pianoPhraseThinned(context, sequence, track, clip, beat)) hit.why = 5;
                    if(hit.why == 1) for(const auto& turn : sequence.turns.regions) {
                        if(turn.mixerSolo || beat < turn.startBeat - 1e-9 || beat >= turn.startBeat + turn.durationBeats - 1e-9 || !turn.lists(track.id)) continue;
                        const auto winners = turnWinnersIn(context, sequence, turn, beat);
                        if(!winners.empty() && std::find(winners.begin(), winners.end(), track.id) == winners.end()) { hit.why = 3; hit.by = winners.front(); break; }
                    }
                    static const ofxOceanodeTimelineLane none;
                    if(hit.why == 1 && track.gatesPhrases() && pianoClipHeldBack(context, sequence, track, clip, beat)) {
                        std::string who;
                        const float leaves = pianoRelationScale(context, &sequence, clip, none, repeat, at.start, controls.relation, &track, 0, 1, nullptr, &who);
                        if(leaves < 1.0f && !who.empty()) { hit.why = 4; hit.by = who; } else hit.why = 2;
                    } else if(hit.why == 1) {
                        std::string who;
                        const float leaves = pianoRelationScale(context, &sequence, clip, lane, repeat, at.start, controls.relation, &track, 0, 3, nullptr, &who);
                        auto alone = step;
                        if(!rolls) alone.probability = 1.0f;
                        // (the other track is why when the hit would have passed its own chance)
                        if(!who.empty() && leaves < 1.0f &&
                           (leaves <= 0.0f || ofxOceanodeTimelineDrumGrid::probabilityPasses(lane, alone, row.slot, at.cycle, epoch, controls.chance))) { hit.why = 4; hit.by = who; }
                    }
                }
            }
            if(!rowPlays || !audible) { hit.sounds = false; hit.why = 0; hit.by.clear(); }
            out.push_back(std::move(hit));
        }
    }
}

bool ofxOceanodeTimelineManager::waveClipHeldBack(const ofxOceanodeTimelinePlayContext& context, const ofxOceanodeTimelineSequence& sequence,
                                                  const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineClip& clip, bool* byDensity,
                                                  bool* bySilence) const {
    // (The Dialogue's Silence: a clip does not start inside a window that won; one begun before plays on.)
    if(sequence.turns.silence.on() && sequence.turns.silence.holds(track.id, clip.startBeat, context.epoch())) {
        if(bySilence != nullptr) *bySilence = true;
        return true;
    }
    // One decision for the clip, where it starts: its own chance as the timeline's Density leaves it, the
    // Turns that list its track, then its track's Relations (one roll for the clip, as a piano track's
    // Relations on the whole phrase). Without Density, Turns or Relations: its chance, as before.
    if(ofxOceanodeTimelineClipSilenced(&sequence, track, clip, context, byDensity)) return true;
    if(!sequence.turns.regions.empty() && turnsHoldBack(context, sequence, track, clip.startBeat)) return true;
    return track.gatesPhrases() && pianoClipHeldBack(context, sequence, track, clip, clip.startBeat);
}

bool ofxOceanodeTimelineManager::clipPlaysInPass(const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTrack& track,
                                                 const ofxOceanodeTimelineClip& clip, bool* byDensity, bool* bySilence) const {
    const auto context = passContext(sequence);
    if(byDensity != nullptr) *byDensity = false;
    if(bySilence != nullptr) *bySilence = false;
    if(track.isWaveTrack) return !clip.muted && !waveClipHeldBack(context, sequence, track, clip, byDensity, bySilence);
    if(clip.muted || ofxOceanodeTimelineClipSilenced(&sequence, track, clip, context, byDensity)) return false;
    if(track.ownPhrases() || !track.gatesPhrases()) return true;   // (its own phrases show inside the clip)
    const bool piano = std::any_of(clip.lanes.begin(), clip.lanes.end(), [](const auto& lane) { return ofxOceanodeTimelineLaneUsesNoteRoles(lane.type); });
    return !piano || !pianoClipHeldBack(context, sequence, track, clip, clip.startBeat);
}

std::vector<ofxOceanodeTimelineManager::PassPhrase> ofxOceanodeTimelineManager::trackPhrasesInPass(
        const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineClip& clip) const {
    std::vector<PassPhrase> phrases;
    if(!track.ownPhrases()) return phrases;
    const auto context = passContext(sequence);
    const double end = clip.startBeat + clip.durationBeats;
    for(double beat = clip.startBeat; beat < end - 1e-9 && phrases.size() < 4096;) {
        const auto phrase = pianoPhraseAt(context, track, clip, beat);
        if(phrase.end <= beat + 1e-9) break;
        phrases.push_back({phrase.start, phrase.end, !pianoClipHeldBack(context, sequence, track, clip, beat)});
        beat = phrase.end;
    }
    return phrases;
}

bool ofxOceanodeTimelineManager::setTrackRelation(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                  const std::string& sourceId, int mode) {
    auto* track = getTrack(sequence, trackId);
    if(track == nullptr || sourceId.empty() || sourceId == trackId) return false;
    const auto found = std::find_if(track->relations.begin(), track->relations.end(), [&](const auto& relation) { return relation.trackId == sourceId; });
    if(mode < 0) {
        if(found == track->relations.end()) return false;
        track->relations.erase(std::remove_if(track->relations.begin(), track->relations.end(), [&](const auto& relation) { return relation.trackId == sourceId; }),
                               track->relations.end());
    } else {
        const auto* source = getTrack(sequence, sourceId);
        if(source == nullptr) return false;   // (the other track may hold one with this track too: see RelationAsk)
        mode = std::clamp(mode, 0, 2);
        if(found != track->relations.end()) {
            if(found->mode == mode) return false;
            for(auto& relation : track->relations) if(relation.trackId == sourceId) relation.mode = mode;
        } else {
            ofxOceanodeTimelineTrack::Relation relation;
            relation.trackId = sourceId;
            relation.mode = mode;
            track->relations.push_back(relation);
        }
    }
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return true;
}

bool ofxOceanodeTimelineManager::setTrackRelationReads(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                       const std::string& sourceId, int reads, int which) {
    auto* track = getTrack(sequence, trackId);
    if(track == nullptr) return false;
    int seen = 0;
    const auto found = std::find_if(track->relations.begin(), track->relations.end(), [&](const auto& relation) { return relation.trackId == sourceId && seen++ == which; });
    reads = std::clamp(reads, 0, 2);
    if(found == track->relations.end() || found->reads == reads) return false;
    found->reads = reads;
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return true;
}

bool ofxOceanodeTimelineManager::setTrackRelationActs(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                      const std::string& sourceId, int acts, int which) {
    auto* track = getTrack(sequence, trackId);
    if(track == nullptr) return false;
    int seen = 0;
    const auto found = std::find_if(track->relations.begin(), track->relations.end(), [&](const auto& relation) { return relation.trackId == sourceId && seen++ == which; });
    acts = std::clamp(acts, 0, 2);
    if(found == track->relations.end() || found->acts == acts) return false;
    found->acts = acts;
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return true;
}

bool ofxOceanodeTimelineManager::addTrackRelationReading(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                         const std::string& sourceId) {
    auto* track = getTrack(sequence, trackId);
    if(track == nullptr) return false;
    const auto first = std::find_if(track->relations.begin(), track->relations.end(), [&](const auto& relation) { return relation.trackId == sourceId; });
    const auto count = std::count_if(track->relations.begin(), track->relations.end(), [&](const auto& relation) { return relation.trackId == sourceId; });
    if(first == track->relations.end() || count >= 3) return false;
    auto added = *first;
    // (the first thing the others do not read yet)
    for(int reads = 0; reads < 3; ++reads)
        if(std::none_of(track->relations.begin(), track->relations.end(), [&](const auto& relation) { return relation.trackId == sourceId && relation.reads == reads; })) {
            added.reads = reads;
            break;
        }
    track->relations.insert(std::next(first, count), added);   // (they are kept together, in the order they were added)
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return true;
}

bool ofxOceanodeTimelineManager::removeTrackRelationReading(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                            const std::string& sourceId, int which) {
    auto* track = getTrack(sequence, trackId);
    if(track == nullptr) return false;
    int seen = 0;
    const auto found = std::find_if(track->relations.begin(), track->relations.end(), [&](const auto& relation) { return relation.trackId == sourceId && seen++ == which; });
    if(found == track->relations.end()) return false;
    track->relations.erase(found);
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return true;
}

float ofxOceanodeTimelineManager::pianoTrackLevel(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId, double beat) const {
    const auto* track = getTrack(sequence, trackId);
    return track == nullptr ? 0.0f : pianoLevelAt(playContext, sequence, *track, beat);
}

bool ofxOceanodeTimelineManager::setTrackRelationRange(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                       const std::string& sourceId, float amount, float low, float high, int which) {
    auto* track = getTrack(sequence, trackId);
    if(track == nullptr) return false;
    int seen = 0;
    const auto found = std::find_if(track->relations.begin(), track->relations.end(), [&](const auto& relation) { return relation.trackId == sourceId && seen++ == which; });
    if(found == track->relations.end()) return false;
    amount = ofClamp(amount, 0.0f, 1.0f); low = ofClamp(low, 0.0f, 1.0f); high = ofClamp(high, low, 1.0f);
    if(found->amount == amount && found->low == low && found->high == high) return false;
    found->amount = amount; found->low = low; found->high = high;
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return true;
}

float ofxOceanodeTimelineManager::pianoLevelAt(const ofxOceanodeTimelinePlayContext& context,
                                                const ofxOceanodeTimelineSequence& sequence,
                                                const ofxOceanodeTimelineTrack& track, double beat, int depth, bool held,
                                                const RelationAsk* ask) const {
    constexpr double eps = 1e-9;
    const uint64_t epoch = context.epoch();
    auto orderOf = [&](const ofxOceanodeTimelineTrack* other) {
        for(size_t n = 0; n < sequence.tracks.size(); ++n) if(&sequence.tracks[n] == other || sequence.tracks[n].id == other->id) return n;
        return sequence.tracks.size();
    };
    if(const uint64_t serial = ofxOceanodeTimelineChanceControls::serial(); serial != playback.chanceSerial) {
        playback.clearRolls();
        playback.chanceSerial = serial;
    }
    const auto trackControls = ofxOceanodeTimelineChanceControls::of(track.channelCanvas, track.channelSource);   // (its own chance controls)
    const float trackChance = trackControls.chance;
    float level = 0.0f;
    // (A track that is muted, or silenced by another's solo, is not there for the tracks that read it.)
    if(!isTrackAudible(track)) return level;
    for(const auto& clip : track.clips) {
        if(clip.muted || beat < clip.startBeat - eps || beat >= clip.startBeat + clip.durationBeats - eps) continue;
        if(ofxOceanodeTimelineClipSilenced(&sequence, track, clip, context)) continue;
        const int64_t repeat = ofxOceanodeTimelineClipTime::cycleIndex(clip, beat);
        const double at = ofxOceanodeTimelineClipTime::timelineToSourceBeat(clip, beat);
        for(const auto& lane : clip.lanes) {
            if(!ofxOceanodeTimelineLaneUsesNoteRoles(lane.type) || lane.muted || ofxOceanodeTimelineLaneChanceSilenced(lane, context)) continue;
            if(lane.type == ofxOceanodeTimelineLaneType::DrumGrid) {
                // A Drum Grid: the loudest velocity of the hits sounding there, each for the span it occupies
                // (a ratchet's sub-hits fill it), as they play in this pass.
                const double content = ofxOceanodeTimelineClipTime::sourceDuration(clip);
                const bool decided = drumTrackInDialogue(&sequence, track);
                const ofxOceanodeTimelineDrumGrid::HitGate decides = [&](const ofxOceanodeTimelineDrumRow& row, const ofxOceanodeTimelineDrumStep& step,
                                                                         int64_t hitRepeat, int64_t hitCycle, double start) {
                    return drumHitSounds(context, sequence, track, clip, lane, row, step, hitRepeat, hitCycle, start, depth, ask, true);
                };
                std::vector<ofxOceanodeTimelineDrumHit> hits;
                // (copied: deciding a hit may read another grid)
                const std::vector<ofxOceanodeTimelineDrumRow> rows = ofxOceanodeTimelineDrumRowsPlayed(lane, repeat, epoch, content);
                for(const auto& row : rows) {
                    if(!ofxOceanodeTimelineDrumGrid::rowAudible(lane, row)) continue;
                    double reach = 0.0;
                    for(const auto& step : row.steps) reach = std::max(reach, step.length);
                    hits.clear();
                    ofxOceanodeTimelineDrumGrid::rowHits(lane, row, at - reach - 0.75 * lane.drumSwingBeats - 1e-6, at, repeat, content, 0.0, epoch, hits,
                                                         decided ? &decides : nullptr);
                    for(const auto& hit : hits) {
                        if(hit.step < 0 || hit.step >= static_cast<int>(row.steps.size())) continue;
                        const auto& step = row.steps[static_cast<size_t>(hit.step)];
                        const double span = std::max(1.0 / 96.0, step.length) / std::max(1, std::min(step.ratchet, ofxOceanodeTimelineDrumGrid::kMaxRatchet));
                        if(at >= hit.start - eps && at < hit.start + span - eps) level = std::max(level, hit.velocity);
                    }
                }
                continue;
            }
            // Its notes as they play in that repeat (mutation, deviation, a
            // tool's own draws); the last few repeats asked for are kept.
            // (A copy where they are this repeat's own: reading on may ask
            // for another repeat of the same lane, which moves the kept ones.)
            std::vector<ofxOceanodeTimelinePianoNote> own;
            const std::vector<ofxOceanodeTimelinePianoNote>* notes = &lane.pianoNotes;
            if(pianoLaneMutates(lane, &sequence)) {
                auto& kept = playback.relationNotes[PlayKey{context.instanceKey, lane.id}];
                const std::pair<uint64_t, int64_t> key{epoch, repeat};
                auto found = std::find_if(kept.begin(), kept.end(), [&](const auto& step) { return step.first == key; });
                if(found == kept.end()) {
                    if(kept.size() >= 4) kept.erase(kept.begin());
                    ofxOceanodeTimelineHarmony harmonyScratch;
                    kept.emplace_back(key, repeatNotes(context, lane, repeat, ofxOceanodeTimelineClipTime::sourceDuration(clip),
                        &ofxOceanodeTimelineHarmonyTheory::soundingAt(sequence.harmony, harmonyScratch, ofxOceanodeTimelineHarmonyTheory::rollOf(context)),
                        &clip, followsLiveHarmony(lane, &sequence)));
                    found = std::prev(kept.end());
                }
                own = found->second;
                notes = &own;
            }
            for(const auto& note : *notes) {
                const double end = note.startBeat + note.durationBeats;
                if(note.slide || at < note.startBeat - eps || at >= end - eps) continue;
                // A note that starts on the very beat a track up the chain of
                // askers is being decided at, on that same track: the two
                // wait for each other. The higher track goes first (read by
                // its own chance alone); the lower one is not there yet.
                bool tie = false;
                if(ask != nullptr && (!track.relations.empty() || track.gatesPhrases())) {
                    const double started = ofxOceanodeTimelineClipTime::sourceToTimelineBeat(clip, note.startBeat, repeat);
                    for(const auto* up = ask; up != nullptr && !tie; up = up->parent)
                        tie = up->track != nullptr && up->track->id == track.id && std::abs(up->beat - started) < 1e-6;
                }
                if(tie) {
                    ++playback.relationTies;
                    if(ask->track != nullptr && orderOf(&track) > orderOf(ask->track)) continue;
                }
                const bool deeper = !tie && depth < kRelationDepth;
                // (With what its own Relations leave of it: a track that yields to a third is heard as it plays.)
                // (and with what Density leaves of it: a note it holds back is not heard)
                if(!pianoNoteSounds(epoch, &sequence, track, clip, lane, note, repeat,
                                    ofxOceanodeTimelinePianoChanceAt(lane, note.startBeat) * trackChance,
                                    (deeper ? pianoRelationScale(context, &sequence, clip, lane, repeat, note.startBeat,
                                                                 trackControls.relation, &track, depth + 1, 0, ask) : 1.0f))) continue;
                // (and of its swell)
                const float swellChance = ofxOceanodeTimelineChanceControls::noteLane(lane.id) *
                    (deeper && lane.pianoShapeKind != 0 ? pianoRelationScale(context, &sequence, clip, lane, repeat, note.startBeat,
                                                                             trackControls.relation, &track, depth + 1, 2, ask) : 1.0f);
                if(held) {
                    if(pianoShapeSwells(lane, note.startBeat, static_cast<double>(repeat), epoch, swellChance)) level = std::max(level, note.velocity);
                    continue;
                }
                // Glided, by now, towards every slide that began while it sounded.
                float velocity = note.velocity * pianoShapeFactor(lane, note.startBeat, end, at, static_cast<double>(repeat), epoch, swellChance);
                for(const auto& slide : *notes) {
                    if(!slide.slide || slide.startBeat < note.startBeat - 1e-6 || slide.startBeat >= end - 1e-6 || slide.startBeat > at) continue;
                    const double amount = std::clamp((at - slide.startBeat) / std::max(1e-6, slide.durationBeats), 0.0, 1.0);
                    velocity += (slide.velocity - velocity) * static_cast<float>(amount);
                }
                level = std::max(level, velocity);
            }
        }
    }
    return level;
}

float ofxOceanodeTimelineManager::pianoRelationScale(const ofxOceanodeTimelinePlayContext& context,
                                                      const ofxOceanodeTimelineSequence* sequence,
                                                      const ofxOceanodeTimelineClip& clip, const ofxOceanodeTimelineLane& lane,
                                                      int64_t repeat, double sourceBeat, float amountScale,
                                                      const ofxOceanodeTimelineTrack* owner, int depth, int acts,
                                                      const RelationAsk* ask, std::string* blame) const {
    // (blame: the track whose Relation leaves the least, for the display's "who held it back"; asked afresh.)
    if(sequence == nullptr) return 1.0f;
    // (A Relation on the whole clip is read where the phrase starts. acts 3: as 0, the notes' Relations alone,
    // without what the phrase's own leave.)
    const double noteBeat = ofxOceanodeTimelineClipTime::sourceToTimelineBeat(clip, sourceBeat, repeat);
    const double beat = acts == 1 && owner != nullptr ? pianoPhraseAt(context, *owner, clip, noteBeat).start : noteBeat;
    const bool notesOnly = acts == 3;
    if(notesOnly) acts = 0;
    // (Turns: a track that did not get the floor starts no note.)
    if(acts == 0 && owner != nullptr && !sequence->turns.regions.empty() && turnsHoldBack(context, *sequence, *owner, noteBeat)) return 0.0f;
    const RelationAsk here{owner, beat, ask};
    auto orderOf = [&](const ofxOceanodeTimelineTrack* other) {
        for(size_t n = 0; n < sequence->tracks.size(); ++n) if(sequence->tracks[n].id == other->id) return n;
        return sequence->tracks.size();
    };
    // (Density above 1, with Relax: the track's Avoid relations weaken as it fills.)
    const float relax = owner != nullptr ? ofxOceanodeTimelineDensityRelax(*sequence, *owner, noteBeat) : 1.0f;
    // What one Relation leaves of the chance.
    auto left = [&](const std::string& sourceId, int mode, float amount, float low, float high, int reads, double after = 2.0) {
        amount = ofClamp(amount * amountScale * (mode == 0 ? relax : 1.0f), 0.0f, 1.0f);
        if(amount <= 0.0f || sourceId.empty()) return 1.0f;
        const auto track = std::find_if(sequence->tracks.begin(), sequence->tracks.end(),
                                        [&](const auto& candidate) { return candidate.id == sourceId; });
        if(track == sequence->tracks.end() || (owner != nullptr && track->id == owner->id)) return 1.0f;
        // What is heard of it at a beat, 0..1 through the level range.
        auto read = [&](double beat) {
        float level = 0.0f;
        // (A Wave track has no notes: whatever is read of it is whether one of its clips plays there, 1 or 0.)
        if(reads == 1 || track->isWaveTrack) {
            // Whether one of its clips plays there: a whole phrase, its rests
            // included. Its own Relations on whole clips count (a phrase they
            // held back is not playing); see RelationAsk for two that start together.
            const bool gated = track->gatesPhrases();
            if(!isTrackAudible(*track)) return 0.0f;   // (not there: nothing of it is heard)
            // (Nor is a phrase that the track's Relations on its notes silence where it starts: a part that is
            // waiting for another does not make a third one wait.)
            // (nor one of a track that is in a Turns region and does not have the floor there)
            const bool yields = std::any_of(track->relations.begin(), track->relations.end(), [](const auto& r) { return r.acts == 0; }) ||
                                std::any_of(sequence->turns.regions.begin(), sequence->turns.regions.end(), [&](const auto& turn) { return turn.lists(track->id); });
            for(const auto& other : track->clips) {
                if(other.muted || beat < other.startBeat - 1e-9 || beat >= other.startBeat + other.durationBeats - 1e-9 ||
                   ofxOceanodeTimelineClipSilenced(sequence, *track, other, context)) continue;
                bool plays = true;
                if(gated || yields) {
                    // (its phrase there: the clip, or the track's own cut of the timeline)
                    const double phraseStart = pianoPhraseAt(context, *track, other, beat).start;
                    bool tie = false;
                    for(const auto* up = &here; up != nullptr && !tie; up = up->parent)
                        tie = up->track != nullptr && up->track->id == track->id && std::abs(up->beat - phraseStart) < 1e-6;
                    if(tie) {
                        ++playback.relationTies;
                        plays = owner == nullptr || orderOf(&*track) < orderOf(owner);
                    } else if(depth < kRelationDepth) {
                        static const ofxOceanodeTimelineLane none;
                        const double inClip = std::max(phraseStart, other.startBeat);
                        plays = !(gated && pianoClipHeldBack(context, *sequence, *track, other, beat, depth + 1, &here)) &&
                                !(yields && pianoRelationScale(context, sequence, other, none, ofxOceanodeTimelineClipTime::cycleIndex(other, inClip),
                                                                ofxOceanodeTimelineClipTime::timelineToSourceBeat(other, inClip),
                                                                ofxOceanodeTimelineChanceControls::of(track->channelCanvas, track->channelSource).relation,
                                                                &*track, depth + 1, 3, &here) <= 0.0f);
                    }
                }
                if(plays) { level = 1.0f; break; }
            }
        } else level = pianoLevelAt(context, *sequence, *track, beat, depth, reads == 2, &here);
        const float span = high - low;
        return span > 1e-6f ? ofClamp((level - low) / span, 0.0f, 1.0f) : (level > low ? 1.0f : 0.0f);
        };
        // Answer: it sounded a moment ago and does not now.
        if(mode == 2) return 1.0f - amount * (1.0f - read(std::max(0.0, beat - std::max(1.0 / 24.0, after))) * (1.0f - read(beat)));
        const float heard = read(beat);
        return mode == 1 ? 1.0f - amount * (1.0f - heard) : 1.0f - amount * heard;
    };
    // The lane's own Relation (on its notes), else every one of its track's of that kind.
    if(!lane.relationTrackId.empty()) {
        const float own = acts == 0 ? left(lane.relationTrackId, lane.relationMode, lane.relationAmount, lane.relationLow, lane.relationHigh, 0) : 1.0f;
        if(blame != nullptr && own < 1.0f) *blame = lane.relationTrackId;
        return own;
    }
    const bool phrases = acts == 0 && !notesOnly && owner != nullptr && owner->gatesPhrases();
    if(owner == nullptr || (owner->relations.empty() && !phrases)) return 1.0f;
    // Kept for the epoch. An answer that met a tie on the way depends on who asked: kept only when nobody did
    // (the question as playback and the roll ask it).
    const uint64_t epoch = context.epoch();
    if(playback.relationScalesEpoch != epoch) { playback.relationScales.clear(); playback.relationScalesAsked.clear(); playback.relationScalesEpoch = epoch; }
    uint64_t key = std::hash<std::string>{}(owner->id) * 0x9e3779b97f4a7c15ULL ^ std::hash<std::string>{}(clip.id) * 0xbf58476d1ce4e5b9ULL;
    key ^= (static_cast<uint64_t>(std::llround(beat * 960.0)) + 0x51ULL) * 0x94d049bb133111ebULL;
    key ^= (static_cast<uint64_t>(acts) + (notesOnly ? 8ULL : 0ULL) + 1ULL) * 0xd6e8feb86659fd93ULL;
    key ^= (static_cast<uint64_t>(std::llround(amountScale * 10000.0f)) + 3ULL) * 0x2545f4914f6cdd1dULL ^ context.instanceKey * 0x9e3779b97f4a7c15ULL;
    if(relax != 1.0f) key ^= (static_cast<uint64_t>(std::llround(relax * 100000.0f)) + 11ULL) * 0xff51afd7ed558ccdULL;
    const bool drumLane = lane.type == ofxOceanodeTimelineLaneType::DrumGrid;
    if(drumLane) key ^= 0xc4ceb9fe1a85ec53ULL;
    // (who asks: an answer that met a tie is kept for these askers only)
    uint64_t asked = key ^ 0x5DEECE66DULL;
    for(const auto* up = ask; up != nullptr; up = up->parent) {
        asked ^= (up->track != nullptr ? std::hash<std::string>{}(up->track->id) : 0ULL) + static_cast<uint64_t>(std::llround(up->beat * 960.0)) * 0x9e3779b97f4a7c15ULL;
        asked *= 0x100000001b3ULL;
    }
    if(blame == nullptr) {
        if(const auto kept = playback.relationScales.find(key); kept != playback.relationScales.end()) return kept->second;
        if(ask != nullptr)
            if(const auto kept = playback.relationScalesAsked.find(asked); kept != playback.relationScalesAsked.end()) return kept->second;
    }
    const uint64_t ties = playback.relationTies;
    float scale = 1.0f, least = 1.0f;
    for(const auto& relation : owner->relations) {
        // (A Wave track's Relations all decide the whole clip; a Drum Grid has no swell: one on "the swell"
        // decides each hit.)
        const int relationActs = owner->isWaveTrack ? 1 : drumLane && relation.acts == 2 ? 0 : relation.acts;
        if(relationActs != acts || scale <= 0.0f) continue;
        const float leaves = left(relation.trackId, relation.mode, relation.amount, relation.low, relation.high, relation.reads, relation.after);
        if(blame != nullptr && leaves < least) { least = leaves; *blame = relation.trackId; }
        scale *= leaves;
    }
    // (A note plays only in a phrase that plays.)
    if(scale > 0.0f && phrases && pianoClipHeldBack(context, *sequence, *owner, clip, noteBeat, depth, ask)) scale = 0.0f;
    scale = std::max(0.0f, scale);
    if(ties == playback.relationTies || ask == nullptr) playback.relationScales[key] = scale;
    else playback.relationScalesAsked[asked] = scale;
    return scale;
}

ofxOceanodeTimelineManager::PianoPhrase ofxOceanodeTimelineManager::pianoPhraseAt(const ofxOceanodeTimelinePlayContext& context,
                                                                                    const ofxOceanodeTimelineTrack& track,
                                                                                    const ofxOceanodeTimelineClip& clip, double beat) const {
    PianoPhrase phrase{clip.startBeat, clip.startBeat + clip.durationBeats, 0};
    if(!track.ownPhrases() || beat < 0.0) return phrase;
    // The track's own cut of the timeline: phrases of whole beats from beat 0, each drawn between its shortest
    // and longest (by the seed; without one, by the pass). Laid out as far as asked for, and kept for the pass.
    const double shortest = std::max(1.0, std::floor(std::min(track.phraseMin, track.phraseMax) + 0.5));
    const double longest = std::max(shortest, std::floor(track.phraseMax + 0.5));
    const uint64_t base = (track.phraseSeed != 0 ? static_cast<uint64_t>(track.phraseSeed) * 0x9e3779b97f4a7c15ULL : context.epoch()) ^
                          std::hash<std::string>{}(track.id) * 0xd6e8feb86659fd93ULL;
    const uint64_t stamp = base ^ static_cast<uint64_t>(std::llround(shortest * 64.0 + longest));
    auto& kept = playback.phraseEnds[PlayKey{context.instanceKey, track.id}];
    if(kept.first != stamp) { kept.first = stamp; kept.second.clear(); }
    auto& ends = kept.second;
    while((ends.empty() || ends.back() <= beat + 1e-9) && ends.size() < 100000) {
        uint64_t hash = base ^ (static_cast<uint64_t>(ends.size()) + 1ULL) * 0xbf58476d1ce4e5b9ULL;
        hash ^= hash >> 30; hash *= 0xbf58476d1ce4e5b9ULL;
        hash ^= hash >> 27; hash *= 0x94d049bb133111ebULL;
        hash ^= hash >> 31;
        const int choices = static_cast<int>(longest - shortest) + 1;
        const double length = shortest + static_cast<double>(std::min(choices - 1, static_cast<int>((static_cast<double>(hash & 0xffffffULL) / 16777216.0) * choices)));
        ends.push_back((ends.empty() ? 0.0 : ends.back()) + length);
    }
    const auto found = std::upper_bound(ends.begin(), ends.end(), beat + 1e-9);
    if(found == ends.end()) return phrase;
    phrase.index = static_cast<int64_t>(found - ends.begin());
    phrase.start = found == ends.begin() ? 0.0 : *std::prev(found);
    phrase.end = *found;
    return phrase;
}

// (pianoClipHeldBack's roll for Density: one stream for thinning and filling, so the two nest.)
static constexpr uint64_t kDensityPhraseStream = 0xD3E5ULL;

bool ofxOceanodeTimelineManager::pianoPhraseThinned(const ofxOceanodeTimelinePlayContext& context, const ofxOceanodeTimelineSequence& sequence,
                                                    const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineClip& clip, double beat) const {
    // (The same draw as pianoClipHeldBack makes for the phrase there.)
    if(!track.ownPhrases() || sequence.turns.density.neutral()) return false;
    const auto phrase = pianoPhraseAt(context, track, clip, beat);
    const float density = ofxOceanodeTimelineDensityFor(sequence, track, phrase.start, 1);
    if(density >= 1.0f) return false;
    uint64_t hash = std::hash<std::string>{}(track.id + '|' + std::to_string(std::llround(phrase.start * 960.0))) * 0x9e3779b97f4a7c15ULL ^
                    context.epoch() * 0xd6e8feb86659fd93ULL ^ kDensityPhraseStream;
    hash ^= hash >> 30; hash *= 0xbf58476d1ce4e5b9ULL;
    hash ^= hash >> 27; hash *= 0x94d049bb133111ebULL;
    hash ^= hash >> 31;
    return static_cast<float>(hash & 0xffffffULL) / 16777216.0f >= density;
}

bool ofxOceanodeTimelineManager::pianoClipHeldBack(const ofxOceanodeTimelinePlayContext& context, const ofxOceanodeTimelineSequence& sequence,
                                                   const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineClip& clip, double beat,
                                                   int depth, const RelationAsk* ask) const {
    if(!track.gatesPhrases()) return false;
    const uint64_t epoch = context.epoch();
    const auto phrase = pianoPhraseAt(context, track, clip, beat);
    const PlayKey key{context.instanceKey, track.ownPhrases() ? track.id + '|' + std::to_string(std::llround(phrase.start * 960.0)) : clip.id};
    if(const auto kept = playback.clipHeldBack.find(key); kept != playback.clipHeldBack.end() && kept->second.first == epoch) return kept->second.second;
    uint64_t asked = std::hash<std::string>{}(key.second) ^ context.instanceKey * 0x9e3779b97f4a7c15ULL ^ 0xB5AD4ECEDA1CE2A9ULL;
    for(const auto* up = ask; up != nullptr; up = up->parent) {
        asked ^= (up->track != nullptr ? std::hash<std::string>{}(up->track->id) : 0ULL) + static_cast<uint64_t>(std::llround(up->beat * 960.0)) * 0x9e3779b97f4a7c15ULL;
        asked *= 0x100000001b3ULL;
    }
    if(ask != nullptr)
        if(const auto kept = playback.clipHeldBackAsked.find(asked); kept != playback.clipHeldBackAsked.end() && kept->second.first == epoch) return kept->second.second;
    auto roll = [&](uint64_t stream) {
        uint64_t hash = std::hash<std::string>{}(key.second) * 0x9e3779b97f4a7c15ULL ^ epoch * 0xd6e8feb86659fd93ULL ^ stream;
        hash ^= hash >> 30; hash *= 0xbf58476d1ce4e5b9ULL;
        hash ^= hash >> 27; hash *= 0x94d049bb133111ebULL;
        hash ^= hash >> 31;
        return static_cast<float>(hash & 0xffffffULL) / 16777216.0f;
    };
    const uint64_t ties = playback.relationTies;
    const auto controls = ofxOceanodeTimelineChanceControls::of(track.channelCanvas, track.channelSource);
    // The phrase's own chance (where the track cuts its own phrases, its Clip Chance control scales it:
    // a clip's chance takes that control itself).
    const float chance = ofClamp(track.phraseChance * (track.ownPhrases() ? controls.clip : 1.0f), 0.0f, 1.0f);
    bool held = chance <= 0.0f || (chance < 1.0f && roll(0x9A5EULL) >= chance);
    // The timeline's Density, where the phrase starts. Above 1 it brings back a phrase its own chance left
    // out; below 1 it holds back the phrases of a track that cuts its own (a clip that is the phrase is
    // thinned as a clip: ofxOceanodeTimelineClipSilenced).
    const float density = ofxOceanodeTimelineDensityFor(sequence, track, track.ownPhrases() ? phrase.start : clip.startBeat, 1);
    if(density > 1.0f && held && chance > 0.0f && roll(kDensityPhraseStream) < density - 1.0f) held = false;
    if(density < 1.0f && track.ownPhrases() && roll(kDensityPhraseStream) >= density) held = true;
    if(!held && std::any_of(track.relations.begin(), track.relations.end(), [&](const auto& r) { return r.acts == 1 || track.isWaveTrack; })) {
        static const ofxOceanodeTimelineLane none;
        const float scale = pianoRelationScale(context, &sequence, clip, none, ofxOceanodeTimelineClipTime::cycleIndex(clip, beat),
                                               ofxOceanodeTimelineClipTime::timelineToSourceBeat(clip, beat), controls.relation, &track, depth, 1, ask);
        // One roll for the phrase in this pass.
        held = scale <= 0.0f || (scale < 1.0f && roll(0xC11BULL) >= scale);
    }
    // (An answer that met a tie depends on who asked: kept only when nobody did.)
    if(ties == playback.relationTies || ask == nullptr) playback.clipHeldBack[key] = {epoch, held};
    else playback.clipHeldBackAsked[asked] = {epoch, held};
    return held;
}

std::vector<std::string> ofxOceanodeTimelineManager::turnWinnersIn(const ofxOceanodeTimelinePlayContext& context,
                                                                    const ofxOceanodeTimelineSequence& sequence,
                                                                    const ofxOceanodeTimelineTurn& turn, double beat) const {
    const int64_t index = turn.drawnAt(turn.stepAt(beat));
    const uint64_t epoch = context.epoch();
    auto& kept = playback.turnWinners[PlayKey{context.instanceKey ^ (static_cast<uint64_t>(index) * 0x9e3779b97f4a7c15ULL), turn.id}];
    if(kept.first == epoch + 1ULL) return kept.second;
    // The lottery: the tracks with a weight that are there (not muted, not silenced by a solo).
    std::vector<std::pair<std::string, float>> pool;
    for(const auto& [trackId, row] : turn.weights) {
        const float weight = ofxOceanodeTimelineTurn::weightAt(row, index);
        if(weight <= 0.0f) continue;
        const auto* track = getTrack(sequence, trackId);
        if(track != nullptr && isTrackAudible(*track)) pool.emplace_back(trackId, weight);
    }
    std::vector<std::string> winners;
    const uint64_t base = (turn.seed != 0 ? static_cast<uint64_t>(turn.seed) * 0x9e3779b97f4a7c15ULL : epoch) ^
                          std::hash<std::string>{}(turn.id) * 0xd6e8feb86659fd93ULL ^ static_cast<uint64_t>(index) * 0xbf58476d1ce4e5b9ULL;
    for(int seat = 0; seat < std::max(1, turn.seats) && !pool.empty(); ++seat) {
        uint64_t hash = base ^ (static_cast<uint64_t>(seat) + 1ULL) * 0x94d049bb133111ebULL;
        hash ^= hash >> 30; hash *= 0xbf58476d1ce4e5b9ULL;
        hash ^= hash >> 27; hash *= 0x94d049bb133111ebULL;
        hash ^= hash >> 31;
        float total = 0.0f;
        for(const auto& entry : pool) total += entry.second;
        float target = static_cast<float>(hash & 0xffffffULL) / 16777216.0f * total;
        size_t chosen = pool.size() - 1;
        for(size_t n = 0; n < pool.size(); ++n) { if(target < pool[n].second) { chosen = n; break; } target -= pool[n].second; }
        winners.push_back(pool[chosen].first);
        pool.erase(pool.begin() + static_cast<std::ptrdiff_t>(chosen));
    }
    kept = {epoch + 1ULL, winners};
    return winners;
}

std::vector<std::string> ofxOceanodeTimelineManager::turnWinners(const ofxOceanodeTimelineSequence& sequence,
                                                                  const ofxOceanodeTimelineTurn& turn, double beat) const {
    return turnWinnersIn(passContext(sequence), sequence, turn, beat);
}

bool ofxOceanodeTimelineManager::turnsHoldBack(const ofxOceanodeTimelinePlayContext& context, const ofxOceanodeTimelineSequence& sequence,
                                               const ofxOceanodeTimelineTrack& track, double beat) const {
    for(const auto& turn : sequence.turns.regions) {
        // Mixer solo: an audio solo. Every listed track keeps playing its notes and the strips decide who is heard
        // (turnSoloSilences), so a sound begun out of turn is already ringing when its turn comes.
        if(turn.mixerSolo) continue;
        if(beat < turn.startBeat - 1e-9 || beat >= turn.startBeat + turn.durationBeats - 1e-9 || !turn.lists(track.id)) continue;
        const auto winners = turnWinnersIn(context, sequence, turn, beat);
        if(!winners.empty() && std::find(winners.begin(), winners.end(), track.id) == winners.end()) return true;
    }
    return false;
}

bool ofxOceanodeTimelineManager::turnSoloSilences(const ofxOceanodeTimelinePlayContext& context, const ofxOceanodeTimelineSequence& sequence,
                                                  const ofxOceanodeTimelineLane& lane, double beat) const {
    for(const auto& turn : sequence.turns.regions) {
        if(turn.id != lane.turnSoloId) continue;
        if(!turn.mixerSolo || beat < turn.startBeat - 1e-9 || beat >= turn.startBeat + turn.durationBeats - 1e-9 ||
           !turn.lists(lane.turnSoloTrack)) return false;
        // As turnsHoldBack: nobody drawn (all weights 0, or everyone muted) holds nobody back.
        const auto winners = turnWinnersIn(context, sequence, turn, beat);
        return !winners.empty() && std::find(winners.begin(), winners.end(), lane.turnSoloTrack) == winners.end();
    }
    return false;
}

std::string ofxOceanodeTimelineManager::addTurn(ofxOceanodeTimelineSequence& sequence, double startBeat, double durationBeats) {
    ofxOceanodeTimelineTurn turn;
    int number = 1;
    auto taken = [&](const std::string& id) { return std::any_of(sequence.turns.regions.begin(), sequence.turns.regions.end(), [&](const auto& t) { return t.id == id; }); };
    while(taken("timeline_turn_" + std::to_string(number))) ++number;
    turn.id = "timeline_turn_" + std::to_string(number);
    turn.startBeat = std::max(0.0, startBeat);
    turn.durationBeats = std::max(1.0, durationBeats);
    sequence.turns.regions.push_back(turn);
    std::stable_sort(sequence.turns.regions.begin(), sequence.turns.regions.end(), [](const auto& a, const auto& b) { return a.startBeat < b.startBeat; });
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return turn.id;
}

bool ofxOceanodeTimelineManager::removeTurn(ofxOceanodeTimelineSequence& sequence, const std::string& turnId) {
    auto& regions = sequence.turns.regions;
    const auto found = std::find_if(regions.begin(), regions.end(), [&](const auto& t) { return t.id == turnId; });
    if(found == regions.end()) return false;
    regions.erase(found);
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return true;
}

bool ofxOceanodeTimelineManager::setTurn(ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTurn& given) {
    auto& regions = sequence.turns.regions;
    const auto found = std::find_if(regions.begin(), regions.end(), [&](const auto& t) { return t.id == given.id; });
    if(found == regions.end()) return false;
    auto turn = given;
    turn.startBeat = std::max(0.0, std::isfinite(turn.startBeat) ? turn.startBeat : 0.0);
    turn.durationBeats = std::clamp(std::isfinite(turn.durationBeats) ? turn.durationBeats : 16.0, 1.0 / 4.0, 100000.0);
    turn.stepBeats = std::clamp(std::isfinite(turn.stepBeats) ? turn.stepBeats : 4.0, 1.0 / 4.0, 4096.0);
    turn.seats = std::clamp(turn.seats, 1, 64);
    turn.seed = std::clamp(turn.seed, 0, 99999);
    for(auto& entry : turn.weights) {
        if(entry.second.empty()) entry.second.push_back(1.0f);
        if(entry.second.size() > 256) entry.second.resize(256);
        for(auto& weight : entry.second) weight = ofClamp(std::isfinite(weight) ? weight : 0.0f, 0.0f, 1.0f);
    }
    *found = turn;
    std::stable_sort(regions.begin(), regions.end(), [](const auto& a, const auto& b) { return a.startBeat < b.startBeat; });
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return true;
}

bool ofxOceanodeTimelineManager::setSilence(ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineSilence& given) {
    auto silence = given;
    silence.chance = ofClamp(std::isfinite(silence.chance) ? silence.chance : 0.0f, 0.0f, 1.0f);
    silence.every = std::clamp(std::isfinite(silence.every) ? silence.every : 16.0, 1.0 / 16.0, 4096.0);
    silence.offset = std::isfinite(silence.offset) ? std::clamp(silence.offset, -4096.0, 4096.0) : 0.0;
    silence.length = std::clamp(std::isfinite(silence.length) ? silence.length : 4.0, 1.0 / 96.0, silence.every - 1.0 / 96.0);
    silence.seed = std::clamp(silence.seed, 0, 99999);
    std::vector<std::string> kept;
    for(const auto& id : silence.immune) if(!id.empty() && std::find(kept.begin(), kept.end(), id) == kept.end()) kept.push_back(id);
    silence.immune = std::move(kept);
    silence.live = sequence.turns.silence.live;   // (the router's, not the edit's)
    sequence.turns.silence = std::move(silence);
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return true;
}

bool ofxOceanodeTimelineManager::silenceInPass(const ofxOceanodeTimelineSequence& sequence, int64_t window) const {
    return sequence.turns.silence.wins(window, passContext(sequence).epoch());
}

bool ofxOceanodeTimelineManager::setDensity(ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineDensity& given) {
    auto density = given;
    density.amount = ofClamp(std::isfinite(density.amount) ? density.amount : 1.0f, 0.0f, 2.0f);
    density.acts = std::clamp(density.acts, 0, 2);
    density.mode = std::clamp(density.mode, 0, 1);
    density.points.erase(std::remove_if(density.points.begin(), density.points.end(),
                                        [](const auto& point) { return !std::isfinite(point.first) || !std::isfinite(point.second); }), density.points.end());
    if(density.points.size() > 4096) density.points.resize(4096);
    for(auto& point : density.points) { point.first = std::max(0.0, point.first); point.second = ofClamp(point.second, 0.0f, 2.0f); }
    std::stable_sort(density.points.begin(), density.points.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    // (a track once in each list)
    auto once = [](std::vector<std::string>& ids) {
        std::vector<std::string> kept;
        for(const auto& id : ids) if(!id.empty() && std::find(kept.begin(), kept.end(), id) == kept.end()) kept.push_back(id);
        ids = std::move(kept);
    };
    once(density.immune);
    once(density.order);
    // (the live multiplier is the router's, not the edit's)
    density.live = sequence.turns.density.live;
    sequence.turns.density = std::move(density);
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return true;
}

bool ofxOceanodeTimelineManager::setTrackRelationAfter(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                       const std::string& sourceId, double beats, int which) {
    auto* track = getTrack(sequence, trackId);
    if(track == nullptr) return false;
    int seen = 0;
    const auto found = std::find_if(track->relations.begin(), track->relations.end(), [&](const auto& relation) { return relation.trackId == sourceId && seen++ == which; });
    beats = std::clamp(std::isfinite(beats) ? beats : 2.0, 1.0 / 24.0, 256.0);
    if(found == track->relations.end() || found->after == beats) return false;
    found->after = beats;
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return true;
}

bool ofxOceanodeTimelineManager::setTrackPhrases(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                 double minBeats, double maxBeats, float chance, int seed) {
    auto* track = getTrack(sequence, trackId);
    if(track == nullptr) return false;
    maxBeats = std::isfinite(maxBeats) ? std::clamp(std::floor(maxBeats + 0.5), 0.0, 4096.0) : 0.0;
    minBeats = maxBeats <= 0.0 ? 0.0 : std::clamp(std::isfinite(minBeats) ? std::floor(minBeats + 0.5) : 1.0, 1.0, maxBeats);
    chance = ofClamp(chance, 0.0f, 1.0f);
    seed = std::clamp(seed, 0, 99999);
    if(track->phraseMin == minBeats && track->phraseMax == maxBeats && track->phraseChance == chance && track->phraseSeed == seed) return false;
    track->phraseMin = minBeats; track->phraseMax = maxBeats; track->phraseChance = chance; track->phraseSeed = seed;
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return true;
}

std::vector<ofxOceanodeTimelinePianoNote> ofxOceanodeTimelineManager::repeatNotes(
        const ofxOceanodeTimelinePlayContext& context,
        const ofxOceanodeTimelineLane& lane, int64_t repeat, double sourceLength,
        const ofxOceanodeTimelineHarmony* harmony, const ofxOceanodeTimelineClip* clip, bool repitch) const {
    const uint64_t mutationEpoch = context.epoch();
    // Random deviation goes on top: drift builds on the mutated notes only.
    auto deviated = [&](std::vector<ofxOceanodeTimelinePianoNote> notes) {
        deviatePianoNotes(lane, notes, repeat, mutationEpoch, sourceLength);
        return notes;
    };
    // A tool may roll some of its choices again in each repeat (the Arp's
    // "each loop" boxes): those notes are this repeat's written ones.
    std::vector<ofxOceanodeTimelinePianoNote> rolled;
    const uint64_t rollSalt = (mutationEpoch * 0x9e3779b97f4a7c15ULL) ^ (static_cast<uint64_t>(repeat) * 0xbf58476d1ce4e5b9ULL) ^ 0x7A11ULL;
    // A generator that draws each repeat under the Harmony track (Random
    // notes, Walk with seed 0) keeps the harmony its written take was drawn
    // under: the reference draw's. Where the harmony is drawn as it plays
    // (a Markov region, Variation) this pass sounds another: the repeat draws
    // under that one, as a Follow lane is re-pitched to it.
    ofxOceanodeTimelineLane passLane;
    const ofxOceanodeTimelineLane* toolLane = &lane;
    if(harmony != nullptr && clip != nullptr && lane.pianoToolState.is_object() && ofxOceanodeTimelinePianoToolRerolls(lane)) {
        for(const auto& [name, state] : lane.pianoToolState.items()) {
            if(!state.is_object() || !state.value("on", false)) continue;
            const auto kept = state.find("harmony");
            if(kept == state.end() || !kept->is_array() || kept->empty()) continue;
            const double content = state.value("content", sourceLength);
            const ofJson now = ofxOceanodeTimelinePianoToolSupport::harmonySnapshot(content, 0.25, harmony,
                [&](double beat) { return ofxOceanodeTimelineClipTime::sourceToTimelineBeat(*clip, beat, 0); });   // (its first repeat's, as the written take's)
            if(now.empty() || now == *kept) continue;
            if(toolLane == &lane) { passLane = lane; toolLane = &passLane; }
            passLane.pianoToolState[name]["harmony"] = now;
        }
    }
    const auto& asWritten = ofxOceanodeTimelinePianoToolRepeatNotes(*toolLane, rollSalt, rolled) ? rolled : lane.pianoNotes;
    // Following a harmony drawn as it plays: each note from its place in
    // the harmony of this pass (stored pitches follow the reference draw),
    // in the octave nearest where it was written, as reharmonize places it.
    std::vector<ofxOceanodeTimelinePianoNote> repitched;
    if(repitch && harmony != nullptr && clip != nullptr) {
        repitched = asWritten;
        for(auto& note : repitched) {
            if(note.slide || !note.harmonyRelative || note.pitch != note.harmonyPitch) continue;
            const double beat = ofxOceanodeTimelineClipTime::sourceToTimelineBeat(*clip, note.startBeat, repeat);
            int octave = note.harmonyOctave;
            const int anchor = note.harmonyAnchor >= 0 ? note.harmonyAnchor : note.harmonyPitch;
            note.pitch = lane.keptInRange(ofxOceanodeTimelineHarmonyTheory::pitchNear(*harmony, beat, lane.followAs(), note.harmonyDegree, octave,
                                                                                      note.harmonyOffset, anchor));
        }
    }
    const auto& written = repitched.empty() ? asWritten : repitched;
    const bool follows = repitch && harmony != nullptr && clip != nullptr;
    if(lane.mutationDrift <= 0.0f) {
        auto notes = mutatedPianoNotes(lane, written, repeat, mutationEpoch, sourceLength, harmony, clip);
        keepWrittenMoves(lane, asWritten, notes, repeat, follows, harmony, clip);
        return deviated(std::move(notes));
    }
    // Repeats are asked for in play order (the scheduler's lookahead first, then
    // the frame's), so a new one drifts from the latest; known ones are kept.
    auto& steps = playback.pianoDrift[PlayKey{context.instanceKey, lane.id}];
    const std::pair<uint64_t, int64_t> key{mutationEpoch, repeat};
    for(const auto& step : steps) if(step.first == key) return deviated(step.second);
    // Each note drifts (builds on the previous repeat) with the drift chance,
    // else mutates from how it is written.
    auto base = written;
    if(!steps.empty() && steps.back().second.size() == base.size()) {
        const auto& previous = steps.back().second;
        for(size_t n = 0; n < base.size(); ++n) {
            uint64_t z = (static_cast<uint64_t>(n) * 0x9e3779b97f4a7c15ULL) ^ (static_cast<uint64_t>(repeat) * 0xbf58476d1ce4e5b9ULL) ^
                         (mutationEpoch * 0x94d049bb133111ebULL) ^ (static_cast<uint64_t>(static_cast<uint32_t>(lane.probabilitySeed)) << 17) ^
                         0xd1f7a5c3ULL;
            z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
            z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
            z ^= z >> 31;
            if(static_cast<double>(z >> 11) * (1.0 / 9007199254740992.0) < lane.mutationDrift) base[n] = previous[n];
        }
    }
    auto notes = mutatedPianoNotes(lane, base, repeat, mutationEpoch, sourceLength, harmony, clip);
    keepWrittenMoves(lane, asWritten, notes, repeat, follows, harmony, clip);
    steps.emplace_back(key, notes);
    if(steps.size() > 8) steps.erase(steps.begin());
    return deviated(std::move(notes));
}

bool ofxOceanodeTimelineChordInstrument(ofxOceanodeAbstractParameter* parameter,
                                        ofxOceanodeTimelineInstrument* instrumentOut) {
    auto* model = parameter == nullptr ? nullptr : parameter->getNodeModel();
    ofxOceanodeTimelineInstrument instrument;
    if(model == nullptr || !model->getTimelineInstrument(instrument) || !instrument.chords || instrument.gate != parameter) return false;
    if(instrumentOut != nullptr) *instrumentOut = std::move(instrument);
    return true;
}

bool ofxOceanodeTimelineManager::chordLaneInstrument(const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineLane& lane,
                                                     ofxOceanodeTimelineInstrument* instrument) const {
    if(lane.type != ofxOceanodeTimelineLaneType::MultiGate || lane.bindingIds.empty() || container == nullptr) return false;
    const auto* binding = bindingInTrack(track, lane.bindingIds.front());
    return binding != nullptr && ofxOceanodeTimelineChordInstrument(container->findTimelineParameter(binding->parameterPath), instrument);
}

bool ofxOceanodeTimelineManager::drumGridInstrument(const ofxOceanodeTimelineTrack& track,
                                                    const ofxOceanodeTimelineLane& lane,
                                                    int& voices, std::vector<std::string>& names, bool* kit,
                                                    std::vector<ofColor>* colors,
                                                    ofxOceanodeTimelineInstrument* instrumentOut) const {
    voices = 0;
    names.clear();
    if(kit != nullptr) *kit = false;
    if(colors != nullptr) colors->clear();
    if(instrumentOut != nullptr) *instrumentOut = ofxOceanodeTimelineInstrument();
    for(const auto* id : {&lane.pianoGateBindingId, &lane.pianoPitchBindingId}) {
        if(id->empty()) continue;
        const auto* binding = bindingInTrack(track, *id);
        auto* parameter = binding == nullptr || container == nullptr ? nullptr : container->findTimelineParameter(binding->parameterPath);
        auto* model = parameter == nullptr ? nullptr : parameter->getNodeModel();
        ofxOceanodeTimelineInstrument instrument;
        if(model == nullptr || !model->getTimelineInstrument(instrument)) continue;
        if(instrument.gate != parameter && instrument.pitch != parameter) continue;
        voices = std::max(0, instrument.voices);
        names = instrument.rowNames;
        if(kit != nullptr) *kit = instrument.kit;
        if(colors != nullptr) *colors = instrument.rowColors;
        if(instrumentOut != nullptr) *instrumentOut = instrument;
        return true;
    }
    return false;
}

bool ofxOceanodeTimelineManager::noteGroupInstrument(const std::string& trackId, const std::string& groupId,
                                                     int& voices, bool& kit, std::vector<std::string>* names) const {
    voices = 0;
    kit = false;
    const auto* track = getTrack(trackId);
    return track != nullptr && noteGroupInstrument(*track, groupId, voices, kit, names);
}

bool ofxOceanodeTimelineManager::noteGroupInstrument(const ofxOceanodeTimelineTrack& track, const std::string& groupId,
                                                     int& voices, bool& kit, std::vector<std::string>* names) const {
    voices = 0;
    kit = false;
    const auto it = std::find_if(track.noteGroups.begin(), track.noteGroups.end(), [&](const auto& g) { return g.id == groupId; });
    if(it == track.noteGroups.end()) return false;
    ofxOceanodeTimelineLane probe;
    probe.pianoGateBindingId = it->gateBindingId;
    probe.pianoPitchBindingId = it->pitchBindingId;
    std::vector<std::string> found;
    const bool result = drumGridInstrument(track, probe, voices, found, &kit);
    if(names != nullptr) *names = std::move(found);
    return result;
}
namespace {

// Cycles started in the first `sourceBeats` of an LFO lane's content: a partial
// final cycle counts as started, so the next segment begins a new cycle index.
double lfoCyclesStarted(const ofxOceanodeTimelineLane& lfoLane, double sourceBeats,
                        const ofxOceanodeTimelinePlayContext& context) {
    if(sourceBeats <= kEpsilon) return 0.0;
    const double cycles = lfoCycles(lfoLane, sourceBeats, &context);
    return cycles <= 1e-9 ? 0.0 : std::ceil(cycles - 1e-9);
}

// Cycles an LFO lane starts over its whole clip (all its repeats, including a partial last one).
double lfoClipCyclesStarted(const ofxOceanodeTimelineClip& clip, const ofxOceanodeTimelineLane& lfoLane,
                            const ofxOceanodeTimelinePlayContext& context) {
    using namespace ofxOceanodeTimelineClipTime;
    const double content = sourceDuration(clip);
    if(!clip.repeatContent) return lfoCyclesStarted(lfoLane, content, context);
    const double duration = std::max(1.0 / 24.0, clip.durationBeats);
    const double repeatLength = cycleDuration(clip);
    const double fullRepeats = std::floor(duration / repeatLength + 1e-9);
    const double partialSource = (duration - fullRepeats * repeatLength) / stretch(clip);
    return fullRepeats * lfoCyclesStarted(lfoLane, content, context) + lfoCyclesStarted(lfoLane, partialSource, context);
}
} // namespace

ofxOceanodeTimelineLfoSample ofxOceanodeTimelineManager::evaluateLfoTrack(const std::string& trackId,
                                                                         double beat) const {
    return evaluateLfoTrack(editSequence(), trackId, beat);
}

ofxOceanodeTimelineLfoSample ofxOceanodeTimelineManager::evaluateLfoTrack(const ofxOceanodeTimelineSequence& sequence,
                                                                         const std::string& trackId, double beat) const {
    if(!isEngine())
        if(auto* engine = const_cast<ofxOceanodeTimelineManager*>(this)->syncedEnginePlaying(sequence))
            return engine->evaluateLfoTrack(engine->playedSequence, trackId, beat);
    ofxOceanodeTimelineLfoSample sample;
    const auto* track = getTrack(sequence, trackId);
    if(track == nullptr || !isTrackAudible(*track)) return sample;

    // Each clip with an LFO lane, through its first one.
    std::vector<std::pair<const ofxOceanodeTimelineClip*, const ofxOceanodeTimelineLane*>> clips;
    for(const auto& clip : track->clips)
        if(const auto* lane = ofxOceanodeTimelineLfo::firstLane(clip)) clips.emplace_back(&clip, lane);
    std::sort(clips.begin(), clips.end(), [](const auto& a, const auto& b) { return a.first->startBeat < b.first->startBeat; });

    double cyclesBefore = 0.0;
    for(const auto& [clip, lane] : clips) {
        double sourceBeat = 0.0;
        if(clipSourceBeat(*clip, playContext, beat, sourceBeat)) {
            // Earlier repeats of this clip, then the position inside the current one.
            const int64_t repeat = ofxOceanodeTimelineClipTime::cycleIndex(*clip, beat);
            cyclesBefore += static_cast<double>(repeat) *
                lfoCyclesStarted(*lane, ofxOceanodeTimelineClipTime::sourceDuration(*clip), playContext);
            const double cycles = lfoCycles(*lane, sourceBeat, &playContext);
            const double whole = std::floor(cycles);
            sample.active = true;
            sample.cycle = cyclesBefore + whole;
            sample.phase = static_cast<float>(cycles - whole);
            sample.value = ofxOceanodeTimelineLfo::evaluate(*lane, sourceBeat, &playContext);
            return sample;
        }
        if(beat < clip->startBeat) break; // in a gap before this clip
        cyclesBefore += lfoClipCyclesStarted(*clip, *lane, playContext);
    }
    sample.cycle = cyclesBefore;
    return sample;
}

// Evaluates every binding of every track at one beat, without touching any
// parameter. evaluateAutomation() calls it for the current playhead;
// runScheduler() calls it for beats that have not been reached yet, which is
// what lets discrete events be handed to a timestamping backend early without
// a second, divergent implementation of the lane semantics.
void ofxOceanodeTimelineManager::collectActiveValues(const ofxOceanodeTimelinePlayContext& context,
                                                     double beatPosition, bool isPlaying,
                                                     bool applyPianoRanges,
                                                     ActiveValueMap& activeValues,
                                                     ofxOceanodeTimelineTargetInspection* inspection,
                                                     const std::set<std::string>* onlyPaths,
                                                     double previousBeat, bool chaseGaps) const {
    if(container == nullptr) return;
    if(!evaluationIndexesValid)
        const_cast<ofxOceanodeTimelineManager*>(this)->rebuildEvaluationIndexes();
    activeValues.clear();
    activeValues.reserve(bindingsByPathCache.size());
    using LaneContributions = std::vector<std::pair<ofxOceanodeTimelineAutomationMode, std::string>>;
    using ClipContributions = std::unordered_map<const ofxOceanodeTimelineClip*, LaneContributions>;
    std::unordered_map<const ofxOceanodeTimelineParameterBinding*, ClipContributions> bindingClipValues;
    bindingClipValues.reserve(bindingsByPathCache.size());
    std::unordered_map<const ofxOceanodeTimelineClip*, double> endingCurveClips;

    const ofxOceanodeTimelineTrack* contributionTrack = nullptr;
    const ofxOceanodeTimelineClip* contributionClip = nullptr;
    std::vector<std::string> contributionLanes;
    auto contribute = [&](const ofxOceanodeTimelineParameterBinding* binding, std::string value) {
        if(inspection != nullptr && binding->parameterPath == inspection->parameterPath)
            inspection->contributions.push_back({contributionTrack->id, binding->id,
                contributionClip->id, contributionLanes, value, false});
        bindingClipValues[binding][contributionClip].emplace_back(binding->mode, std::move(value));
    };

    auto bindingFor = [&](const ofxOceanodeTimelineTrack& track,
                          const std::string& bindingId) -> const ofxOceanodeTimelineParameterBinding* {
        if(bindingId.empty()) return nullptr;
        const auto trackIt = trackEvaluationIndexes.find(&track);
        if(trackIt == trackEvaluationIndexes.end()) return bindingInTrack(track, bindingId);
        const auto bindingIt = trackIt->second.bindingById.find(bindingId);
        return bindingIt == trackIt->second.bindingById.end() ? nullptr : bindingIt->second;
    };

    if(applyPianoRanges) {
        for(const auto& entry : pianoPitchRangesCache) {
            if(auto* parameter = findParameterCached(entry.first)) {
                if(savedPianoRanges.count(entry.first) == 0) {
                    // Remember the parameter's own range before widening it.
                    SavedParameterRange saved;
                    saved.valueType = entry.second.valueType;
                    const auto& type = entry.second.valueType;
                    if(type == typeid(float).name()) {
                        saved.floatMin = parameter->cast<float>().getParameter().getMin();
                        saved.floatMax = parameter->cast<float>().getParameter().getMax();
                    } else if(type == typeid(int).name()) {
                        saved.intMin = parameter->cast<int>().getParameter().getMin();
                        saved.intMax = parameter->cast<int>().getParameter().getMax();
                    } else if(type == typeid(std::vector<float>).name()) {
                        saved.floatVectorMin = parameter->cast<std::vector<float>>().getParameter().getMin();
                        saved.floatVectorMax = parameter->cast<std::vector<float>>().getParameter().getMax();
                    } else if(type == typeid(std::vector<int>).name()) {
                        saved.intVectorMin = parameter->cast<std::vector<int>>().getParameter().getMin();
                        saved.intVectorMax = parameter->cast<std::vector<int>>().getParameter().getMax();
                    }
                    savedPianoRanges[entry.first] = saved;
                }
                // Only ever widen the parameter's own range to fit the keys
                // (never narrow it: that clamped its cables and its slider).
                // Keys inside its own range: its own range, exactly.
                const auto& saved = savedPianoRanges[entry.first];
                const float low = entry.second.low, high = entry.second.high;
                const auto& type = entry.second.valueType;
                auto widen = [&](auto& target, const auto& ownMin, const auto& ownMax) {
                    using V = std::decay_t<decltype(ownMin)>;
                    V minimum = ownMin, maximum = ownMax;
                    if constexpr(std::is_arithmetic_v<V>) {
                        minimum = std::min<V>(ownMin, static_cast<V>(std::floor(low)));
                        maximum = std::max<V>(ownMax, static_cast<V>(std::ceil(high)));
                    } else {
                        using E = typename V::value_type;
                        for(auto& v : minimum) v = std::min<E>(v, static_cast<E>(std::floor(low)));
                        for(auto& v : maximum) v = std::max<E>(v, static_cast<E>(std::ceil(high)));
                    }
                    if(target.getMin() != minimum) target.setMin(minimum);
                    if(target.getMax() != maximum) target.setMax(maximum);
                };
                if(type == typeid(float).name())
                    widen(parameter->cast<float>().getParameter(), saved.floatMin, saved.floatMax);
                else if(type == typeid(int).name())
                    widen(parameter->cast<int>().getParameter(), saved.intMin, saved.intMax);
                else if(type == typeid(std::vector<float>).name())
                    widen(parameter->cast<std::vector<float>>().getParameter(), saved.floatVectorMin, saved.floatVectorMax);
                else if(type == typeid(std::vector<int>).name())
                    widen(parameter->cast<std::vector<int>>().getParameter(), saved.intVectorMin, saved.intVectorMax);
            }
        }
        // Give back the original range of parameters no piano roll drives any more.
        for(auto it = savedPianoRanges.begin(); it != savedPianoRanges.end();) {
            if(pianoPitchRangesCache.find(it->first) != pianoPitchRangesCache.end()) { ++it; continue; }
            if(auto* parameter = findParameterCached(it->first)) {
                const auto& saved = it->second;
                const auto& type = saved.valueType;
                if(type == typeid(float).name()) {
                    auto& p = parameter->cast<float>().getParameter();
                    p.setMin(saved.floatMin); p.setMax(saved.floatMax);
                } else if(type == typeid(int).name()) {
                    auto& p = parameter->cast<int>().getParameter();
                    p.setMin(saved.intMin); p.setMax(saved.intMax);
                } else if(type == typeid(std::vector<float>).name()) {
                    auto& p = parameter->cast<std::vector<float>>().getParameter();
                    p.setMin(saved.floatVectorMin); p.setMax(saved.floatVectorMax);
                } else if(type == typeid(std::vector<int>).name()) {
                    auto& p = parameter->cast<std::vector<int>>().getParameter();
                    p.setMin(saved.intVectorMin); p.setMax(saved.intVectorMax);
                }
            }
            it = savedPianoRanges.erase(it);
        }
    }
    const auto wantsBinding = [&](const ofxOceanodeTimelineParameterBinding* binding) {
        return binding != nullptr && (onlyPaths == nullptr || onlyPaths->count(binding->parameterPath) > 0);
    };
    // Each sequence heard at this beat, in its own beats and with the rolls
    // of its own copy.
    // A macro timeline plays once per beat: where two macro tracks place it
    // at the same time, the first one found (the outer, upper one) plays.
    // (Forward and reversed copies of a macro are one macro timeline.)
    std::unordered_set<const ofxOceanodeTimelineSequence*> placed;
    std::unordered_set<std::string> placedTimelines; // timeSourceId: a canvas's timelines are each their own
    auto placements = playedSequences(context, beatPosition, beatPosition);
    if(std::isfinite(previousBeat) && !playedMacros.empty()) {
        // Active placements come first, so a new macro copy wins over an old
        // one whose window ended between frames.
        for(const auto& placement : playedSequences(context, previousBeat, beatPosition))
            if(placement.windowTo > previousBeat + kEpsilon && placement.windowTo <= beatPosition + kEpsilon)
                placements.push_back(placement);
    }
    for(const auto& placement : placements) {
        if(const auto* played = playedMacroOf(*placement.sequence))
            if(!placedTimelines.insert(timeSourceId({played->canvas, played->timeline})).second) continue;
        placed.insert(placement.sequence);
        const double beat = placement.map.toSequence(beatPosition);
        const auto copyContext = placement.contextFrom(context);
        const uint64_t copyEpoch = copyContext.epoch();
        // A lane's retrigger gap is in main-timeline beats; in this
        // sequence's beats it is that over the map's ratio (a macro clip at
        // double tempo keeps the same gap in time), then in its clip's source.
        auto retriggerGap = [&](const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineLane& lane,
                                const ofxOceanodeTimelineClip& clip) {
            return laneRetriggerGapBeats(track, lane) / placement.map.ratio * sourcePerTimelineBeat(clip);
        };
        // While playing, a curve's vertical step the playhead reaches within the
        // next two frames is taken now (curveBeatWithStepAhead), in the clip's
        // source beats. Not at a clip's end, nor for a beat probed ahead.
        const double framesAhead = isPlaying && std::isfinite(previousBeat) && beatPosition > previousBeat
            ? std::min(0.5, 2.0 * (beatPosition - previousBeat)) : 0.0;
        const double sequenceAhead = framesAhead <= 0.0 ? 0.0
            : std::max(0.0, placement.map.toSequence(beatPosition + framesAhead) - placement.map.toSequence(beatPosition));
        auto stepAhead = [&](const ofxOceanodeTimelineClip& clip) {
            return endingCurveClips.count(&clip) > 0 ? 0.0 : sequenceAhead * sourcePerTimelineBeat(clip);
        };
        for(const auto& track : placement.sequence->tracks) {
            if(!isTrackAudible(track)) continue;
            contributionTrack = &track;
            if(track.fxRole != 0) {
                // An FX Track's played copy (ofxOceanodeTimelineFxTracks.inl):
                // its gates and values from the block drawn at this beat, not
                // from its lanes (they only give the scheduler its edges).
                static const ofxOceanodeTimelineClip fxClip;
                contributionClip = &fxClip;
                contributionLanes.clear();
                for(auto& [binding, value] : fxTrackValues(track, copyContext, beat, isPlaying))
                    if(wantsBinding(binding)) contribute(binding, std::move(value));
                continue;
            }
            for(const auto& clip : track.clips) {
                contributionClip = &clip;
                contributionLanes.clear();
                // A skipped lane has the same rest/hold behavior as a skipped clip.
                auto contributeRest = [&](const ofxOceanodeTimelineLane& lane) {
                    const bool multiRow = lane.type == ofxOceanodeTimelineLaneType::MultiGate ||
                                          lane.type == ofxOceanodeTimelineLaneType::MultiValue;
                    if(!multiRow && lane.type != ofxOceanodeTimelineLaneType::Step) return;
                    if(inspection != nullptr) contributionLanes = {lane.id};
                    const std::string rest = multiRow
                        ? joinAutomationValues(std::vector<std::string>(static_cast<size_t>(std::max(1, lane.multiRowCount)), "0"))
                        : "0";
                    for(const auto& bindingId : lane.bindingIds) {
                        const auto* binding = bindingFor(track, bindingId);
                        if(wantsBinding(binding) && !binding->bypass)
                            contribute(binding, multiRow ? rest : mapNormalizedLaneValue(lane, *binding, rest));
                    }
                };
                double sourceBeat = 0.0;
                const double endBeat = std::min(clip.startBeat + std::max(1.0 / 24.0, clip.durationBeats),
                                                placement.map.toSequence(placement.windowTo));
                const double endTimelineBeat = placement.map.toTimeline(endBeat);
                // The clip's last value: written once when playback crosses
                // its end (manual control resumes after), and held while a
                // stopped playhead rests exactly on it, as a stopped playhead
                // inside the clip holds that beat's value. The half-open clip
                // range leaves the end beat uncovered, so without this sample
                // the parameter would keep whatever it last had. A clip
                // starting on the same beat still wins (winner ordering below).
                const bool crossedEnd = std::isfinite(previousBeat) &&
                    previousBeat < endTimelineBeat - kEpsilon && beatPosition >= endTimelineBeat - kEpsilon;
                const bool restingOnEnd = !isPlaying && std::abs(beatPosition - endTimelineBeat) <= kEpsilon;
                const bool endingCurve = (crossedEnd || restingOnEnd) &&
                    endBeat > clip.startBeat + kEpsilon && endTimelineBeat > placement.windowFrom + kEpsilon &&
                    !clip.muted && !ofxOceanodeTimelineClipSilenced(placement.sequence, track, clip, copyContext);
                // A clip starting within the next two frames: its curves'
                // first values are written now, as a vertical step that close
                // is (stepAhead). Values are written once a frame while notes
                // are scheduled to their exact beat, so without this a note
                // on the clip's first beat would play with the value before it
                // (a level curve starting at 0 heard at the previous level).
                const bool startingCurve = !endingCurve && sequenceAhead > 0.0 &&
                    clip.startBeat > beat + kEpsilon && clip.startBeat <= beat + sequenceAhead + kEpsilon &&
                    placement.map.toTimeline(clip.startBeat) < placement.windowTo - kEpsilon &&
                    !clip.muted && !ofxOceanodeTimelineClipSilenced(placement.sequence, track, clip, copyContext);
                // Chasing (see collectActiveValues' declaration): every clip
                // the playhead is not in offers its curves' value toward it --
                // its last value if it ended before, its first if it starts
                // after. They rank below any clip covering the beat, the
                // latest ending first, then the nearest starting.
                const bool chaseable = chaseGaps && isPlaying && !endingCurve && !startingCurve &&
                    !clip.muted && !ofxOceanodeTimelineClipSilenced(placement.sequence, track, clip, copyContext) && !clipCoversBeat(clip, beat);
                const bool chaseEnd = chaseable && endBeat <= beat + kEpsilon &&
                    endBeat > clip.startBeat + kEpsilon && endTimelineBeat > placement.windowFrom + kEpsilon;
                const double startTimelineBeat = placement.map.toTimeline(clip.startBeat);
                const bool chaseStart = chaseable && !chaseEnd && clip.startBeat > beat + kEpsilon &&
                    startTimelineBeat < placement.windowTo - kEpsilon;
                if(endingCurve || chaseEnd) {
                    sourceBeat = curveEndSourceBeat(clip, endBeat);
                    endingCurveClips[&clip] = endTimelineBeat;
                } else if(chaseStart) {
                    sourceBeat = ofxOceanodeTimelineClipTime::timelineToSourceBeat(clip, clip.startBeat);
                    endingCurveClips[&clip] = -1e12 - startTimelineBeat;
                } else if(startingCurve) {
                    sourceBeat = ofxOceanodeTimelineClipTime::timelineToSourceBeat(clip, clip.startBeat);
                } else if(beatPosition >= placement.windowTo - kEpsilon || !clipSourceBeat(clip, copyContext, beat, sourceBeat, placement.sequence, &track)) {
                    // A clip its chance roll left out plays as an empty pass: the
                    // lanes that rest at 0 between their events (gates, toggles,
                    // steps, value regions) write that rest, instead of holding
                    // whatever the previous pass ended on through this one.
                    // Curves, numbers, dropdowns and sliders have no rest and hold,
                    // as they do between clips; piano gates already rest at 0.
                    if(!ofxOceanodeTimelineClipSilenced(placement.sequence, track, clip, copyContext) || clip.muted || !clipCoversBeat(clip, beat)) continue;
                    for(const auto& lane : clip.lanes)
                        if(laneAudible(clip, lane)) contributeRest(lane);
                    continue;
                }
                for(const auto& sourceLane : clip.lanes) {
                    if(!laneAudible(clip, sourceLane)) continue;
                    const bool curvesOnly = endingCurve || startingCurve || chaseEnd || chaseStart;
                    if(curvesOnly && sourceLane.type != ofxOceanodeTimelineLaneType::Curve &&
                       sourceLane.type != ofxOceanodeTimelineLaneType::MultiCurve) continue;
                    if(onlyPaths != nullptr) {
                        bool wanted = false;
                        for(const auto& id : sourceLane.bindingIds)
                            wanted = wanted || wantsBinding(bindingFor(track, id));
                        for(const auto* id : {&sourceLane.pianoPitchBindingId, &sourceLane.pianoVelocityBindingId, &sourceLane.pianoGateBindingId,
                                              &sourceLane.drumDurationBindingId, &sourceLane.drumFilterBindingId,
                                              &sourceLane.drumStutterBindingId})
                            wanted = wanted || wantsBinding(bindingFor(track, *id));
                        if(!wanted) continue;
                    }
                    // Stopped piano rolls leave pitch, gate and velocity to live input.
                    if(!isPlaying && ofxOceanodeTimelineLaneUsesNoteRoles(sourceLane.type)) continue;
                    // So do stopped Chords lanes (their gates: see rebuildEvaluationIndexes).
                    if(!isPlaying && sourceLane.type == ofxOceanodeTimelineLaneType::MultiGate &&
                       std::any_of(sourceLane.bindingIds.begin(), sourceLane.bindingIds.end(), [&](const auto& id) {
                           const auto* binding = bindingFor(track, id);
                           return binding != nullptr && zeroWhenInactiveBindingsCache.count(binding) > 0;
                       })) continue;
                    const SharedPianoPlayback* shared = nullptr;
                    if(const auto trackIt = trackEvaluationIndexes.find(&track); trackIt != trackEvaluationIndexes.end()) {
                        const auto it = trackIt->second.sharedPiano.find(&sourceLane);
                        if(it != trackIt->second.sharedPiano.end()) shared = it->second.get();
                    }
                    if(shared != nullptr && shared->first != &sourceLane) continue;
                    // Shared piano parts roll individually when their voice pool is built.
                    if(shared == nullptr && ofxOceanodeTimelineLaneChanceSilenced(sourceLane, copyContext)) {
                        if(!endingCurve) contributeRest(sourceLane);
                        continue;
                    }
                    // Before its in point or past its out point the lane is
                    // not there: what rests between events rests, the rest
                    // holds. (A shared piano part is left out note by note.)
                    if(shared == nullptr && !curvesOnly && !ofxOceanodeTimelineLaneCoversBeat(clip, sourceLane, beat)) {
                        contributeRest(sourceLane);
                        continue;
                    }
                    const auto& lane = shared == nullptr ? sourceLane : shared->lane;
                    if(inspection != nullptr) {
                        contributionLanes = {sourceLane.id};
                        if(shared != nullptr) {
                            contributionLanes.clear();
                            for(const auto* noteLane : shared->noteLanes)
                                if(std::find(contributionLanes.begin(), contributionLanes.end(), noteLane->id) == contributionLanes.end())
                                    contributionLanes.push_back(noteLane->id);
                        }
                    }
                    if(ofxOceanodeTimelineIsLfoLane(lane.type)) {
                        // The oscillator's 0..1 result through the lane's
                        // output range (always linear: no dB scale).
                        const float normalized = ofxOceanodeTimelineLfo::evaluate(lane, sourceBeat, &copyContext);
                        const float mapped = lane.valueMin + normalized * (lane.valueMax - lane.valueMin);
                        for(const auto& bindingId : lane.bindingIds) {
                            const auto* binding = bindingFor(track, bindingId);
                            if(!wantsBinding(binding) || binding->bypass) continue;
                            contribute(binding, binding->valueType == typeid(int).name()
                                ? automationText::formatInt(std::lround(mapped)) : automationText::formatFloat(mapped));
                        }
                        continue;
                    }
                    if(lane.type == ofxOceanodeTimelineLaneType::Color) {
                        // The colour of its keys, blended along each
                        // segment's sigmoid, in the form its target reads.
                        ofFloatColor color;
                        if(!ofxOceanodeTimelineColorAt(lane, sourceBeat, color)) continue;
                        for(const auto& bindingId : lane.bindingIds) {
                            const auto* binding = bindingFor(track, bindingId);
                            if(!wantsBinding(binding) || binding->bypass) continue;
                            contribute(binding, ofxOceanodeTimelineColorText(color, binding->valueType == typeid(ofColor).name()));
                        }
                        continue;
                    }
                    if(lane.type == ofxOceanodeTimelineLaneType::Wave) {
                        // Real audio, not automation -- never touches a
                        // binding/parameter at all. Handled by the dedicated
                        // wave-audio-provider pass below instead.
                        continue;
                    } else if(lane.type == ofxOceanodeTimelineLaneType::Step ||
                              lane.type == ofxOceanodeTimelineLaneType::Curve ||
                              lane.type == ofxOceanodeTimelineLaneType::MultiCurve ||
                              ofxOceanodeTimelineIsHeldValueLane(lane.type) ||
                              lane.type == ofxOceanodeTimelineLaneType::MultiSlider) {
                        std::string value;
                        const bool hasValue = lane.type == ofxOceanodeTimelineLaneType::Step
                            ? evaluateStepSequencer(lane, sourceBeat, value, retriggerGap(track, lane, clip),
                                                    ofxOceanodeTimelineClipTime::cycleIndex(clip, beat),
                                                    ofxOceanodeTimelineClipTime::sourceDuration(clip), copyEpoch)
                            : lane.type == ofxOceanodeTimelineLaneType::MultiSlider
                            ? evaluateMultiSlider(lane, sourceBeat, value)
                            : lane.type == ofxOceanodeTimelineLaneType::MultiCurve
                            ? evaluateMultiCurve(lane, sourceBeat, value, stepAhead(clip))
                            : evaluateCurve(lane, sourceBeat, value,
                                            lane.type == ofxOceanodeTimelineLaneType::Curve ? stepAhead(clip) : 0.0);
                        if(!hasValue && lane.type != ofxOceanodeTimelineLaneType::Step) continue;
                        if(!hasValue) value = "0";
                        for(const auto& bindingId : lane.bindingIds) {
                            if(const auto* binding = bindingFor(track, bindingId)) {
                                // A bypassed binding shouldn't contribute to a
                                // shared parameter's combined value at all.
                                if(binding->bypass) continue;
                                // A gate sharing this binding must still release
                                // to its rest, rather than hold the curve endpoint
                                // (or take the next clip's first value early).
                                if(curvesOnly && (zeroWhenInactiveBindingsCache.count(binding) > 0 ||
                                                  restWhenInactiveCache.count(binding) > 0)) continue;
                                contribute(binding, ofxOceanodeTimelineIsHeldValueLane(lane.type)
                                        ? (binding->valueType == typeid(int).name() ||
                                           lane.type == ofxOceanodeTimelineLaneType::Dropdown
                                            ? automationText::formatInt(std::lround(automationText::parse(value))) : value)
                                        : mapNormalizedLaneValue(lane, *binding, value));
                            }
                        }
                    } else if(lane.type == ofxOceanodeTimelineLaneType::MultiValue ||
                              lane.type == ofxOceanodeTimelineLaneType::MultiGate) {
                        // Unlike Step/Curve/PianoRoll (one lane -> one scalar
                        // stream, optionally broadcast to a vector target),
                        // these are inherently multi-component: row i always
                        // feeds vector component i of whatever this lane's
                        // bindings point at, joined into one comma-separated
                        // value exactly like the piano roll's own vector-target
                        // path below already does for pitch/gate/velocity.
                        const int rowCount = std::max(1, lane.multiRowCount);
                        std::vector<std::string> components;
                        components.reserve(rowCount);
                        // Gates: the block each row is in (NaN = none), for the
                        // per-target rolls below.
                        std::vector<double> blockStarts;
                        for(int row = 0; row < rowCount; ++row) {
                            if(lane.type == ofxOceanodeTimelineLaneType::MultiValue) {
                                float rowValue = 0.0f;
                                const bool active = row < static_cast<int>(lane.multiValueRows.size()) &&
                                    evaluateMultiValueRow(lane.multiValueRows[row], sourceBeat, rowValue);
                                components.push_back(active ? automationText::formatFloat(rowValue) : "0");
                            } else {
                                float velocity = 1.0f;
                                double blockStart = 0.0;
                                // A Turns region's Mixer solo: closed while its track is without the floor.
                                const bool active = !lane.turnSoloId.empty()
                                    ? placement.sequence != nullptr && turnSoloSilences(copyContext, *placement.sequence, lane, beat)
                                    : row < static_cast<int>(lane.multiGateRows.size()) &&
                                    evaluateMultiGateRow(lane.multiGateRows[row], sourceBeat,
                                                         retriggerGap(track, lane, clip),
                                                         clip.repeatContent ? ofxOceanodeTimelineClipTime::sourceDuration(clip) : 0.0,
                                                         &velocity, &blockStart);
                                components.push_back(!active ? "0" : velocity >= 1.0f ? "1" : automationText::formatFloat(velocity));
                                blockStarts.push_back(active ? blockStart : std::numeric_limits<double>::quiet_NaN());
                            }
                        }
                        const std::string value = joinAutomationValues(components);
                        for(const auto& bindingId : lane.bindingIds) {
                            if(const auto* binding = bindingFor(track, bindingId)) {
                                if(binding->bypass) continue;
                                const auto chance = lane.type == ofxOceanodeTimelineLaneType::MultiGate
                                    ? lane.targetProbability.find(binding->parameterPath) : lane.targetProbability.end();
                                if(chance == lane.targetProbability.end() || chance->second >= 1.0f) {
                                    contribute(binding, value);
                                    continue;
                                }
                                // Blocks this target's roll leaves out rest at 0.
                                auto reached = components;
                                const int64_t cycle = ofxOceanodeTimelineClipTime::cycleIndex(clip, beat);
                                for(int row = 0; row < rowCount; ++row) {
                                    if(std::isnan(blockStarts[row])) continue;
                                    if(!toggleTargetPasses(lane, binding->parameterPath, chance->second,
                                                           blockStarts[row], row, cycle, copyEpoch)) reached[row] = "0";
                                }
                                contribute(binding, joinAutomationValues(reached));
                            }
                        }
                    } else if(lane.type == ofxOceanodeTimelineLaneType::DrumGrid) {
                        // Drum Grid: row r drives component row.slot of the
                        // instrument's Gate (its velocity while a hit is open)
                        // and Pitch (60 + the step's offset, held after the gate
                        // closes so a tail keeps its tuning).
                        const int64_t repeat = ofxOceanodeTimelineClipTime::cycleIndex(clip, beat);
                        const double content = ofxOceanodeTimelineClipTime::sourceDuration(clip);
                        const double gap = retriggerGap(track, lane, clip);
                        int instrumentVoices = 0;
                        if(const auto trackIt = trackEvaluationIndexes.find(&track); trackIt != trackEvaluationIndexes.end()) {
                            const auto it = trackIt->second.drumOutputWidth.find(&lane);
                            if(it != trackIt->second.drumOutputWidth.end()) instrumentVoices = it->second;
                            else { int voices = 0; bool kit = false; pianoLaneVoicesAndKit(track, lane, voices, kit, &instrumentVoices); }
                        }
                        // (This repeat's rows: a generator's, or the written ones.)
                        // (A track in the chance dialogue: its Relations, Turns, phrases, Density and Chance decide each hit.
                        // Its rows are copied then: deciding a hit may read another Drum Grid, whose generator may hand
                        // out other rows meanwhile.)
                        const bool drumDecided = drumTrackInDialogue(placement.sequence, track);
                        std::vector<ofxOceanodeTimelineDrumRow> drumRowsKept;
                        if(drumDecided) drumRowsKept = ofxOceanodeTimelineDrumRowsPlayed(lane, repeat, copyEpoch, content);
                        const auto& drumRows = drumDecided ? drumRowsKept : ofxOceanodeTimelineDrumRowsPlayed(lane, repeat, copyEpoch, content);
                        ofxOceanodeTimelineDrumGrid::HitGate drumDecides;
                        if(drumDecided)
                            drumDecides = [&](const ofxOceanodeTimelineDrumRow& hitRow, const ofxOceanodeTimelineDrumStep& step,
                                              int64_t hitRepeat, int64_t hitCycle, double start) {
                                return drumHitSounds(copyContext, *placement.sequence, track, clip, lane, hitRow, step, hitRepeat, hitCycle, start);
                            };
                        int width = std::max(1, instrumentVoices);
                        for(const auto& row : drumRows) width = std::max(width, row.slot + 1);
                        std::vector<float> gates(static_cast<size_t>(width), 0.0f);
                        std::vector<int> pitches(static_cast<size_t>(width), ofxOceanodeTimelineDrumGrid::kBasePitch);
                        std::vector<float> durations(static_cast<size_t>(width), 1.0f);
                        std::vector<float> filters(static_cast<size_t>(width), 0.0f);
                        std::vector<float> stutters(static_cast<size_t>(width), 0.0f);
                        std::vector<uint8_t> pitchSet(static_cast<size_t>(width), 0);
                        float scalarGate = 0.0f, scalarDuration = 1.0f, scalarFilter = 0.0f, scalarStutter = 0.0f;
                        int scalarPitch = ofxOceanodeTimelineDrumGrid::kBasePitch;
                        bool scalarSounding = false;
                        for(size_t r = 0; r < drumRows.size(); ++r) {
                            const auto& row = drumRows[r];
                            float gate = 0.0f;
                            int pitch = ofxOceanodeTimelineDrumGrid::kBasePitch;
                            float duration = 1.0f, filter = 0.0f, stutter = 0.0f;
                            const bool open = ofxOceanodeTimelineDrumGrid::rowStateAt(lane, row, sourceBeat, repeat, content,
                                                                                      gap, copyEpoch, gate, pitch, &duration, &filter, &stutter,
                                                                                      drumDecided ? &drumDecides : nullptr) &&
                                              isPlaying && ofxOceanodeTimelineDrumGrid::rowAudible(lane, row);
                            const size_t slot = static_cast<size_t>(std::max(0, row.slot));
                            if(open) gates[slot] = std::max(gates[slot], gate);
                            if(!pitchSet[slot] || open) { pitches[slot] = pitch; durations[slot] = duration; filters[slot] = filter; stutters[slot] = stutter; pitchSet[slot] = 1; }
                            if(r == 0) { scalarPitch = pitch; scalarDuration = duration; scalarFilter = filter; scalarStutter = stutter; }
                            if(open && !scalarSounding) {
                                scalarSounding = true; scalarGate = gate; scalarPitch = pitch; scalarDuration = duration; scalarFilter = filter;
                                scalarStutter = stutter;
                            }
                        }
                        // Role 0 pitch, 1 gate, 2 duration, 3 filter (held like the pitch;
                        // before any hit 1 and 0).
                        const std::string roleBindingIds[] = {lane.pianoPitchBindingId, lane.pianoGateBindingId,
                                                              lane.drumDurationBindingId, lane.drumFilterBindingId,
                                                              lane.drumStutterBindingId};
                        auto heldText = [&](size_t role, size_t slot) {
                            if(role == 2) return slot < durations.size() ? automationText::formatFloat(durations[slot]) : std::string("1");
                            if(role == 3) return slot < filters.size() ? automationText::formatFloat(filters[slot]) : std::string("0");
                            if(role == 4) return slot < stutters.size() ? automationText::formatFloat(stutters[slot]) : std::string("0");
                            return automationText::formatInt(slot < pitches.size() ? pitches[slot] : ofxOceanodeTimelineDrumGrid::kBasePitch);
                        };
                        for(size_t role = 0; role < 5; ++role) {
                            const auto* binding = bindingFor(track, roleBindingIds[role]);
                            if(binding == nullptr || binding->bypass) continue;
                            const auto& type = binding->valueType;
                            const bool vectorTarget = type == typeid(std::vector<float>).name() ||
                                type == typeid(std::vector<int>).name() ||
                                type == typeid(std::vector<bool>).name() ||
                                type == typeid(std::vector<std::string>).name();
                            const bool levelGate = type == typeid(float).name() || type == typeid(std::vector<float>).name();
                            auto gateText = [&](float level) -> std::string {
                                if(level <= 0.0f) return "0";
                                return !levelGate || level >= 1.0f ? std::string("1") : automationText::formatFloat(level);
                            };
                            std::string value;
                            if(vectorTarget) {
                                // As wide as the target already is, so nothing broadcasts.
                                size_t outputWidth = static_cast<size_t>(width);
                                if(auto* parameter = findParameterCached(binding->parameterPath)) {
                                    if(type == typeid(std::vector<float>).name())
                                        outputWidth = std::max(outputWidth, parameter->cast<std::vector<float>>().getParameter().get().size());
                                    else if(type == typeid(std::vector<int>).name())
                                        outputWidth = std::max(outputWidth, parameter->cast<std::vector<int>>().getParameter().get().size());
                                }
                                std::vector<std::string> slotValues;
                                slotValues.reserve(std::max<size_t>(2, outputWidth));
                                for(size_t slot = 0; slot < outputWidth; ++slot) {
                                    if(role == 1) slotValues.push_back(slot < static_cast<size_t>(width) ? gateText(gates[slot]) : std::string("0"));
                                    else slotValues.push_back(heldText(role, slot));
                                }
                                if(slotValues.size() == 1) slotValues.push_back(role == 1 ? std::string("0") : heldText(role, slotValues.size()));
                                value = joinAutomationValues(slotValues);
                            } else {
                                value = role == 1 ? gateText(scalarSounding ? scalarGate : 0.0f)
                                      : role == 2 ? automationText::formatFloat(scalarDuration)
                                      : role == 3 ? automationText::formatFloat(scalarFilter)
                                      : role == 4 ? automationText::formatFloat(scalarStutter) : automationText::formatInt(scalarPitch);
                            }
                            contribute(binding, std::move(value));
                        }
                    } else {
                        // Piano roll: every note plays in its own voice slot (see
                        // computePianoVoicing), so a held note keeps its voice.
                        ofxOceanodeTimelinePianoVoicing localVoicing;
                        const ofxOceanodeTimelinePianoVoicing* voicing = shared == nullptr ? nullptr : &shared->voicing;
                        if(const auto trackIt = trackEvaluationIndexes.find(&track); trackIt != trackEvaluationIndexes.end()) {
                            const auto it = trackIt->second.pianoVoicing.find(&lane);
                            if(it != trackIt->second.pianoVoicing.end() && it->second.slot.size() == lane.pianoNotes.size())
                                voicing = &it->second;
                        }
                        if(voicing == nullptr) {
                            // Notes edited since the indexes were built.
                            computeLaneVoicing(track, clip, lane, localVoicing);
                            if(followsLiveHarmony(lane, placement.sequence)) localVoicing.chance = true;
                            voicing = &localVoicing;
                        }
                        const int64_t pianoRepeat = ofxOceanodeTimelineClipTime::cycleIndex(clip, beat);
                        // The track's chance controls. A Chance below 1 rolls every note:
                        // this repeat's voices are then the ones of the notes that pass.
                        const auto trackChance = ofxOceanodeTimelineChanceControls::of(track.channelCanvas, track.channelSource);
                        const bool rolled = voicing->chance || trackChance.chance < 1.0f || !track.relations.empty() || track.gatesPhrases() ||
                                            (placement.sequence != nullptr && !placement.sequence->turns.regions.empty()) ||
                                            ofxOceanodeTimelineDensityRollsNotes(placement.sequence, track);
                        const double pianoCycle = static_cast<double>(pianoRepeat);
                        // With chance notes, only those sounding in this repeat
                        // hold a voice: a failed note neither cuts the one before
                        // it nor moves the slot's pitch. Mutating notes play as
                        // this repeat changed them.
                        // Source beats map to timeline beats linearly around the
                        // playhead (clipSourceBeat's inverse within this repeat).
                        const double timelinePerSource = placement.map.ratio / std::max(kEpsilon, sourcePerTimelineBeat(clip));
                        auto timelineBeatOf = [&](double noteSourceBeat) {
                            return beatPosition + (noteSourceBeat - sourceBeat) * timelinePerSource;
                        };
                        const bool loopWraps = loopEnabled && context.pass > 0 &&
                            loopEndBeat > loopStartBeat + kEpsilon && beatPosition >= loopStartBeat - kEpsilon &&
                            beatPosition < loopEndBeat;
                        // After a loop wrap a voice may still be releasing the last note
                        // it played before the loop end: until it opens a note of this
                        // pass it keeps that note's pitch and velocity (as that pass
                        // rolled them), so the tail is not moved to another pitch.
                        std::vector<uint8_t> carried;
                        std::vector<int> carriedPitch;
                        std::vector<float> carriedVelocity;
                        std::vector<std::map<std::string,float>> carriedValues;
                        auto carryFrom = [&](const ofxOceanodeTimelinePianoVoicing& from,
                                             const std::vector<ofxOceanodeTimelinePianoNote>& fromNotes) {
                            const size_t slots = from.slotNotes.size();
                            carried.assign(slots, 0);
                            carriedPitch.assign(slots, 0);
                            carriedVelocity.assign(slots, 0.0f);
                            if(!lane.expressionIds.empty()) carriedValues.resize(slots);
                            for(size_t slot = 0; slot < slots; ++slot) {
                                const auto& slotNotes = from.slotNotes[slot];
                                for(auto it = slotNotes.rbegin(); it != slotNotes.rend(); ++it) {
                                    if(*it >= fromNotes.size() || timelineBeatOf(fromNotes[*it].startBeat) >= loopEndBeat - 1e-6) continue;
                                    carried[slot] = 1;
                                    carriedPitch[slot] = fromNotes[*it].pitch;
                                    carriedVelocity[slot] = fromNotes[*it].velocity;
                                    if(!carriedValues.empty()) carriedValues[slot]=fromNotes[*it].expression;
                                    break;
                                }
                            }
                        };
                        if(loopWraps && !clip.repeatContent) {
                            if(rolled) {
                                // Copied out before this pass's playback is asked for
                                // (the cache may drop one for the other).
                                auto previousContext = context;
                                --previousContext.pass;
                                const auto& before = repeatPlayback(placement.contextFrom(previousContext), track, clip, lane, shared, pianoRepeat, placement.sequence);
                                carryFrom(before.voicing, before.mutated ? before.lane.pianoNotes : lane.pianoNotes);
                            } else carryFrom(*voicing, lane.pianoNotes);
                        }
                        const auto* playedNotes = &lane.pianoNotes;
                        if(rolled) {
                            const auto& played = repeatPlayback(copyContext, track, clip, lane, shared, pianoRepeat, placement.sequence);
                            voicing = &played.voicing;
                            if(played.mutated) playedNotes = &played.lane.pianoNotes;
                        }
                        const auto& notes = *playedNotes;
                        // Each note's chance: the written note's at its place, or the
                        // played note's own when a tool drew another number of them.
                        const auto& chanceNotes = notes.size() == lane.pianoNotes.size() ? lane.pianoNotes : notes;
                        const double noteGap = retriggerGap(track, lane, clip);
                        // The timeline loop wraps back onto a note at its start
                        // while its slot still sounds the note running to the
                        // loop end (legato across the wrap): after the first
                        // pass, that note waits the gap too, or the gate never
                        // closes and the instrument does not strike again.
                        auto loopRetrigger = [&](size_t n) {
                            if(!loopWraps || voicing->slot[n] < 0) return false;
                            if(std::abs(timelineBeatOf(notes[n].startBeat) - loopStartBeat) > 1e-6) return false;
                            const auto& slotNotes = voicing->slotNotes[voicing->slot[n]];
                            return std::any_of(slotNotes.begin(), slotNotes.end(), [&](size_t other) {
                                return timelineBeatOf(voicing->end[other]) >= loopEndBeat - 1e-6;
                            });
                        };
                        // Where a note's gate opens: after the retrigger gap when
                        // its slot was still busy, so the instrument sees an edge.
                        auto openAt = [&](size_t n) {
                            const bool gap = voicing->retrigger[n] || (voicing->wrapRetrigger[n] && pianoCycle > 0.0) ||
                                             loopRetrigger(n);
                            return notes[n].startBeat + (gap ? noteGap : 0.0);
                        };
                        // The lane's gate delay, in the clip's source beats: a note's
                        // pitch and handles are set where it opens, its gate this much later.
                        // (scheduledRetriggerGapBeats is 3 ms of main-timeline beats.)
                        const double gateDelay = lane.pianoGateDelayMs <= 0.0f ? 0.0
                            : scheduledRetriggerGapBeats / 0.003 * (static_cast<double>(lane.pianoGateDelayMs) / 1000.0) / placement.map.ratio * sourcePerTimelineBeat(clip);
                        const int slotCount = static_cast<int>(voicing->slotNotes.size());
                        const int width = voicing->width;
                        // Per slot: the note sounding now (-1: none), and the note
                        // whose pitch/velocity the slot holds (the last one opened;
                        // before any, the previous repeat's last or the first one).
                        std::vector<long long> sounding(width, -1), held(width, -1);
                        std::vector<uint8_t> opened(width, 0);   // a note of this pass has opened there
                        for(int slot = 0; slot < std::min(width, slotCount); ++slot) {
                            const auto& slotNotes = voicing->slotNotes[slot];
                            if(slotNotes.empty()) continue;
                            // In start order, and a note never opens before it
                            // starts: skip straight past every note starting later.
                            const auto startsLater = std::upper_bound(slotNotes.begin(), slotNotes.end(), sourceBeat,
                                [&](double beat, size_t n) { return beat < notes[n].startBeat; });
                            for(auto it = std::make_reverse_iterator(startsLater); it != slotNotes.rend(); ++it) {
                                if(openAt(*it) > sourceBeat) continue;
                                held[slot] = static_cast<long long>(*it);
                                opened[slot] = 1;
                                // (With a gate delay the gate never opens in the evaluation that first sets the note's
                                // pitch: a frame longer than the delay would carry both, and a synth that smooths its
                                // pitch would glide into the note. It opens in the next one.)
                                const bool pitchSentBefore = gateDelay <= 0.0 || !std::isfinite(previousBeat) || previousBeat > beatPosition ||
                                                             timelineBeatOf(openAt(*it)) <= previousBeat + 1e-9;
                                if(isPlaying && pitchSentBefore && sourceBeat < voicing->end[*it] && sourceBeat >= openAt(*it) + gateDelay - 1e-9 &&
                                   pianoNoteSounds(copyEpoch, placement.sequence, track, clip,
                                       shared == nullptr ? lane : *shared->noteLanes[*it], chanceNotes[*it], pianoRepeat,
                                       ofxOceanodeTimelinePianoChanceAt(shared == nullptr ? lane : *shared->noteLanes[*it],
                                                                        chanceNotes[*it].startBeat) * trackChance.chance,
                                       pianoRelationScale(copyContext, placement.sequence, clip, shared == nullptr ? lane : *shared->noteLanes[*it],
                                                          pianoRepeat, chanceNotes[*it].startBeat, trackChance.relation, &track)) &&
                                   (shared == nullptr || ofxOceanodeTimelineLaneCoversBeat(clip, *shared->noteLanes[*it], beat)))
                                    sounding[slot] = static_cast<long long>(*it);
                                break;
                            }
                            if(held[slot] < 0)
                                held[slot] = static_cast<long long>(clip.repeatContent ? slotNotes.back() : slotNotes.front());
                        }
                        // A scalar target plays the latest note (mono, last-note priority).
                        long long latestSounding = -1, latestHeld = -1;
                        for(int slot = 0; slot < width; ++slot) {
                            auto later = [&](long long a, long long b) {
                                return b < 0 || (a >= 0 && openAt(static_cast<size_t>(a)) > openAt(static_cast<size_t>(b)));
                            };
                            if(sounding[slot] >= 0 && later(sounding[slot], latestSounding)) latestSounding = sounding[slot];
                            if(held[slot] >= 0 && later(held[slot], latestHeld)) latestHeld = held[slot];
                        }

                        // Slide notes, in start order: a note held in a slot has
                        // glided, by now, towards every slide that began while it
                        // sounded (linear over the slide's length, then it stays).
                        std::vector<size_t> slides;
                        for(size_t n = 0; n < notes.size(); ++n)
                            if(notes[n].slide && notes[n].startBeat <= sourceBeat) slides.push_back(n);
                        std::sort(slides.begin(), slides.end(), [&](size_t a, size_t b) { return notes[a].startBeat < notes[b].startBeat; });
                        struct SlideValue { bool active = false; double pitch = 0.0; float velocity = 1.0f; std::map<std::string, float> expression; };
                        auto slideOf = [&](long long heldNote) {
                            SlideValue out;
                            if(heldNote < 0 || slides.empty() || notes[heldNote].slide) return out;
                            const auto& base = notes[heldNote];
                            for(const size_t s : slides) {
                                const auto& slide = notes[s];
                                if(slide.startBeat < base.startBeat - 1e-6 || slide.startBeat >= voicing->end[heldNote] - 1e-6) continue;
                                if(!out.active) { out.active = true; out.pitch = base.pitch; out.velocity = base.velocity; out.expression = base.expression; }
                                // A chord moves in parallel: by the interval from the
                                // note, of those sounding then, nearest the slide's key.
                                int nearest = base.pitch;
                                for(size_t n = 0; n < notes.size(); ++n) {
                                    if(notes[n].slide || voicing->slot[n] < 0) continue;
                                    if(notes[n].startBeat > slide.startBeat + 1e-6 || voicing->end[n] <= slide.startBeat + 1e-6) continue;
                                    if(std::abs(notes[n].pitch - slide.pitch) < std::abs(nearest - slide.pitch)) nearest = notes[n].pitch;
                                }
                                const double amount = std::clamp((sourceBeat - slide.startBeat) / std::max(1e-6, slide.durationBeats), 0.0, 1.0);
                                out.pitch += (slide.pitch + (base.pitch - nearest) - out.pitch) * amount;
                                out.velocity += (slide.velocity - out.velocity) * static_cast<float>(amount);
                                for(const auto& id : lane.expressionIds) {
                                    const auto target = slide.expression.find(id);
                                    float& value = out.expression.try_emplace(id, 0.5f).first->second;
                                    value += ((target == slide.expression.end() ? 0.5f : target->second) - value) * static_cast<float>(amount);
                                }
                            }
                            return out;
                        };

                        // An instrument's gate is a level: without a velocity input
                        // it carries the velocity. Other targets get 1 (a trigger).
                        const bool gateCarriesVelocity = voicing->instrument &&
                            bindingFor(track, lane.pianoVelocityBindingId) == nullptr;
                        const std::string roleBindingIds[] = {
                            lane.pianoPitchBindingId,
                            lane.pianoGateBindingId,
                            lane.pianoVelocityBindingId
                        };
                        for(size_t role = 0; role < 3+lane.expressionIds.size(); ++role) {
                            const auto* binding = bindingFor(track, role<3 ? roleBindingIds[role] : lane.expressionIds[role-3]);
                            if(binding == nullptr || binding->bypass) continue;
                            const auto& type = binding->valueType;
                            const bool vectorTarget = type == typeid(std::vector<float>).name() ||
                                type == typeid(std::vector<int>).name() ||
                                type == typeid(std::vector<bool>).name() ||
                                type == typeid(std::vector<std::string>).name();
                            const bool levelGate = gateCarriesVelocity &&
                                (type == typeid(float).name() || type == typeid(std::vector<float>).name());
                            // Each handle follows the same voice, retrigger gap and loop carry as pitch.
                            float lo=0,hi=1;
                            if(role>=3) {
                                auto* p=findParameterCached(binding->parameterPath);
                                if(!p || p->valueType()!=type) continue;
                                if(type==typeid(float).name()){
                                    auto& t=p->cast<float>().getParameter();lo=t.getMin();hi=t.getMax();
                                }else if(type==typeid(int).name()){
                                    auto& t=p->cast<int>().getParameter();lo=t.getMin();hi=t.getMax();
                                }else if(type==typeid(std::vector<float>).name()){
                                    auto& t=p->cast<std::vector<float>>().getParameter();
                                    if(!t.getMin().empty() && !t.getMax().empty()){lo=t.getMin()[0];hi=t.getMax()[0];}
                                }else if(type==typeid(std::vector<int>).name()){
                                    auto& t=p->cast<std::vector<int>>().getParameter();
                                    if(!t.getMin().empty() && !t.getMax().empty()){lo=t.getMin()[0];hi=t.getMax()[0];}
                                }
                            }
                            auto expressionValue=[&](const auto& values){
                                auto it=values.find(binding->id);
                                float v=it==values.end()?.5f:it->second;
                                float actual=lo*(1-v)+hi*v;
                                if(type==typeid(int).name() || type==typeid(std::vector<int>).name())actual=std::round(actual);
                                if(type==typeid(bool).name() || type==typeid(std::vector<bool>).name())actual=v>=.5f;
                                return automationText::formatFloat(actual);
                            };
                            // One slot's value for this role.
                            auto valueOf = [&](long long soundingNote, long long heldNote) -> std::string {
                                if(role == 1) {
                                    if(soundingNote < 0) return "0";
                                    if(!levelGate) return std::string("1");
                                    // (a slide moves the level too, where the gate carries it)
                                    const SlideValue slid = slideOf(soundingNote);
                                    // (and the lane's level shape, over the note as it sounds)
                                    const auto& shaped = shared == nullptr ? lane : *shared->noteLanes[soundingNote];
                                    const float factor = shaped.pianoShapeKind == 0 ? 1.0f
                                        : pianoShapeFactor(shaped, notes[soundingNote].startBeat, voicing->end[soundingNote], sourceBeat, pianoCycle, copyEpoch,
                                                           ofxOceanodeTimelineChanceControls::noteLane(shaped.id) *
                                                           pianoRelationScale(copyContext, placement.sequence, clip, shaped, pianoRepeat,
                                                                              notes[soundingNote].startBeat, trackChance.relation, &track, 0, 2));
                                    return automationText::formatFloat((slid.active ? slid.velocity : notes[soundingNote].velocity) * factor);
                                }
                                if(heldNote < 0) return std::string();
                                const SlideValue slid = slideOf(heldNote);
                                if(role == 2) return automationText::formatFloat(slid.active ? slid.velocity : notes[heldNote].velocity);
                                if(role>=3)return expressionValue(slid.active ? slid.expression : notes[heldNote].expression);
                                // A pitch between keys only where the target takes one.
                                if(slid.active && (type == typeid(float).name() || type == typeid(std::vector<float>).name()))
                                    return automationText::formatFloat(static_cast<float>(slid.pitch));
                                return automationText::formatInt(slid.active ? static_cast<int>(std::lround(slid.pitch)) : notes[heldNote].pitch);
                            };
                            std::string value;
                            if(vectorTarget) {
                                // As wide as the target already is, so a short list
                                // (a mono lane on a 4-voice synth) is never broadcast
                                // to every voice: the extra voices stay closed.
                                size_t outputWidth = static_cast<size_t>(std::max(width, voicing->outputWidth));
                                // An instrument of one voice (a plain SynthDef behind a
                                // macro's single-value pin, a mono synth): one value,
                                // which it spreads to every channel. Two would be two
                                // channels, the second silent.
                                const bool oneVoice = voicing->instrument && !voicing->kit &&
                                                      voicing->outputWidth <= 1 && width <= 1;
                                // What each voice holds now: a voice this clip plays no
                                // note on keeps it (another clip's release still sounds
                                // there, at its own pitch).
                                std::vector<float> holding;
                                if(auto* parameter = findParameterCached(binding->parameterPath)) {
                                    if(type == typeid(std::vector<float>).name()) {
                                        holding = parameter->cast<std::vector<float>>().getParameter().get();
                                        if(!oneVoice) outputWidth = std::max(outputWidth, holding.size());
                                    } else if(type == typeid(std::vector<int>).name()) {
                                        const auto& values = parameter->cast<std::vector<int>>().getParameter().get();
                                        holding.assign(values.begin(), values.end());
                                        if(!oneVoice) outputWidth = std::max(outputWidth, values.size());
                                    }
                                }
                                std::vector<std::string> slotValues;
                                slotValues.reserve(outputWidth);
                                for(size_t slot = 0; slot < outputWidth; ++slot) {
                                    std::string slotValue = slot < static_cast<size_t>(width)
                                        ? valueOf(sounding[slot], held[slot]) : std::string(role == 1 ? "0" : "");
                                    // Still on the note it played before the loop wrapped.
                                    if(role != 1 && slot < static_cast<size_t>(width) && !opened[slot] &&
                                       slot < carried.size() && carried[slot])
                                        slotValue = role>=3 ? expressionValue(carriedValues[slot]) : role == 0 ? automationText::formatInt(carriedPitch[slot])
                                                              : automationText::formatFloat(carriedVelocity[slot]);
                                    // A slot with no notes: what it holds, else like slot 0.
                                    if(slotValue.empty() && slot < holding.size())
                                        slotValue = role == 0 && type == typeid(std::vector<int>).name()
                                            ? automationText::formatInt(static_cast<int>(std::lround(holding[slot])))
                                            : automationText::formatFloat(holding[slot]);
                                    if(slotValue.empty()) slotValue = slotValues.empty() ? (role == 0 ? "60" : "0") : slotValues.front();
                                    slotValues.push_back(std::move(slotValue));
                                }
                                if(slotValues.size() == 1 && !oneVoice) slotValues.push_back(role == 1 ? "0" : slotValues.front());
                                value = joinAutomationValues(slotValues);
                            } else {
                                value = valueOf(latestSounding, latestSounding >= 0 ? latestSounding : latestHeld);
                                if(value.empty()) continue;
                                if(role == 2) {
                                    const auto note = latestSounding >= 0 ? latestSounding : latestHeld;
                                    const auto& valueLane = shared != nullptr && note >= 0
                                        ? *shared->noteLanes[static_cast<size_t>(note)] : lane;
                                    value = mapNormalizedLaneValue(valueLane, *binding, value);
                                }
                            }
                            contribute(binding, std::move(value));
                        }
                    }
                }
            }
        }
    }

    // Lanes inside one clip use the binding's blend mode (for example, a
    // Multiply binding shared by a Curve and a piano Gate evaluates as
    // curve * gate). Where clips on one row overlap, the last one wins: the
    // clip that starts latest (then the later one in the track) is the one
    // heard. Finally, expose one contribution per binding for
    // cross-track/cross-binding blending: macro timelines first, the main
    // timeline last, so it layers on top of them with its bindings' modes.
    for(const auto* sequence : evaluatedSequences()) {
    // The other copy of a macro playing now stays out (its rests too).
    if(const auto* played = playedMacroOf(*sequence); played != nullptr &&
       placed.count(sequence) == 0 && placedTimelines.count(timeSourceId({played->canvas, played->timeline})) > 0) continue;
    for(const auto& track : sequence->tracks) {
        const auto trackIndexIt = trackEvaluationIndexes.find(&track);
        for(const auto& binding : track.bindings) {
            if(!wantsBinding(&binding)) continue;
            const bool inspectBinding = inspection != nullptr && binding.parameterPath == inspection->parameterPath;
            if(inspectBinding) inspection->bindings.push_back({track.id, binding.id, {}, binding.mode,
                binding.bypass, binding.hasLiveOverride, false});
            if(binding.bypass) continue;
            const auto clipsIt = bindingClipValues.find(&binding);
            std::string value;
            if(binding.hasLiveOverride) value = binding.liveOverrideValue;
            else if(clipsIt != bindingClipValues.end()) {
                const LaneContributions* winner = nullptr;
                const ofxOceanodeTimelineClip* winningClip = nullptr;
                std::pair<double, size_t> winnerOrder{-1.0, 0};
                for(const auto& clipEntry : clipsIt->second) {
                    size_t clipIndex = 0;
                    if(trackIndexIt != trackEvaluationIndexes.end()) {
                        const auto orderIt = trackIndexIt->second.clipOrder.find(clipEntry.first);
                        if(orderIt != trackIndexIt->second.clipOrder.end()) clipIndex = orderIt->second;
                    }
                    const auto end = endingCurveClips.find(clipEntry.first);
                    const bool ending = end != endingCurveClips.end();
                    const std::pair<double, size_t> order{ending ? end->second : clipEntry.first->startBeat, clipIndex};
                    const bool winnerEnding = endingCurveClips.count(winningClip) > 0;
                    if(winner == nullptr || (winnerEnding && !ending) || (winnerEnding == ending && order > winnerOrder)) {
                        winner = &clipEntry.second;
                        winningClip = clipEntry.first;
                        winnerOrder = order;
                    }
                }
                if(winner != nullptr) value = combineAutomationValues(*winner, binding.valueType);
                if(inspectBinding && winningClip != nullptr)
                    for(auto& contribution : inspection->contributions)
                        if(contribution.trackId == track.id && contribution.bindingId == binding.id)
                            contribution.winningClip = contribution.clipId == winningClip->id;
                if(value.empty()) continue;
            }
            else if(isPlaying && zeroWhenInactiveBindingsCache.count(&binding) > 0) value = "0";
            else if(const auto rest = restWhenInactiveCache.find(&binding); isPlaying && rest != restWhenInactiveCache.end())
                value = rest->second;
            else continue;
            if(inspectBinding) {
                inspection->bindings.back().value = value;
                inspection->bindings.back().active = true;
            }
            activeValues[binding.parameterPath].emplace_back(binding.mode, std::move(value));
        }
    }
    }

}

// Resolves the value one parameter should hold, given every binding that
// points at it and a set of evaluated lane contributions. Shared by
// applyAutomation() (this frame's value) and by the scheduler (the value at a
// beat that has not been reached yet) so the two can never disagree.
bool ofxOceanodeTimelineManager::computeParameterValue(
        const std::vector<ofxOceanodeTimelineParameterBinding*>& bindings,
        const ActiveValueMap& activeValues,
        ofxOceanodeAbstractParameter* parameter,
        std::string& outValue) const {
    if(parameter == nullptr) return false;
    const ofxOceanodeTimelineParameterBinding* defaultBinding = nullptr;
    for(const auto* binding : bindings) {
        if(binding != nullptr && !binding->bypass) { defaultBinding = binding; break; }
    }
    if(defaultBinding == nullptr) return false;
    const auto valuesIt = activeValues.find(defaultBinding->parameterPath);
    // Outside every clip the parameter holds its last value: nothing is
    // written, so it can also be changed by hand between clips.
    if(valuesIt == activeValues.end()) return false;
    std::string value;
    if(&activeValues == &activeAutomationValues) {
        auto& combined = combinedValues[valuesIt->first];
        if(combined.revision != activeValuesRevision || combined.valueType != defaultBinding->valueType) {
            combined.value = combineAutomationValues(valuesIt->second, defaultBinding->valueType);
            combined.valueType = defaultBinding->valueType;
            combined.revision = activeValuesRevision;
        }
        value = combined.value;
    } else value = combineAutomationValues(valuesIt->second, defaultBinding->valueType);
    value = broadcastScalarNumericVectorValue(*parameter, value, defaultBinding->valueType);
    if(defaultBinding->clampToParameterRange)
        value = clampValueToParameterRange(*parameter, value, defaultBinding->valueType);
    outValue = std::move(value);
    return true;
}

ofxOceanodeTimelineTargetInspection ofxOceanodeTimelineManager::inspectTarget(
        const ofxOceanodeTimelineSequence& sequence, const std::string& path, double beat, bool isPlaying) const {
    if(auto* engine = const_cast<ofxOceanodeTimelineManager*>(this)->syncedEnginePlaying(sequence))
        return engine->inspectTarget(absolutePathOf(sequence, path), beat, isPlaying);
    return inspectTarget(path, beat, isPlaying);
}

ofxOceanodeTimelineTargetInspection ofxOceanodeTimelineManager::inspectTarget(
        const std::string& path, double beat, bool isPlaying) const {
    ofxOceanodeTimelineTargetInspection result;
    result.parameterPath = path;
    if(container == nullptr) { result.missingTarget = true; return result; }
    if(!isEngine()) {
        // Playback is an engine's: the one playing the edit target (current
        // with it, made if need be), else the one whose value lands on the
        // path. Nothing plays here otherwise: the path is not written.
        auto* self = const_cast<ofxOceanodeTimelineManager*>(this);
        ofxOceanodeTimelineManager* engine = editTarget.timeline.empty() ? nullptr : self->syncedEngine(editTarget);
        if(engine == nullptr) {
            const auto found = lastDriverForPath.find(path);
            if(found != lastDriverForPath.end()) engine = const_cast<ofxOceanodeTimelineManager*>(found->second);
        }
        if(engine != nullptr) return engine->inspectTarget(path, beat, isPlaying);
    }
    // UI edits can change public model objects between updates. Rebuild only
    // derived indexes, never parameter ranges or the scheduler's state.
    const_cast<ofxOceanodeTimelineManager*>(this)->ensureEvaluationIndexes();
    ActiveValueMap values;
    collectActiveValues(playContext, beat, isPlaying, false, values, &result);
    auto* parameter = findParameterCached(path);
    result.missingTarget = parameter == nullptr;
    const auto it = bindingsByPathCache.find(path);
    if(it == bindingsByPathCache.end()) return result;
    const ofxOceanodeTimelineParameterBinding* authoritative = nullptr;
    for(const auto* binding : it->second)
        if(!binding->bypass) { authoritative = binding; break; }
    if(authoritative != nullptr) {
        result.clampEnabled = authoritative->clampToParameterRange;
        const auto active = values.find(path);
        if(active != values.end()) {
            result.unclampedValue = combineAutomationValues(active->second, authoritative->valueType);
            if(parameter != nullptr)
                result.unclampedValue = broadcastScalarNumericVectorValue(*parameter, result.unclampedValue, authoritative->valueType);
        }
    }
    result.writesValue = computeParameterValue(it->second, values, parameter, result.value);
    result.clamped = result.writesValue && result.value != result.unclampedValue;
    return result;
}


uint64_t ofxOceanodeTimelineManager::lanePlaybackSignature(const ofxOceanodeTimelineLane& lane) {
    ChangeHash hash;
    hash.add(lane.type);
    hash.add(lane.muted); hash.add(lane.solo); hash.add(lane.chance); hash.add(lane.drivesTrackSolo);
    hash.add(lane.windowInBeats); hash.add(lane.windowOutBeats);
    for(const auto& [path, probability] : lane.targetProbability) { hash.add(path); hash.add(probability); }
    hash.add(lane.bindingIds.size());
    for(const auto& id : lane.bindingIds) hash.add(id);
    hash.add(lane.step.steps.size());
    for(const auto& step : lane.step.steps) {
        hash.add(step.startBeat); hash.add(step.durationBeats); hash.add(step.value); hash.add(step.probability); hash.add(step.velocity);
    }
    hash.add(lane.stepCount); hash.add(lane.beatsPerStep); hash.add(lane.valueMin); hash.add(lane.valueMax);
    hash.add(lane.probabilityEnabled); hash.add(lane.behavior); hash.add(lane.probabilitySeed);
    hash.add(lane.pianoLowPitch); hash.add(lane.pianoHighPitch);
    for(const auto& id:lane.expressionIds)hash.add(id);
    hash.add(lane.pianoPitchBindingId); hash.add(lane.pianoGateBindingId); hash.add(lane.pianoVelocityBindingId);
    hash.add(lane.drumDurationBindingId); hash.add(lane.drumFilterBindingId); hash.add(lane.drumStutterBindingId);
    hash.add(lane.pianoGateDelayMs);
    hash.add(lane.pianoShapeKind); hash.add(lane.pianoShapeChance); hash.add(lane.pianoShapeLow); hash.add(lane.pianoShapeAttackMin); hash.add(lane.pianoShapeAttackMax);
    hash.add(lane.pianoShapeEnd); hash.add(lane.pianoShapeFall); hash.add(lane.pianoShapeRoundness); hash.add(lane.pianoShapeSkew); hash.add(lane.pianoShapePulseWidth);
    hash.add(lane.pianoShapePow); hash.add(lane.pianoShapeBiPow);
    hash.add(lane.relationTrackId); hash.add(lane.relationMode); hash.add(lane.relationAmount); hash.add(lane.relationLow); hash.add(lane.relationHigh);
    hash.add(lane.pianoMonophonic); hash.add(lane.probabilitySeed); hash.add(lane.mutationMonophonic); hash.add(lane.mutationAvoidRepeats); hash.add(lane.mutationDrift); hash.add(lane.mutationStrength);
    hash.add(lane.pianoScaleEnabled); hash.add(lane.pianoScaleMask); hash.add(lane.pianoScaleSnap);
    hash.add(lane.randomOctave); hash.add(lane.randomOctaveRange); hash.add(lane.randomOctaveDirection); hash.add(lane.randomInRange); hash.add(lane.randomRangeLow); hash.add(lane.randomRangeHigh);
    hash.add(lane.randomPitch); hash.add(lane.randomPitchRange); hash.add(lane.randomPitchDirection);
    hash.add(lane.randomOffset); hash.add(lane.randomOffsetRange); hash.add(lane.randomOffsetDirection);
    hash.add(lane.randomLength); hash.add(lane.randomLengthRange); hash.add(lane.randomLengthDirection);
    hash.add(lane.randomVelocity); hash.add(lane.randomVelocityRange); hash.add(lane.randomVelocityDirection);
    // A tool's state (small): what it rolls again each repeat plays from it.
    if(!lane.pianoToolState.is_null()) hash.add(lane.pianoToolState.dump());
    auto hashRules = [&](const ofxOceanodeTimelineMutationRules& rules) {
        hash.add(rules.pitchStrength); hash.add(rules.pitchRange); hash.add(rules.pitchDirection); hash.add(rules.scaleMask); hash.add(rules.pitchUnit);
        hash.add(rules.offsetStrength); hash.add(rules.offsetSteps); hash.add(rules.lengthStrength); hash.add(rules.lengthSteps); hash.add(rules.lengthQuantum); hash.add(rules.lengthDirection);
        hash.add(rules.velocityStrength); hash.add(rules.velocityRange); hash.add(rules.offsetQuantum);
        hash.add(rules.offsetDirection); hash.add(rules.velocityDirection);
    };
    hashRules(lane.mutation);
    hash.add(lane.mutationGroups.size());
    for(const auto& group : lane.mutationGroups) { hashRules(group.rules); hash.add(group.overrides); }
    hash.add(lane.curveClamp); hash.add(lane.curveInterpolation); hash.add(lane.curveScale);
    hash.add(lane.curvePoints.size());
    for(const auto& point : lane.curvePoints) { hash.add(point.beat); hash.add(point.value); }
    hash.add(lane.curveTensions.size());
    for(const auto& tension : lane.curveTensions) { hash.add(tension.inflection); hash.add(tension.steepness); }
    hash.add(lane.colors.size());
    for(const auto& color : lane.colors) { hash.add(color.r); hash.add(color.g); hash.add(color.b); hash.add(color.a); }
    hash.add(lane.pianoNotes.size());
    {
        // The bulk of most sessions. Four independent lanes so the multiplies
        // overlap instead of each waiting for the previous one.
        uint64_t lanes[4] = {1, 2, 3, 4};
        const auto& notes = lane.pianoNotes;
        for(size_t n = 0; n < notes.size(); ++n) {
            const auto& note = notes[n];
            const uint64_t a = ChangeHash::bits(note.startBeat) ^ ChangeHash::rotate(ChangeHash::bits(note.durationBeats), 29);
            const uint64_t b = (static_cast<uint64_t>(static_cast<uint32_t>(note.pitch)) << 32 | ChangeHash::bits(note.velocity)) ^
                               ChangeHash::rotate(ChangeHash::bits(note.probability), 13) ^
                               ChangeHash::rotate(ChangeHash::bits(note.mutation), 53) ^
                               (static_cast<uint64_t>(static_cast<uint32_t>(note.mutationGroup)) << 7) ^
                               (note.slide ? 0x9E3779B97F4A7C15ULL : 0ULL);
            for(const auto& v:note.expression){hash.add(n);hash.add(v.first);hash.add(v.second);}
            uint64_t& h = lanes[n & 3];
            h = (h ^ a ^ ChangeHash::rotate(b, 41)) * 0xBF58476D1CE4E5B9ULL;
        }
        for(const uint64_t h : lanes) hash.word(h);
    }
    hash.add(lane.multiRowCount);
    hash.add(lane.multiValueRows.size());
    for(const auto& row : lane.multiValueRows) {
        hash.add(row.size());
        for(const auto& region : row) { hash.add(region.startBeat); hash.add(region.durationBeats); hash.add(region.value); }
    }
    hash.add(lane.multiGateRows.size());
    for(const auto& row : lane.multiGateRows) {
        hash.add(row.size());
        for(const auto& region : row) { hash.add(region.startBeat); hash.add(region.durationBeats); hash.add(region.velocity); }
    }
    hash.add(lane.multiValueInteger);
    hash.add(lane.multiSliderValues.size());
    for(const float v : lane.multiSliderValues) hash.add(v);
    hash.add(lane.valueQuantizeSteps); hash.add(lane.valueSnap);
    hash.add(lane.lfoParameter); hash.add(lane.lfoValue);
    hash.add(lane.drumSwing); hash.add(lane.drumSwingBeats);
    hash.add(lane.drumRows.size());
    if(lane.type == ofxOceanodeTimelineLaneType::DrumGrid && !lane.pianoToolState.is_null()) hash.add(lane.pianoToolState.dump());
    for(const auto& row : lane.drumRows) {
        hash.add(row.slot); hash.add(row.length); hash.add(row.mute); hash.add(row.solo);
        hash.add(row.steps.size());
        for(const auto& step : row.steps) {
            hash.add(step.beat); hash.add(step.length); hash.add(step.gate); hash.add(step.velocity); hash.add(step.pitch);
            hash.add(step.probability); hash.add(step.chanceGroup); hash.add(step.ratchet); hash.add(step.duration); hash.add(step.filter); hash.add(step.stutter);
        }
    }
    // A Piano Roll lane's chance curve.
    hash.add(lane.pianoChanceCurve.size());
    for(const auto& curve : lane.pianoChanceCurve) {
        hash.add(curve.curveInterpolation); hash.add(curve.curvePoints.size());
        for(const auto& point : curve.curvePoints) { hash.add(point.beat); hash.add(point.value); }
        for(const auto& tension : curve.curveTensions) { hash.add(tension.inflection); hash.add(tension.steepness); }
    }
    // A Multi Curve lane's curves (kept but unused on other lane types).
    if(lane.type == ofxOceanodeTimelineLaneType::MultiCurve) {
        hash.add(lane.multiCurves.size());
        for(const auto& curve : lane.multiCurves) {
            hash.add(curve.curvePoints.size());
            for(const auto& point : curve.curvePoints) { hash.add(point.beat); hash.add(point.value); }
            for(const auto& tension : curve.curveTensions) { hash.add(tension.inflection); hash.add(tension.steepness); }
        }
    }
    // An LFO lane's controls (kept but unused on other lane types).
    if(ofxOceanodeTimelineIsLfoLane(lane.type)) {
        hash.add(lane.lfoControls.size());
        for(const auto& control : lane.lfoControls) {
            hash.word(lanePlaybackSignature(control));
            hash.add(control.muted); hash.add(control.solo); hash.add(control.chance);
            hash.add(control.lfoSnap); hash.add(control.lfoSnapMode);
        }
    }
    return hash.result();
}

// Everything rebuildEvaluationIndexes() reads: the model (editors write it in
// place, so it is hashed rather than tracked), where its containers live (the
// indexes hold pointers into them), and the instrument each piano lane plays
// (voice count and kit come from the node, not the timeline).
uint64_t ofxOceanodeTimelineManager::evaluationSignature() const {
    ChangeHash hash;
    // Whether anything plays here at all (an engine).
    hash.add(isEngine());
    // The played timeline, then each macro timeline it plays (copied by the
    // rebuild, so edits to them and where they are matter too).
    std::vector<const ofxOceanodeTimelineSequence*> sequences{&playedSequence};
    for(const auto& source : collectMacroSources()) {
        hash.add(source.macroContainer); hash.add(source.canvas); hash.add(source.timeline);
        sequences.push_back(source.sequence);
    }
    for(const auto* sequence : sequences) hash.word(sequenceSignature(*sequence));
    return hash.result();
}

// One sequence's part of evaluationSignature (an engine follows its source by it).
uint64_t ofxOceanodeTimelineManager::sequenceSignature(const ofxOceanodeTimelineSequence& sequence) const {
    ChangeHash hash;
    // A macro timeline as it is kept holds paths relative to its canvas.
    const std::string pathsCanvas = sequence.base != nullptr && sequence.base != container ? sequence.base->getCanvasID() : std::string();
    // Its play settings go into its played copies too (own-tempo clips
    // follow its tempo there).
    {
        const auto& play = sequence.play;
        hash.add(play.bpm); hash.add(play.followClockTempo); hash.add(play.tempoRatio);
        hash.add(play.bpmAutomationEnabled); hash.add(play.bpmMinimum); hash.add(play.bpmMaximum);
        hash.add(play.bpmInterpolation); hash.add(play.bpmPoints.size());
        for(const auto& point : play.bpmPoints) { hash.add(point.beat); hash.add(point.value); }
        for(const auto& tension : play.bpmTensions) { hash.add(tension.inflection); hash.add(tension.steepness); }
        hash.add(play.timeSignatureNumerator); hash.add(play.timeSignatureDenominator);
    }
    hash.add(sequence.pattern); // (its clips are the pattern's: hashed below)
    // Its harmony: played copies read it as it plays (Follow lanes drawn
    // anew each pass, the scheduler's look ahead), so an edit reaches them.
    hash.word(ofxOceanodeTimelineHarmonyTheory::soundingHash(sequence.harmony));
    hash.add(sequence.tracks.data()); hash.add(sequence.tracks.size());
    for(const auto& turn : sequence.turns.regions) {
        hash.add(turn.id); hash.add(turn.startBeat); hash.add(turn.durationBeats); hash.add(turn.stepBeats); hash.add(turn.seats); hash.add(turn.hold); hash.add(turn.seed); hash.add(turn.mixerSolo);
        for(const auto& entry : turn.weights) { hash.add(entry.first); hash.add(entry.second.size()); for(float weight : entry.second) hash.add(weight); }
    }
    hash.add(sequence.turns.regions.size());
    {
        // (Its Density, as written: the live multiplier reaches a played copy on its own, see syncPlayer.)
        const auto& density = sequence.turns.density;
        hash.add(density.amount); hash.add(density.acts); hash.add(density.mode); hash.add(density.relax);
        hash.add(density.points.size());
        for(const auto& point : density.points) { hash.add(point.first); hash.add(point.second); }
        hash.add(density.immune.size());
        for(const auto& id : density.immune) hash.add(id);
        hash.add(density.order.size());
        for(const auto& id : density.order) hash.add(id);
        const auto& silence = sequence.turns.silence;
        hash.add(silence.chance); hash.add(silence.every); hash.add(silence.offset); hash.add(silence.length); hash.add(silence.seed);
        hash.add(silence.immune.size());
        for(const auto& id : silence.immune) hash.add(id);
    }
    for(const auto& track : sequence.tracks) {
        for(const auto& relation : track.relations) { hash.add(relation.trackId); hash.add(relation.mode); hash.add(relation.amount); hash.add(relation.low); hash.add(relation.high); hash.add(relation.acts); hash.add(relation.after); hash.add(relation.reads); }
        hash.add(track.relations.size());
        hash.add(track.phraseMin); hash.add(track.phraseMax); hash.add(track.phraseChance); hash.add(track.phraseSeed);
        hash.add(track.id); hash.add(track.macroCanvas); hash.add(track.macroTimeline); hash.add(track.latencyOffsetMs); hash.add(track.isWaveTrack); hash.add(track.isGlobalTrack); hash.add(track.muted);
        // (A solo a Toggle lane drives is an engine's playback state, not
        // the content the primary hands it.)
        hash.add(isEngine() ? isTrackSoloed(track) : track.solo);
        hash.add(track.isFolder); hash.add(track.parentId);
        hash.add(track.macroGate); hash.add(track.macroPreRollMs); hash.add(track.macroTailMs);
        // (The stamp changes whenever the engine state does.)
        hash.add(track.isMorphTrack); hash.add(track.morphStateStamp); hash.add(track.morphPreloadSeconds);
        // (A Marker Track plays nothing: only where its markers are, which Go To Marker reads.)
        hash.add(track.isMarkerTrack); hash.add(track.trackMarkers.size());
        for(const auto& marker : track.trackMarkers) hash.add(marker.beat);
        // (A Mute Track's rule: what its played copy binds.)
        hash.add(track.isMuteTrack); hash.add(track.muteAll); hash.add(track.muteGlideMs); hash.add(track.muteTracks.size());
        for(const auto& id : track.muteTracks) hash.add(id);
        // (An FX Track's rule, return and effects: what its played copy binds and plays.)
        hash.add(track.isFxTrack);
        if(track.isFxTrack) {
            hash.add(track.fxAll); hash.add(track.fxGlideMs); hash.add(track.fxSeed); hash.add(track.fxSlot);
            hash.add(track.fxCanvas); hash.add(track.fxReturn); hash.add(track.fxTracks.size());
            for(const auto& id : track.fxTracks) hash.add(id);
            for(const auto& effect : track.fxEffects) {
                hash.add(effect.id); hash.add(effect.node); hash.add(effect.values.size());
                for(const auto& value : effect.values) {
                    hash.add(value.node); hash.add(value.parameter); hash.add(value.block); hash.add(value.end);
                    hash.add(value.ramp); hash.add(value.rest); hash.add(value.choices.size());
                    for(float choice : value.choices) hash.add(choice);
                }
            }
            for(const auto& clip : track.clips) {
                hash.add(clip.fxChance); hash.add(clip.fxWeights.size());
                for(const auto& [id, weight] : clip.fxWeights) { hash.add(id); hash.add(weight); }
            }
        }
        hash.add(track.waveVolume); hash.add(track.waveVolumeAutomationEnabled); hash.add(track.waveVolumeInterpolation);
        hash.add(track.waveFilterType); hash.add(track.waveFilterCutoff); hash.add(track.waveFilterResonance);
        hash.add(track.waveFilterCutoffAutomation); hash.add(track.waveFilterResonanceAutomation);
        hash.add(track.waveFilterCutoffPoints.size()); hash.add(track.waveFilterResonancePoints.size());
        for(const auto* points : {&track.waveFilterCutoffPoints, &track.waveFilterResonancePoints})
            for(const auto& point : *points) { hash.add(point.beat); hash.add(point.value); }
        for(const auto* tensions : {&track.waveFilterCutoffTensions, &track.waveFilterResonanceTensions})
            for(const auto& tension : *tensions) { hash.add(tension.inflection); hash.add(tension.steepness); }
        hash.add(track.waveVolumePoints.size());
        for(const auto& point : track.waveVolumePoints) { hash.add(point.beat); hash.add(point.value); }
        for(const auto& tension : track.waveVolumeTensions) { hash.add(tension.inflection); hash.add(tension.steepness); }
        hash.add(track.bindings.data()); hash.add(track.bindings.size());
        for(const auto& binding : track.bindings) {
            hash.add(binding.id); hash.add(binding.parameterPath); hash.add(binding.valueType);
            hash.add(binding.mode); hash.add(binding.bypass);
            hash.add(binding.defaultValue); hash.add(binding.clampToParameterRange); hash.add(binding.valueScale);
            // A live override is playback state (an engine's, on its copy); one
            // set on the source itself still reaches the copy.
            hash.add(binding.hasLiveOverride); hash.add(binding.liveOverrideValue);
        }
        hash.add(track.noteGroups.size());
        for(const auto& group : track.noteGroups) {
            hash.add(group.id); hash.add(group.pitchBindingId); hash.add(group.gateBindingId);
            hash.add(group.velocityBindingId); hash.add(group.durationBindingId); hash.add(group.filterBindingId); hash.add(group.stutterBindingId); hash.add(group.voices);
        }
        hash.add(track.clips.data()); hash.add(track.clips.size());
        for(const auto& clip : track.clips) {
            hash.add(clip.id); hash.add(clip.startBeat); hash.add(clip.durationBeats);
            hash.add(clip.contentDurationBeats); hash.add(clip.contentStretch); hash.add(clip.repeatContent); hash.add(clip.contentOffsetBeats);
            hash.add(clip.reversed); hash.add(clip.macroSnapshot); hash.add(clip.placedPattern);
            hash.add(clip.morphSource); hash.add(clip.morphIn.morph); hash.add(clip.morphIn.biPow);
            hash.add(clip.morphIn.logBlend); hash.add(clip.morphIn.inPlace); hash.add(clip.morphIn.stamp);
            hash.add(clip.muted); hash.add(clip.chance); hash.add(clip.chanceLink); hash.add(clip.isStateCapture);
            hash.add(clip.waveFilePath); hash.add(clip.waveGain); hash.add(clip.waveNormalizeGain); hash.add(clip.wavePlaybackRate); hash.add(clip.waveSourceStartBeat);
            hash.add(clip.waveFileDurationBeats); hash.add(clip.waveReverse);
            hash.add(clip.waveFadeInBeats); hash.add(clip.waveFadeOutBeats); hash.add(clip.waveCrossfadeCurve); hash.add(clip.waveTimestretch);
            hash.add(clip.waveFadeInTension.inflection); hash.add(clip.waveFadeInTension.steepness);
            hash.add(clip.waveFadeOutTension.inflection); hash.add(clip.waveFadeOutTension.steepness);
            // (A keyframe's stamp changes whenever its values do.)
            hash.add(clip.globalKeyframes.size());
            for(const auto& keyframe : clip.globalKeyframes) {
                hash.add(keyframe.beat); hash.add(keyframe.stamp);
                hash.add(keyframe.ease.inflection); hash.add(keyframe.ease.steepness);
            }
            hash.add(clip.lanes.data()); hash.add(clip.lanes.size());
            for(const auto& lane : clip.lanes) {
                hash.word(lanePlaybackSignature(lane));
                if(!ofxOceanodeTimelineLaneUsesNoteRoles(lane.type)) continue;
                int voices = 0, instrumentVoices = 0;
                bool kit = false;
                pianoLaneVoicesAndKit(track, lane, voices, kit, &instrumentVoices, pathsCanvas);
                hash.add(voices); hash.add(kit); hash.add(instrumentVoices);
            }
        }
    }
    return hash.result();
}

uint64_t ofxOceanodeTimelineManager::sourceSequenceSignature(const ofxOceanodeTimelineSequence& sequence) const {
    if(!sourceSignaturesOpen) return sequenceSignature(sequence);
    const auto found = sourceSignatures.find(&sequence);
    if(found != sourceSignatures.end()) return found->second;
    const uint64_t signature = sequenceSignature(sequence);
    sourceSignatures.emplace(&sequence, signature);
    return signature;
}

void ofxOceanodeTimelineManager::ensureEvaluationIndexes() {
    if(evaluationIndexesValid && evaluationHashedThisPass) return;
    const uint64_t signature = evaluationSignature();
    evaluationHashedThisPass = parameterCacheActive;
    if(evaluationIndexesValid && signature == evaluationIndexesSignature) return;
    rebuildEvaluationIndexes();
    evaluationIndexesSignature = signature;
}

void ofxOceanodeTimelineManager::collectChangeBeats(const ofxOceanodeTimelinePlayContext& context,
                                                    double fromBeat, double toBeat,
                                                    bool inclusiveStart,
                                                    std::vector<double>& outBeats,
                                                    const std::unordered_set<std::string>* paths) const {
    const std::unordered_set<std::string>& wantedPaths = paths != nullptr ? *paths : fastRetriggerPaths;
    constexpr size_t kMaximumChangeBeats = 4096;
    if(toBeat < fromBeat) return;
    auto addTimelineBeat = [&](double beat) {
        if(outBeats.size() >= kMaximumChangeBeats) return;
        const bool afterStart = inclusiveStart ? beat >= fromBeat - kEpsilon : beat > fromBeat + kEpsilon;
        if(!afterStart || beat > toBeat + kEpsilon) return;
        outBeats.push_back(beat);
    };

    // Only lanes driving a scheduled path can produce an event; the beats of
    // every other lane would each cost a full evaluation for nothing.
    const auto bindingScheduled = [&](const ofxOceanodeTimelineTrack& track, const std::string& bindingId) {
        if(bindingId.empty()) return false;
        const auto trackIt = trackEvaluationIndexes.find(&track);
        if(trackIt == trackEvaluationIndexes.end()) return true; // be conservative
        const auto it = trackIt->second.bindingById.find(bindingId);
        return it != trackIt->second.bindingById.end() && wantedPaths.count(it->second->parameterPath) > 0;
    };
    const auto laneScheduled = [&](const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineLane& lane) {
        if(ofxOceanodeTimelineLaneUsesNoteRoles(lane.type))
            return bindingScheduled(track, lane.pianoPitchBindingId) || bindingScheduled(track, lane.pianoGateBindingId) ||
                   bindingScheduled(track, lane.drumDurationBindingId) || bindingScheduled(track, lane.drumFilterBindingId) ||
                   bindingScheduled(track, lane.drumStutterBindingId) ||
                   bindingScheduled(track, lane.pianoVelocityBindingId) ||
                   std::any_of(lane.expressionIds.begin(),lane.expressionIds.end(),[&](const auto& id){return bindingScheduled(track,id);});
        return std::any_of(lane.bindingIds.begin(), lane.bindingIds.end(),
                           [&](const std::string& id) { return bindingScheduled(track, id); });
    };
    // Each sequence heard in the window, walked in its own beats; the beats
    // it reports go back to the main timeline through its map.
    for(const auto& placement : playedSequences(context, fromBeat, toBeat)) {
        const auto& map = placement.map;
        const double windowFrom = map.toSequence(std::max(fromBeat, placement.windowFrom));
        const double windowTo = map.toSequence(std::min(toBeat, placement.windowTo));
        // Only what it plays inside its window; its edges are changes too
        // (it starts, or stops contributing).
        const auto addSequenceBeat = [&](double beat) {
            const double timelineBeat = map.toTimeline(beat);
            if(timelineBeat >= placement.windowFrom - kEpsilon && timelineBeat <= placement.windowTo + kEpsilon)
                addTimelineBeat(timelineBeat);
        };
        if(std::isfinite(placement.windowFrom)) addTimelineBeat(placement.windowFrom);
        if(std::isfinite(placement.windowTo)) addTimelineBeat(placement.windowTo);
        const auto copyContext = placement.contextFrom(context);
        const uint64_t copyEpoch = copyContext.epoch();
        // A lane's retrigger gap is in main-timeline beats; in this
        // sequence's beats it is that over the map's ratio (a macro clip at
        // double tempo keeps the same gap in time), then in its clip's source.
        auto retriggerGap = [&](const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineLane& lane,
                                const ofxOceanodeTimelineClip& clip) {
            return laneRetriggerGapBeats(track, lane) / placement.map.ratio * sourcePerTimelineBeat(clip);
        };
        for(const auto& track : placement.sequence->tracks) {
            if(track.isWaveTrack || !isTrackAudible(track)) continue; // audio, not automation
            // An FX Track's ramps step on a grid of their own (ofxOceanodeTimelineFxTracks.inl).
            if(track.fxRole == 2 && std::any_of(track.bindings.begin(), track.bindings.end(), [&](const auto& binding) {
                   return wantedPaths.count(binding.parameterPath) > 0; })) {
                std::vector<double> ramp;
                fxRampBeats(track, copyContext, windowFrom, windowTo, ramp);
                for(const double beat : ramp) addSequenceBeat(beat);
            }
            for(const auto& clip : track.clips) {
                if(clip.muted) continue;
                if(std::none_of(clip.lanes.begin(), clip.lanes.end(),
                                [&](const auto& lane) { return laneScheduled(track, lane); })) continue;
                const double clipStart = clip.startBeat;
                const double clipDuration = std::max(1.0 / 24.0, clip.durationBeats);
                const double clipEnd = clipStart + clipDuration;
                // A clip edge is itself a change: automation stops (or starts)
                // contributing there.
                addSequenceBeat(clipStart);
                addSequenceBeat(clipEnd);
                if(clipEnd < windowFrom - kEpsilon || clipStart > windowTo + kEpsilon) continue;

                const double windowStart = std::max(windowFrom, clipStart);
                const double windowEnd = std::min(windowTo, clipEnd);
                if(windowEnd < windowStart) continue;
                const double sourceLength = ofxOceanodeTimelineClipTime::sourceDuration(clip);
                const double clipStretch = ofxOceanodeTimelineClipTime::stretch(clip);
                const double cycleLength = ofxOceanodeTimelineClipTime::cycleDuration(clip);

                // One pass per repeat cycle the window touches; each pass maps a
                // source-beat range back to timeline beats with the clip's own
                // conversion, so stretch/repeat live in exactly one place.
                const int64_t firstCycle = clip.repeatContent
                    ? static_cast<int64_t>(std::floor((windowStart - clipStart) / std::max(kEpsilon, cycleLength))) : 0;
                const int64_t lastCycle = clip.repeatContent
                    ? static_cast<int64_t>(std::floor((windowEnd - clipStart) / std::max(kEpsilon, cycleLength))) : 0;
                if(lastCycle - firstCycle > 64) continue; // pathological; frame path still covers it

                for(int64_t cycle = firstCycle; cycle <= lastCycle; ++cycle) {
                    double sourceFrom = 0.0;
                    double sourceTo = sourceLength;
                    if(clip.repeatContent) {
                        sourceFrom = (windowStart - clipStart - static_cast<double>(cycle) * cycleLength) / clipStretch;
                        sourceTo = (windowEnd - clipStart - static_cast<double>(cycle) * cycleLength) / clipStretch;
                    } else {
                        sourceFrom = (windowStart - clipStart) * sourceLength / clipDuration;
                        sourceTo = (windowEnd - clipStart) * sourceLength / clipDuration;
                    }
                    sourceFrom = std::max(0.0, sourceFrom);
                    sourceTo = std::min(sourceLength, sourceTo);
                    if(sourceTo < sourceFrom) continue;
                    // Those are play positions in the repeat. With a content offset the
                    // content plays rotated and wraps at its end: walk it in one range,
                    // or two either side of the wrap.
                    const double contentOffset = ofxOceanodeTimelineClipTime::playedOffset(clip);
                    std::pair<double, double> contentRanges[2] = {{sourceFrom, sourceTo}, {0.0, -1.0}};
                    if(contentOffset > 0.0) {
                        double from = sourceFrom + contentOffset, to = sourceTo + contentOffset;
                        if(from >= sourceLength) { from -= sourceLength; to -= sourceLength; }
                        contentRanges[0] = {from, std::min(to, sourceLength)};
                        if(to > sourceLength) contentRanges[1] = {0.0, to - sourceLength};
                    }
                    for(const auto& contentRange : contentRanges) {
                        if(contentRange.second < contentRange.first) continue;
                        sourceFrom = contentRange.first;
                        sourceTo = contentRange.second;

                        auto addSourceBeat = [&](double sourceBeat) {
                            if(sourceBeat < sourceFrom - kEpsilon || sourceBeat > sourceTo + kEpsilon) return;
                            addSequenceBeat(ofxOceanodeTimelineClipTime::sourceToTimelineBeat(clip, sourceBeat, cycle));
                        };
                        // The start of a repetition restarts the pattern (and re-rolls
                        // per-cycle probabilities), so it is always a candidate. In a
                        // rotated clip it is the content at the offset, and content
                        // beat 0 (the wrap) restarts the pattern too.
                        addSourceBeat(0.0);
                        if(contentOffset > 0.0) addSourceBeat(contentOffset);

                        for(const auto& sourceLane : clip.lanes) {
                            if(!laneAudible(clip, sourceLane)) continue;
                            // A lane's in and out points start and stop it.
                            if(ofxOceanodeTimelineLaneHasWindow(sourceLane) && laneScheduled(track, sourceLane)) {
                                double windowFrom = 0.0, windowTo = 0.0;
                                ofxOceanodeTimelineLaneWindow(clip, sourceLane, windowFrom, windowTo);
                                addSequenceBeat(windowFrom);
                                addSequenceBeat(windowTo);
                            }
                            const SharedPianoPlayback* shared = nullptr;
                            if(const auto trackIt = trackEvaluationIndexes.find(&track); trackIt != trackEvaluationIndexes.end()) {
                                const auto it = trackIt->second.sharedPiano.find(&sourceLane);
                                if(it != trackIt->second.sharedPiano.end()) shared = it->second.get();
                            }
                            if(shared != nullptr && shared->first != &sourceLane) continue;
                            const auto& lane = shared == nullptr ? sourceLane : shared->lane;
                            if(!laneScheduled(track, lane)) continue;
                            switch(lane.type) {
                                case ofxOceanodeTimelineLaneType::Number:
                                case ofxOceanodeTimelineLaneType::Dropdown:
                                case ofxOceanodeTimelineLaneType::Color:
                                    for(const auto& point : lane.curvePoints) addSourceBeat(point.beat);
                                    break;
                                case ofxOceanodeTimelineLaneType::Curve:
                                case ofxOceanodeTimelineLaneType::MultiCurve:
                                case ofxOceanodeTimelineLaneType::Lfo:
                                case ofxOceanodeTimelineLaneType::Wave:
                                    // Continuous, or not automation at all.
                                    break;
                                case ofxOceanodeTimelineLaneType::Step: {
                                    const double cellLength = std::max(1.0 / 24.0, lane.beatsPerStep);
                                    const double patternLength = std::max(cellLength, lane.stepCount * cellLength);
                                    const int64_t firstPattern = static_cast<int64_t>(std::floor(sourceFrom / patternLength));
                                    const int64_t lastPattern = static_cast<int64_t>(std::floor(sourceTo / patternLength));
                                    if(lastPattern - firstPattern > 64) break;
                                    for(int64_t pattern = firstPattern; pattern <= lastPattern; ++pattern) {
                                        const double base = static_cast<double>(pattern) * patternLength;
                                        addSourceBeat(base);
                                        for(const auto& step : lane.step.steps) {
                                            const double start = std::max(0.0, step.startBeat);
                                            const double duration = step.durationBeats > kEpsilon ? step.durationBeats : cellLength;
                                            addSourceBeat(base + start);
                                            addSourceBeat(base + start + retriggerGap(track, lane, clip));
                                            addSourceBeat(base + start + duration);
                                        }
                                    }
                                    break;
                                }
                                case ofxOceanodeTimelineLaneType::MultiSlider: {
                                    // Dense grid: every cell boundary is a change.
                                    const double cellLength = std::max(1.0 / 24.0, lane.beatsPerStep);
                                    const int64_t firstCell = static_cast<int64_t>(std::floor(sourceFrom / cellLength));
                                    const int64_t lastCell = static_cast<int64_t>(std::floor(sourceTo / cellLength)) + 1;
                                    if(lastCell - firstCell > 512) break;
                                    for(int64_t cell = firstCell; cell <= lastCell; ++cell)
                                        addSourceBeat(static_cast<double>(cell) * cellLength);
                                    break;
                                }
                                case ofxOceanodeTimelineLaneType::MultiValue: {
                                    for(const auto& row : lane.multiValueRows)
                                        for(const auto& region : row) {
                                            addSourceBeat(region.startBeat);
                                            addSourceBeat(region.end());
                                        }
                                    break;
                                }
                                case ofxOceanodeTimelineLaneType::MultiGate: {
                                    // A Turns region's Mixer solo: the floor may change at every step.
                                    if(!lane.turnSoloId.empty() && placement.sequence != nullptr) {
                                        for(const auto& turn : placement.sequence->turns.regions) {
                                            if(turn.id != lane.turnSoloId) continue;
                                            const double stepLength = std::max(1.0 / 24.0, turn.stepBeats);
                                            const int64_t firstStep = static_cast<int64_t>(std::floor(sourceFrom / stepLength));
                                            const int64_t lastStep = static_cast<int64_t>(std::floor(sourceTo / stepLength)) + 1;
                                            if(lastStep - firstStep > 512) break;
                                            for(int64_t step = firstStep; step <= lastStep; ++step)
                                                addSourceBeat(static_cast<double>(step) * stepLength);
                                        }
                                        break;
                                    }
                                    for(const auto& row : lane.multiGateRows)
                                        for(const auto& region : row) {
                                            addSourceBeat(region.startBeat);
                                            addSourceBeat(region.startBeat + retriggerGap(track, lane, clip));
                                            addSourceBeat(region.end());
                                        }
                                    break;
                                }
                                case ofxOceanodeTimelineLaneType::DrumGrid: {
                                    // Every hit: its start (pitch), its gate opening
                                    // (after the retrigger gap) and its close.
                                    const double gap = retriggerGap(track, lane, clip);
                                    std::vector<ofxOceanodeTimelineDrumHit> hits;
                                    const bool drumDecided = drumTrackInDialogue(placement.sequence, track);
                                    ofxOceanodeTimelineDrumGrid::HitGate drumDecides;
                                    if(drumDecided)
                                        drumDecides = [&](const ofxOceanodeTimelineDrumRow& hitRow, const ofxOceanodeTimelineDrumStep& step,
                                                          int64_t hitRepeat, int64_t hitCycle, double start) {
                                            return drumHitSounds(copyContext, *placement.sequence, track, clip, lane, hitRow, step, hitRepeat, hitCycle, start);
                                        };
                                    std::vector<ofxOceanodeTimelineDrumRow> drumRowsKept;   // (copied where a hit's decision may read another grid)
                                    if(drumDecided) drumRowsKept = ofxOceanodeTimelineDrumRowsPlayed(lane, cycle, copyEpoch, sourceLength);
                                    for(const auto& row : drumDecided ? drumRowsKept : ofxOceanodeTimelineDrumRowsPlayed(lane, cycle, copyEpoch, sourceLength)) {
                                        hits.clear();
                                        // Hits started before the window may open or close inside it.
                                        double reach = 0.75 * lane.drumSwingBeats;
                                        for(const auto& step : row.steps) reach = std::max(reach, step.length + 0.75 * lane.drumSwingBeats);
                                        ofxOceanodeTimelineDrumGrid::rowHits(lane, row, sourceFrom - reach - 1e-6,
                                                                             sourceTo, cycle, sourceLength, gap, copyEpoch, hits,
                                                                             drumDecided ? &drumDecides : nullptr);
                                        for(const auto& hit : hits) {
                                            addSourceBeat(hit.start);
                                            addSourceBeat(hit.open);
                                            addSourceBeat(hit.close);
                                        }
                                    }
                                    break;
                                }
                                case ofxOceanodeTimelineLaneType::PianoRoll: {
                                    // A note stolen by a later one ends early (its voicing end).
                                    const ofxOceanodeTimelinePianoVoicing* voicing = shared == nullptr ? nullptr : &shared->voicing;
                                    if(const auto trackIt = trackEvaluationIndexes.find(&track); trackIt != trackEvaluationIndexes.end()) {
                                        const auto it = trackIt->second.pianoVoicing.find(&lane);
                                        if(it != trackIt->second.pianoVoicing.end() && it->second.end.size() == lane.pianoNotes.size())
                                            voicing = &it->second;
                                    }
                                    // Mutating notes move per repeat: this repeat's.
                                    const auto* notes = &lane.pianoNotes;
                                    if(voicing != nullptr && (voicing->chance || !track.relations.empty() || track.gatesPhrases() ||
                                                           (placement.sequence != nullptr && !placement.sequence->turns.regions.empty()) ||
                                                           ofxOceanodeTimelineDensityRollsNotes(placement.sequence, track) ||
                                                           ofxOceanodeTimelineChanceControls::of(track.channelCanvas, track.channelSource).chance < 1.0f)) {
                                        const auto& played = repeatPlayback(copyContext, track, clip, lane, shared, cycle, placement.sequence);
                                        voicing = &played.voicing;
                                        if(played.mutated) notes = &played.lane.pianoNotes;
                                    }
                                    for(size_t n = 0; n < notes->size(); ++n) {
                                        const auto& note = (*notes)[n];
                                        // A slide moves its notes all along: in steps
                                        // of a 32nd of a beat when it is scheduled.
                                        // (So does a level shape, over each of its notes.)
                                        if(note.slide || lane.pianoShapeKind != 0)
                                            for(double step = 1.0 / 32.0; step < note.durationBeats; step += 1.0 / 32.0)
                                                addSourceBeat(note.startBeat + step);
                                        addSourceBeat(note.startBeat);
                                        addSourceBeat(note.startBeat + retriggerGap(track, lane, clip));
                                        if(lane.pianoGateDelayMs > 0.0f) {
                                            // (Its gate opens the lane's delay after each of those.)
                                            const double delay = scheduledRetriggerGapBeats / 0.003 * (static_cast<double>(lane.pianoGateDelayMs) / 1000.0) / placement.map.ratio * sourcePerTimelineBeat(clip);
                                            addSourceBeat(note.startBeat + delay);
                                            addSourceBeat(note.startBeat + retriggerGap(track, lane, clip) + delay);
                                        }
                                        addSourceBeat(pianoNoteEnd(note));
                                        if(voicing != nullptr) addSourceBeat(voicing->end[n]);
                                    }
                                    break;
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    std::sort(outBeats.begin(), outBeats.end());
    outBeats.erase(std::unique(outBeats.begin(), outBeats.end(),
                               [](double a, double b) { return std::abs(a - b) <= kEpsilon; }),
                   outBeats.end());
}

void ofxOceanodeTimelineManager::releaseSilencedRests(const ofxOceanodeTransportState& transport) {
    std::unordered_map<std::string, std::string> sounding;
    std::unordered_set<std::string> silenced;
    if(transport.isPlaying) {
        // Every sequence playing here, in its own beats.
        for(const auto& placement : playedSequences(playContext, transport.beatPosition, transport.beatPosition))
        for(const auto& track : placement.sequence->tracks) {
            if(track.isWaveTrack) continue;
            const bool audible = isTrackAudible(track);
            const double beat = placement.map.toSequence(transport.beatPosition);
            for(const auto& clip : track.clips) {
                if(!clipCoversBeat(clip, beat)) continue;
                for(const auto& lane : clip.lanes) {
                    const bool multiRow = lane.type == ofxOceanodeTimelineLaneType::MultiGate ||
                                          lane.type == ofxOceanodeTimelineLaneType::MultiValue;
                    if(!multiRow && lane.type != ofxOceanodeTimelineLaneType::Step) continue;
                    const bool heard = audible && !clip.muted && laneAudible(clip, lane);
                    // (Only a heard lane's rest is written.)
                    const std::string rest = !heard ? std::string() : multiRow
                        ? joinAutomationValues(std::vector<std::string>(static_cast<size_t>(std::max(1, lane.multiRowCount)), "0"))
                        : "0";
                    for(const auto& bindingId : lane.bindingIds) {
                        const auto* binding = bindingInTrack(track, bindingId);
                        if(binding == nullptr || binding->bypass) continue;
                        if(heard) sounding[binding->parameterPath] = multiRow ? rest : mapNormalizedLaneValue(lane, *binding, rest);
                        else silenced.insert(binding->parameterPath);
                    }
                }
            }
        }
    }
    // Heard last frame, silenced now and written by nothing else: rest once.
    for(const auto& entry : soundingRestPaths) {
        if(sounding.count(entry.first) > 0 || silenced.count(entry.first) == 0) continue;
        if(activeAutomationValues.count(entry.first) == 0) {
            activeAutomationValues[entry.first].emplace_back(ofxOceanodeTimelineAutomationMode::Replace, entry.second);
            ++activeValuesRevision;
        }
    }
    soundingRestPaths = std::move(sounding);
}

