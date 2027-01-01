//
//  ofxOceanodeTimelineModel.h
//  ofxOceanodeTimeline
//
//  The timeline's data: lanes, clips, tracks, a sequence (one timeline) and
//  the small hooks other addons implement (wave audio, piano tools), without
//  the manager. Other addons that only read or write that data include this
//  header instead of ofxOceanodeTimeline.h, so a change to the manager does
//  not recompile them. ofxOceanodeTimeline.h includes it.
//

#ifndef ofxOceanodeTimelineModel_h
#define ofxOceanodeTimelineModel_h
#ifndef OFX_OCEANODE_HAS_TIMELINE
#define OFX_OCEANODE_HAS_TIMELINE 1
#endif

#include "ofMain.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <deque>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <set>
#include <string>
#include <utility>
#include <vector>

class ofxOceanodeAbstractParameter;
class ofxOceanodeContainer;
class ofxOceanodeNode;
class ofxOceanodeNodeModel;
class ofxOceanodeNodeMacro;
class abstractRouter;
class MacroMixerRuntime;
namespace MacroMixerGui { struct Action; struct State; }
struct ofxOceanodeTimelineInstrument;

// How a binding's per-frame value should combine with whatever other
// bindings already write to the same parameter. Replace is the classic
// single-source case; the others let several lanes/tracks drive one
// parameter together (e.g. a piano-roll gate multiplying a level curve).
// The base contributor's own mode is irrelevant (nothing precedes it to
// combine with) -- each later contributor's mode decides how it blends
// onto the running result, the same way layer blend modes work.
enum class ofxOceanodeTimelineAutomationMode {
    Replace,
    Add,
    Multiply,
    Min,
    Max
};

enum class ofxOceanodeTimelineLaneType {
    Step,
    PianoRoll,
    Curve,
    // The four below mirror four older, standalone ofxOceanodeNodeModel
    // "track" nodes (ofxSantiNodes' valueTrack/stepValueTrack/gateTrack,
    // ofxOceanodeSuperCollider's waveTrack) that each had their own
    // ppqTimeline/transportTrack-based timeline, predating this one. They
    // live here as lane types instead so they share this timeline's clip
    // (position/stretch/repeat), track, blend-mode and grouping machinery
    // rather than duplicating it a fourth and fifth time.
    MultiValue,
    MultiSlider,
    MultiGate,
    Wave,
    Number,
    // Sequences a dropdown parameter: like Number, each point holds an
    // option index until the next one, but the editor shows and picks the
    // bound parameter's option names (see ofxOceanodeTimelineDropdownOptions).
    Dropdown,
    // A drum kit step sequencer: one row per kit piece (a component of the
    // instrument's Gate/Pitch vectors), see ofxOceanodeTimelineDrumRow. Uses
    // the piano roll's role bindings (pianoGateBindingId / pianoPitchBindingId).
    DrumGrid,
    // An oscillator: its result (0..1, mapped through valueMin/valueMax)
    // drives the lane's targets like a Curve does. Its shape is set by the
    // control sublanes in lfoControls (frequency, roundness, skew...), each a
    // Curve-like envelope over the clip's source beats.
    Lfo,
    // Sequences a colour parameter: each point is a colour key (its value an
    // index into the lane's colors), and each segment's tension is the
    // sigmoid the colour blends along into the next key.
    Color,
    // Several curves on one lane, one per component of a bound vector
    // parameter (curve i -> component i), edited one at a time through tabs
    // like ofxSantiNodes' sigmoidCurve. Each is a Curve-like sublane in
    // multiCurves; mode, range, clamp and snap are the lane's own.
    MultiCurve
};

constexpr int kOfxOceanodeTimelineMaxMultiCurves = 16;
// The most normalizeWaveClip boosts a quiet clip: x1000 (+60 dB).
constexpr float kWaveNormalizeGainMax = 1000.0f;
// The range of a Wave clip's playback rate (ofxOceanodeTimelineClip::wavePlaybackRate).
constexpr float kWavePlaybackRateMin = 0.1f;
constexpr float kWavePlaybackRateMax = 4.0f;
// The id a Multi Curve lane's curve is known by (the editor's selection).
inline std::string ofxOceanodeTimelineMultiCurveKey(const std::string& laneId, int index) {
    return laneId + "#curve" + std::to_string(index);
}

inline bool ofxOceanodeTimelineIsLfoLane(ofxOceanodeTimelineLaneType type) {
    return type == ofxOceanodeTimelineLaneType::Lfo;
}

// The key an LFO control sublane is addressed by (getLane, editor folding
// and heights): its LFO lane's id and the control it sets. Controls have no
// ids of their own, so copying an LFO lane never leaves stale ones behind.
inline std::string ofxOceanodeTimelineLfoControlKey(const std::string& lfoLaneId, const std::string& parameter) {
    return lfoLaneId + "#" + parameter;
}

// Lane types that drive an instrument through the note roles (pianoPitch /
// pianoGate / pianoVelocity binding ids) instead of plain bindingIds.
inline bool ofxOceanodeTimelineLaneUsesNoteRoles(ofxOceanodeTimelineLaneType type) {
    return type == ofxOceanodeTimelineLaneType::PianoRoll || type == ofxOceanodeTimelineLaneType::DrumGrid;
}

// Number and Dropdown lanes hold absolute values in curvePoints, each until
// the next point -- no normalization, no interpolation. A Color lane's points
// are kept the same way (their values are indices, never interpolated: the
// colours they stand for are, see ofxOceanodeTimelineColorAt), so cutting,
// reversing and merging a clip treat all three alike.
inline bool ofxOceanodeTimelineIsHeldValueLane(ofxOceanodeTimelineLaneType type) {
    return type == ofxOceanodeTimelineLaneType::Number || type == ofxOceanodeTimelineLaneType::Dropdown ||
           type == ofxOceanodeTimelineLaneType::Color;
}

// A Color lane's colour at a source beat: the key at or before it, blended
// into the next along that segment's sigmoid (curveTensions; the default
// tension is a straight blend). False when the lane has no key.
struct ofxOceanodeTimelineLane;
bool ofxOceanodeTimelineColorAt(const ofxOceanodeTimelineLane& lane, double beat, ofFloatColor& color);
// The colour a Color lane's point stands for (white past the lane's colours).
ofFloatColor ofxOceanodeTimelineColorOfPoint(const ofxOceanodeTimelineLane& lane, float value);
// A colour as an automation value: "r,g,b,a", 0..1, or 0..255 for an ofColor.
std::string ofxOceanodeTimelineColorText(const ofFloatColor& color, bool bytes);
inline bool ofxOceanodeTimelineIsColorType(const std::string& valueType) {
    return valueType == typeid(ofFloatColor).name() || valueType == typeid(ofColor).name();
}

// The option names of a scalar int/float dropdown parameter, empty for any
// other parameter.
std::vector<std::string> ofxOceanodeTimelineDropdownOptions(ofxOceanodeAbstractParameter& parameter);
// A chord bank's gate input (ofxOceanodeTimelineInstrument::chords, HarmonyBox):
// true, with what the node reports (its chords: voices, rowNames, rowColors).
// A Multi Gate lane bound to one is a Chords lane, one row per chord.
bool ofxOceanodeTimelineChordInstrument(ofxOceanodeAbstractParameter* parameter,
                                        ofxOceanodeTimelineInstrument* instrument = nullptr);

// Determines what stays fixed when the manual transport tempo changes.
// Beats is the traditional musical timeline: beat positions are unchanged,
// so their duration in seconds follows the tempo. Time rescales global beat
// positions so the same material remains at the same absolute time.
enum class ofxOceanodeTimelineTimebase {
    Beats,
    Time
};

// What an edit of a clip's edge does (the Edge tool): resizeClipEnd and
// resizeClipStart, shared by numeric editing and mouse drags.
enum class ofxOceanodeTimelineEndEdit { Repeat, Trim, Stretch };
enum class ofxOceanodeTimelineTargetRole { Lane, Pitch, Gate, Velocity, Duration, Filter, Stutter, Expression };

// A read-only explanation of the same evaluation used by playback. Shared
// piano lanes appear as one voice-pool contribution with all source lane IDs.
struct ofxOceanodeTimelineContribution {
    std::string trackId, bindingId, clipId;
    std::vector<std::string> laneIds;
    std::string value;
    bool winningClip = false;
};

struct ofxOceanodeTimelineTargetInspection {
    std::string parameterPath, value, unclampedValue;
    bool missingTarget = false;
    bool writesValue = false;
    bool clampEnabled = false;
    bool clamped = false;
    std::vector<ofxOceanodeTimelineContribution> contributions;
    struct Binding {
        std::string trackId, bindingId, value;
        ofxOceanodeTimelineAutomationMode mode = ofxOceanodeTimelineAutomationMode::Replace;
        bool bypass = false, liveOverride = false, active = false;
    };
    std::vector<Binding> bindings;
};

struct ofxOceanodeTimelineStep {
    double startBeat = 0.0;
    // A non-positive duration uses the lane's current grid-cell length.
    double durationBeats = 0.0;
    std::string value;
    // Probability that this step fires. A value of 1 is an ordinary step and
    // 0 is a muted step. Keeping it on the step makes the editor genuinely
    // probabilistic instead of treating the whole lane as a single gate.
    float probability = 1.0f;
    // Level a gate step plays at (0..1 of the lane's range); value steps
    // ignore it.
    float velocity = 1.0f;
};

class ofxOceanodeTimelineStepLane {
public:
    std::vector<ofxOceanodeTimelineStep> steps;

    void sortSteps();
    void setStep(double startBeat, const std::string& value, double durationBeats = 0.0,
                float probability = 1.0f);
    bool removeStep(double startBeat, double epsilon = 1e-6);

    ofJson toJson() const;
    void fromJson(const ofJson& json);
};

// Shared by every point list in the timeline, but `value` is in whatever
// units its owner works in, and there are three: a lane's curve holds 0..1
// (mapped through the lane's valueMin/valueMax when applied), the tempo lane
// holds absolute BPM (clamped to bpmMinimum/bpmMaximum), and a Wave Track's
// volume holds absolute gain (0..4). Anything moving points between two of
// those has to convert -- see the wave-volume migration in fromJson.
struct ofxOceanodeTimelineCurvePoint {
    double beat = 0.0;
    float value = 0.0f;
};

// One tension per segment, matching the sigmoidCurve node: inflection moves
// the bend horizontally and steepness controls how abrupt it is.
struct ofxOceanodeTimelineCurveTension {
    float inflection = 0.5f;
    float steepness = 1.0f;
};

// Shared by both automation evaluation (ofxOceanodeTimeline.cpp) and the
// timeline editor (ofxOceanodeTimelineController.cpp) so a curve always
// renders exactly what gets applied to the parameter. The steepness range
// is kept symmetric under reciprocal (0.1 <-> 10) so the "logarithmic" and
// "exponential" ends of LogExp bend by comparable amounts instead of one
// side collapsing into a near-step curve before the other looks bent at all.
namespace ofxOceanodeTimelineCurve {
    enum class CurveInterpolationMode {
        Step,
        Linear,
        LogExp,
        Sigmoid
    };

    CurveInterpolationMode curveInterpolationMode(const std::string& name);
    float sigmoidFlex(float x, float inflection, float steepness);
    float curveSegmentShape(float x, CurveInterpolationMode interpolation,
                            const ofxOceanodeTimelineCurveTension& tension);
    // The value a point list holds at one beat, shaped by the matching
    // per-segment tension. Everything that reads a curve goes through this
    // -- automation, a Wave track's volume, an LFO control and the editor's
    // own drawing -- so none of them can drift from what is applied.
    // Points must be sorted by beat; fallback answers an empty list.
    float valueAtBeat(const std::vector<ofxOceanodeTimelineCurvePoint>& points,
                      const std::vector<ofxOceanodeTimelineCurveTension>& tensions,
                      const std::string& interpolation, double beat, float fallback = 0.0f);
    // The segment shape that best reproduces the curve between two beats.
    // When a point cuts a segment in two, each part gets its piece of the
    // original bend instead of a straight line. Neutral for Step/Linear and
    // for flat stretches. Points must be sorted by beat.
    ofxOceanodeTimelineCurveTension fitSegmentShape(const std::vector<ofxOceanodeTimelineCurvePoint>& points,
                                                    const std::vector<ofxOceanodeTimelineCurveTension>& tensions,
                                                    const std::string& interpolation, double fromBeat, double toBeat);
}

struct ofxOceanodeTimelinePianoNote {
    double startBeat = 0.0;
    double durationBeats = 0.25;
    int pitch = 60;
    float velocity = 1.0f;
    float probability = 1.0f;
    // Chance (0..1) that the note plays changed in a repeat, by its lane's
    // mutation rules. Rolled every repeat and every time the clip starts.
    float mutation = 0.0f;
    // Which of the lane's mutation groups' rules it follows: 0 = A (the
    // lane's own rules), 1..3 = mutationGroups[group - 1].
    int mutationGroup = 0;
    // Normalized, keyed by parameter binding. Copies and mutations keep the values.
    std::map<std::string,float> expression;
    // A slide note takes no voice and opens no gate. Over its length, the
    // notes sounding when it starts glide to its pitch (a chord in parallel,
    // by the interval from its nearest note), to its velocity and to its note
    // handle values, and stay there.
    bool slide = false;
    // In a lane that follows the harmony (pianoHarmony 3): where the note
    // sits relative to it at its start (a degree of the chord or scale, the
    // octave, semitones off it), and the pitch that gave last. A pitch that
    // no longer equals harmonyPitch was edited: its place is read again.
    // harmonyAnchor: the pitch it was placed at (written or edited); a chord
    // change puts it in the octave nearest that, so it stays in its register
    // whatever chords came between (-1: harmonyPitch).
    bool harmonyRelative = false;
    int harmonyDegree = 0, harmonyOctave = 0, harmonyOffset = 0, harmonyPitch = -1, harmonyAnchor = -1;
};

// What changes in a piano note whose mutation roll passes. Each strength
// (0..1) is the chance that aspect changes; 0 turns it off.
struct ofxOceanodeTimelineMutationRules {
    float pitchStrength = 1.0f;
    int pitchRange = 7;          // up to this many semitones...
    int pitchDirection = 0;      // ...both ways (0), up only (1) or down only (2)...
    int scaleMask = 0xFFF;       // ...onto these pitch classes (bit 0 = C)
    // What the range counts: semitones onto the keys above (0), or steps of
    // the harmony at the note -- its scale (1) or its chord tones (2), the
    // same places a Follow lane uses; the keys are not used then.
    int pitchUnit = 0;
    float offsetStrength = 0.0f;
    int offsetSteps = 1;         // moved up to this many grid steps...
    int offsetQuantum = 1;       // ...in multiples of this many steps...
    int offsetDirection = 0;     // ...earlier or later (0), later only (1) or earlier only (2)
    float lengthStrength = 0.0f;
    int lengthSteps = 2;         // longer or shorter by up to this many grid steps...
    int lengthQuantum = 1;       // ...in multiples of this many steps...
    int lengthDirection = 0;     // ...either (0), longer only (1) or shorter only (2)
    float velocityStrength = 0.0f;
    float velocityRange = 0.25f; // velocity moves up to this much (0..1)...
    int velocityDirection = 0;   // ...up or down (0), up only (1) or down only (2)
    // Fields, for a group's overrides.
    enum Field { PitchStrength = 1, PitchRange = 2, ScaleMask = 4, OffsetStrength = 8,
                 OffsetSteps = 16, LengthStrength = 32, LengthSteps = 64, PitchDirection = 128,
                 VelocityStrength = 256, VelocityRange = 512, OffsetDirection = 1024,
                 VelocityDirection = 2048, OffsetQuantum = 4096, LengthQuantum = 8192,
                 LengthDirection = 16384, PitchUnit = 32768 };
    bool active() const {
        return (pitchStrength > 0.0f && pitchRange > 0 && (pitchUnit > 0 || (scaleMask & 0xFFF) != 0)) ||
               (offsetStrength > 0.0f && offsetSteps > 0) || (lengthStrength > 0.0f && lengthSteps > 0) ||
               (velocityStrength > 0.0f && velocityRange > 0.0f);
    }
};

// Mutation groups B..D: the lane's rules (group A) with only the fields in
// overrides replaced, so a group keeps following A everywhere else.
struct ofxOceanodeTimelineMutationGroup {
    ofxOceanodeTimelineMutationRules rules;
    int overrides = 0; // ofxOceanodeTimelineMutationRules::Field bits
};
constexpr int kMaxMutationGroups = 4; // A plus three

// One block on a MultiValue lane's row -- see ofxOceanodeTimelineLane::
// multiValueRows. Modeled on ValueRegion from the old standalone "Multi
// Value Track" node (ofxSantiNodes/valueTrack.h): an arbitrary (not
// normalized) float value held for [startBeat, startBeat+durationBeats).
// Both beats live in the clip's SOURCE-beat space, same as
// ofxOceanodeTimelineCurvePoint::beat and ofxOceanodeTimelineStep::
// startBeat -- clip stretch/repeat is handled once, generically, by
// ofxOceanodeTimelineClipTime, not re-implemented per lane type.
struct ofxOceanodeTimelineValueRegion {
    double startBeat = 0.0;
    double durationBeats = 1.0;
    float value = 0.0f;
    double end() const { return startBeat + durationBeats; }
};

// One block on a MultiGate lane's row -- see ofxOceanodeTimelineLane::
// multiGateRows. Modeled on GateRegion from the old standalone "Multi Gate
// Track" node (ofxSantiNodes/gateTrack.h): on for
// [startBeat, startBeat+durationBeats), off elsewhere. Same source-beat-
// space note as ofxOceanodeTimelineValueRegion above.
struct ofxOceanodeTimelineGateRegion {
    double startBeat = 0.0;
    double durationBeats = 1.0;
    float velocity = 1.0f; // level while on (0..1)
    double end() const { return startBeat + durationBeats; }
};
// Joins blocks of one row that overlap (blocks that only touch stay apart:
// back to back they retrigger). A joined block keeps the earliest block's
// velocity. The row comes back sorted by start.
void ofxOceanodeTimelineMergeOverlappingGates(std::vector<ofxOceanodeTimelineGateRegion>& row);

// Drum Grid: one hit placed in a kit piece's row. It has a position in time,
// not a grid index: the editing grid only decides where new hits snap, so a
// hit placed on a 1/32 keeps its place when the grid becomes 1/16.
struct ofxOceanodeTimelineDrumStep {
    double beat = 0.0;        // position from the start of its row's pattern, beats
    double length = 0.25;     // the span it occupies, beats (a ratchet divides it)
    float gate = 0.5f;        // fraction of its span (of each ratchet sub-span) the
                              // gate stays open, 0.05..1. Open time = length x gate / ratchet.
    float velocity = 0.8f;    // 0..1, written as the gate level
    int pitch = 0;            // semitones from the piece's own tuning (-24..24)
    float probability = 1.0f; // 0..1, rolled per pattern repeat
    int ratchet = 1;          // 1..8 evenly spaced sub-hits inside its span
    float duration = 1.0f;    // 0.1..24: multiplier of the hit's decays (the
                              // instrument's Duration input; 1 = as set)
    float stutter = 0.0f;     // 0..127: the instrument's Stutter input, a retrigger rate as
                              // a MIDI note while the gate is open; 0 = off
    float filter = 0.0f;      // -1..1: the instrument's Filter input, -1 low-pass fully
                              // closed .. 0 open .. +1 high-pass fully closed
    // 1..16: hits of the same group (in any row of the grid) share one
    // probability roll per pass -- a written roll or fill plays whole or not
    // at all; 0: each hit rolls on its own.
    int chanceGroup = 0;
};

// Drum Grid: one kit piece. Its hits repeat every `length` beats (rows of
// different lengths make a polymeter), restarting at every clip repeat.
struct ofxOceanodeTimelineDrumRow {
    int slot = 0;             // gate/pitch/duration vector component (kit slot)
    std::string name;
    // Pattern length in beats (1/24 .. 64). Hits at or past it are kept but
    // silent ("hidden"): shortening a row and lengthening it back restores them.
    double length = 4.0;
    float gate = 0.5f;        // gate of new hits placed in the row (0.05..1)
    bool mute = false;
    bool solo = false;
    std::vector<ofxOceanodeTimelineDrumStep> steps; // sorted by beat
};

// One sounding hit of a drum row, in the clip's source beats.
struct ofxOceanodeTimelineDrumHit {
    double start = 0.0;       // where it is (its pitch and duration apply from here)
    double open = 0.0;        // where its gate opens (later than start by the retrigger gap
                              // when the hit before it was still open)
    double close = 0.0;       // where its gate closes
    float velocity = 0.0f;
    int pitch = 60;
    float duration = 1.0f;
    float filter = 0.0f;
    float stutter = 0.0f;
    int step = 0;             // index of the placed hit in its row
};

struct ofxOceanodeTimelineLane;
namespace ofxOceanodeTimelineDrumGrid {
    constexpr int kMaxRows = 32;
    constexpr int kMaxHitsPerRow = 512;
    constexpr int kMaxRatchet = 8;
    constexpr float kMaxDuration = 24.0f;   // step duration multiplier range: 0.1..24
    constexpr double kMinLength = 1.0 / 24.0, kMaxLength = 64.0; // row length, beats
    // Pitch the instrument plays a piece at its own tuning.
    constexpr int kBasePitch = 60;
    // Clamps every field into range and sorts the hits by position.
    void normalizeRow(ofxOceanodeTimelineDrumRow& row);
    // count rows on slots 0..count-1 named from names ("Row n" past them).
    std::vector<ofxOceanodeTimelineDrumRow> defaultRows(int count, const std::vector<std::string>& names, double lengthBeats = 4.0);
    // Muted rows and, when some row is soloed, the others are silent.
    bool rowAudible(const ofxOceanodeTimelineLane& lane, const ofxOceanodeTimelineDrumRow& row);
    // Swing: a hit on an odd multiple of the lane's drumSwingBeats is delayed
    // by drumSwing x drumSwingBeats. Hits off that grid are not swung.
    double swingOffset(const ofxOceanodeTimelineLane& lane, const ofxOceanodeTimelineDrumStep& step);
    // Deterministic probability roll of one hit in one pattern cycle.
    // (scale: what else is left of its chance, multiplied into its probability; 1 is the hit's own roll.)
    bool probabilityPasses(const ofxOceanodeTimelineLane& lane, const ofxOceanodeTimelineDrumStep& step, int slot,
                           int64_t cycle, uint64_t epoch = 0, float scale = 1.0f);
    // What decides a hit of a track that takes part in the chance dialogue (Relations, Turns, phrases,
    // Density, the track's Chance): asked once per hit, ratchets and all, in place of probabilityPasses.
    // repeat: the clip repeat the hit is in; cycle: its pattern cycle; startBeat: where it starts, in that
    // repeat's source beats. Without one a hit is decided by its own probability, as ever.
    using HitGate = std::function<bool(const ofxOceanodeTimelineDrumRow& row, const ofxOceanodeTimelineDrumStep& step,
                                       int64_t repeat, int64_t cycle, double startBeat)>;
    // The hits a row writes into one clip repeat, before any roll: which step, its pattern cycle and its start.
    struct WrittenHit { int step = 0; int64_t pattern = 0, cycle = 0; double start = 0.0; };
    void writtenHits(const ofxOceanodeTimelineLane& lane, const ofxOceanodeTimelineDrumRow& row, int64_t repeat,
                     double contentLength, std::vector<WrittenHit>& out);
    // The gate and pitch of a row at a source beat of clip repeat `repeat`.
    // contentLength: the clip's source length (patterns restart there).
    // gap: retrigger gap in source beats. heldPitch keeps the last played
    // hit's pitch after its gate closes; before a row's first hit it holds
    // its last placed hit's values (60 / x1 with no hits). heldDuration
    // (optional) is held the same way. Returns true while the gate is open;
    // gate is then its velocity.
    bool rowStateAt(const ofxOceanodeTimelineLane& lane, const ofxOceanodeTimelineDrumRow& row,
                    double sourceBeat, int64_t repeat, double contentLength, double gap,
                    uint64_t epoch, float& gate, int& heldPitch, float* heldDuration = nullptr,
                    float* heldFilter = nullptr, float* heldStutter = nullptr, const HitGate* decides = nullptr);
    // Every hit of a row starting in [fromBeat, toBeat] of one repeat (for the
    // scheduler's change beats and the editor), open/close resolved as played.
    void rowHits(const ofxOceanodeTimelineLane& lane, const ofxOceanodeTimelineDrumRow& row,
                 double fromBeat, double toBeat, int64_t repeat, double contentLength, double gap,
                 uint64_t epoch, std::vector<ofxOceanodeTimelineDrumHit>& out, const HitGate* decides = nullptr);
    // The editing grid of a lane: the master grid when it follows it (1/16
    // while the master is None), else its own beatsPerStep. Playback never
    // depends on it.
    double effectiveStepBeats(const ofxOceanodeTimelineLane& lane, double masterGridBeats);
    // Index of the hit whose position lies in [fromBeat, toBeat) of a row's
    // pattern (the one nearest preferBeat), -1 for none.
    int stepInRange(const ofxOceanodeTimelineDrumRow& row, double fromBeat, double toBeat, double preferBeat);
    // Adds a hit (kept sorted) and returns its index.
    int addStep(ofxOceanodeTimelineDrumRow& row, const ofxOceanodeTimelineDrumStep& step);
    // A hit at or past its row's length is hidden: silent, kept for later.
    inline bool stepHidden(const ofxOceanodeTimelineDrumRow& row, const ofxOceanodeTimelineDrumStep& step) {
        return step.beat >= row.length - 1e-9;
    }
    // The colour a row is drawn in: its slot's colour from the instrument
    // (ofxOceanodeTimelineInstrument::rowColors), else fallback.
    ofColor rowColor(const std::vector<ofColor>& colors, const ofxOceanodeTimelineDrumRow& row, const ofColor& fallback);
}

struct ofxOceanodeTimelineParameterBinding {
    std::string id;
    std::string parameterPath;
    std::string valueType;
    std::string defaultValue;
    ofxOceanodeTimelineAutomationMode mode = ofxOceanodeTimelineAutomationMode::Replace;
    ofxOceanodeTimelineLaneType laneType = ofxOceanodeTimelineLaneType::Curve; // default clip type for new parameters
    bool bypass = false;
    bool missingTarget = false;
    float rowHeight = 28.0f; // timeline row height in pixels (resizable from the row's bottom edge)
    // A live override takes priority over whatever clip automation computes
    // for this binding's parameter, for as long as it's set. Used by the
    // piano roll's keyboard strip so clicking a key sounds a note
    // immediately regardless of playhead/clip content, without touching any
    // clip data. Never serialized -- it's momentary UI interaction state.
    bool hasLiveOverride = false;
    std::string liveOverrideValue;
    // When several bindings (different clips/lanes/tracks, combined via
    // Add/Multiply/Min/Max) drive the same parameter, their combined result
    // can land outside the parameter's own min/max -- nothing about Add or
    // Multiply keeps the sum/product inside range the way a single Replace
    // binding naturally does. This clamps the final combined value back to
    // the parameter's min/max before it's applied. Only the binding that
    // ends up "authoritative" for its parameter (see defaultBinding in
    // applyAutomation -- the first non-bypassed binding sharing that
    // parameterPath, the same one whose valueType/defaultValue already act
    // as the shared source of truth today) is consulted; the flag still
    // lives per-binding, matching valueType/defaultValue, rather than
    // needing a separate per-parameter table.
    bool clampToParameterRange = true;
    // From the parameter's node (ofxOceanodeNodeModel::getTimelineValueScale):
    // "dB" = a gain; its Curve lanes default to a decibel scale. "" = linear.
    std::string valueScale;
};

// A lane is an automation editor inside a clip. It may drive more than one
// parameter, which is useful for piano-roll style editors (pitch/gate/velocity)
// and for reusing one curve as the source of several parameters.
struct ofxOceanodeTimelineLane {
    std::string id;
    std::string name;
    ofxOceanodeTimelineLaneType type = ofxOceanodeTimelineLaneType::Step;
    std::vector<std::string> bindingIds;
    // Targets of its track taken off this lane's Targets list (the list's
    // "-"): neither driven nor listed here, until this lane is given them
    // again. The other lanes of the track keep them.
    std::vector<std::string> hiddenBindingIds;
    bool muted = false;
    bool solo = false;
    // Dropdown lanes: the bound parameter's option names as the editor last
    // saw them (not saved), to follow its points when the list changes.
    std::vector<std::string> dropdownOptionsSeen;
    // Color lanes: the colours its points index (a point's value). Entries no
    // point uses any more are harmless.
    std::vector<ofFloatColor> colors;
    // Independent per-start roll, multiplied with the parent clip's chance.
    float chance = 1.0f;
    // In and out points: the part of its clip the lane plays, in timeline
    // beats counted from the clip's start (see ofxOceanodeTimelineLaneWindow).
    // In 0 and Out negative (the clip's end) is the whole clip. Outside it
    // the lane plays as it does around a clip: gates, steps and notes rest,
    // values hold. The content does not move: the window only hides it.
    double windowInBeats = 0.0;
    double windowOutBeats = -1.0;
    // Toggle lanes: also drive their own track's solo -- on while a block
    // plays, off between blocks; outside the clip the solo holds.
    bool drivesTrackSolo = false;
    // Never saved: the gate lane an engine's played copy makes for a Turns
    // region with Mixer solo (bindMuteTracks). On while `turnSoloTrack` is
    // listed at the step and does not have the floor of region `turnSoloId`.
    std::string turnSoloId, turnSoloTrack;
    // Gate lanes (Toggle, Multi Gate): the chance (0..1) that each block
    // reaches a target, by parameter path, rolled per block, row and repeat;
    // missing = always.
    std::map<std::string, float> targetProbability;
    ofxOceanodeTimelineStepLane step;
    int stepCount = 16;
    double beatsPerStep = 0.25;
    float valueMin = 0.0f;
    float valueMax = 1.0f;
    bool probabilityEnabled = true;
    // Probability: roll the gate, Always: ignore probability, Mute: no output.
    std::string behavior = "Probability";
    // Seed of the probability rolls (steps, notes): each lane gets its own at
    // creation, so lanes don't roll together; change it for another pattern.
    int probabilitySeed = 0;
    int pianoLowPitch = 36;
    int pianoHighPitch = 84;
    bool pianoSnapToGrid = true;
    // Sound the note being drawn, grabbed or moved in the piano roll.
    bool pianoLiveEditSound = true;
    std::string pianoPitchBindingId;
    std::string pianoGateBindingId;
    std::string pianoVelocityBindingId;
    // Drum Grid: optional per-slot decay multiplier target (the instrument's
    // Duration), written like the pitch.
    std::string drumDurationBindingId;
    // Drum Grid: optional per-slot bipolar filter target (the instrument's
    // Filter), written like the duration (0 = open before any hit).
    std::string drumFilterBindingId;
    // Drum Grid: optional per-slot stutter target (the instrument's Stutter),
    // written like the pitch (0 = off before any hit).
    std::string drumStutterBindingId;
    float pianoDefaultVelocity = 0.8f;
    bool pianoMonophonic = false;
    // What the piano roll's tools (ofxOceanodeTimelinePianoTool) keep in
    // this lane, by tool name: opaque here, saved with the lane (and so
    // undone, copied and pasted with it) when not empty. The arpeggiator
    // keeps its chords and settings here while the lane's notes are its
    // arpeggio.
    ofJson pianoToolState;
    // Piano mutation: group A's rules, then groups B..D (see
    // ofxOceanodeTimelineMutationGroup and ofxOceanodeTimelineMutationRulesFor).
    ofxOceanodeTimelineMutationRules mutation;
    std::vector<ofxOceanodeTimelineMutationGroup> mutationGroups;
    // Mutated timing never makes notes overlap (see mutatedPianoNotes).
    bool mutationMonophonic = false;
    // Avoid repeats: two notes in a row written on different pitches never
    // sound the same one after mutation or the harmony being followed (see
    // keepWrittenMoves); repeats written as repeats stay.
    bool mutationAvoidRepeats = false;
    // Drift (0..1): the chance each note mutates from what it played in the
    // previous repeat instead of as written, so changes accumulate while
    // playing; stopping returns to the written notes. 0 = off.
    float mutationDrift = 0.0f;
    // Strength (0..1): every note's mutation chance is scaled by it; 0 turns
    // the lane's mutation off without touching the notes, 1 = as set.
    float mutationStrength = 1.0f;
    // Scale overlay (editing aid): keys outside the scale are shaded in the
    // roll; with snap, drawn and moved notes land on scale keys.
    bool pianoScaleEnabled = false;
    int pianoScaleMask = 0xAB5;  // bit 0 = C
    bool pianoScaleSnap = false;
    // The timeline's harmony track over the roll (docs/harmony-track-design.md):
    // 0 off, 1 show (chord names; rows shaded per chord over time: its tones
    // bright, its scale mid, the rest dark), 2 snap (as show, and a note drawn
    // or moved lands on the scale sounding there; Shift: on a chord tone).
    int pianoHarmony = 0;   // 3: follow (notes kept as degrees of the harmony)
    // Follow counts degrees in: 0 the chord's tones, 1 the chord's scale, 2
    // semitones above the root (bass lines).
    int pianoFollowAs = 0;
    // 3: a stack of its own on the chord's root, along the key there: Size
    // notes, each Step scale steps above the last (5 by 2: the ninth chord in
    // thirds, whatever the chord itself is; 4 by 3: fourths). The colour a
    // drone or an arpeggio plays over the same harmony.
    int pianoFollowStackSize = 5, pianoFollowStackStep = 2;
    // What the theory's places take as `as` (theory::placeSteps): the stack packed into one number.
    int followAs() const {
        return pianoFollowAs != 3 ? pianoFollowAs : 64 + 8 * std::clamp(pianoFollowStackSize, 2, 7) + std::clamp(pianoFollowStackStep, 1, 6);
    }
    // Random deviation (Random tab), rolled for every note in every repeat:
    // with the octave chance a note moves 1..range octaves, with the pitch
    // chance 1..range semitones (onto scale keys when snapping to the scale),
    // both ways (0), up only (1) or down only (2). 0 = off.
    // Position, duration and velocity deviate the same way, by any amount up
    // to their range: position and duration in percent of a grid step (later
    // / longer is up), velocity in percent of the full range.
    float randomOctave = 0.0f;
    int randomOctaveRange = 1;
    int randomOctaveDirection = 0;
    // Keep in range: moved notes stay between randomRangeLow and
    // randomRangeHigh (MIDI notes: an instrument's register). An octave or
    // pitch move that would leave it is taken the other way or a shorter
    // way, or not at all; pitch mutation picks only inside it; a note that
    // follows the harmony is moved by octaves back into it.
    bool randomInRange = false;
    int randomRangeLow = 40, randomRangeHigh = 84;
    int rangeLow() const { return std::clamp(randomRangeLow, 0, 127); }
    int rangeHigh() const { return std::clamp(randomRangeHigh, rangeLow(), 127); }
    // A pitch moved by octaves into the range when the option is on and the
    // range holds an octave (else as it is).
    int keptInRange(int pitch) const {
        if(!randomInRange) return pitch;
        const int lo = rangeLow(), hi = rangeHigh();
        if(hi - lo < 11) return pitch;
        while(pitch > hi) pitch -= 12;
        while(pitch < lo) pitch += 12;
        return pitch;
    }
    float randomPitch = 0.0f;
    int randomPitchRange = 2;
    int randomPitchDirection = 0;
    float randomOffset = 0.0f;
    int randomOffsetRange = 25;
    int randomOffsetDirection = 0;
    float randomLength = 0.0f;
    int randomLengthRange = 25;
    int randomLengthDirection = 0;
    float randomVelocity = 0.0f;
    int randomVelocityRange = 20;
    int randomVelocityDirection = 0;
    // (Timing: position or duration, which can make notes meet.)
    bool randomDeviatesTiming() const {
        return (randomOffset > 0.0f && randomOffsetRange > 0) || (randomLength > 0.0f && randomLengthRange > 0);
    }
    bool randomDeviates() const {
        return (randomOctave > 0.0f && randomOctaveRange > 0) || (randomPitch > 0.0f && randomPitchRange > 0) ||
               randomDeviatesTiming() || (randomVelocity > 0.0f && randomVelocityRange > 0);
    }
    // Piano Roll lanes: the chance curve, none or one. Ordinary Curve data
    // (curvePoints / curveTensions, values 0..1, in source beats like the
    // notes) drawn over the roll's PROB strip: a note's own probability is
    // multiplied by the curve's value where the note starts (see
    // ofxOceanodeTimelinePianoChanceAt). Empty: every note keeps its own.
    std::vector<ofxOceanodeTimelineLane> pianoChanceCurve;
    // Piano Roll lanes: the Relation, none or one. Another track of the same
    // timeline (relationTrackId; empty: none) whose Piano Roll level, where
    // each note of this lane starts, scales that note's chance: Avoid plays
    // less the louder the other sounds, Follow less the quieter. The level is
    // the loudest velocity sounding there (slides included), as that track
    // plays in that pass, read between relationLow (counts as silence) and
    // relationHigh (counts as full); relationAmount is how much of the
    // chance it can take. The other track is read with its own Relations
    // too, a few deep. See ofxOceanodeTimelineManager::pianoRelationScale.
    std::string relationTrackId;
    int relationMode = 0;   // 0 Avoid, 1 Follow
    float relationAmount = 1.0f;
    float relationLow = 0.0f, relationHigh = 1.0f;
    // Piano Roll lanes: the level shape, none or one. Every note's level
    // (its velocity, where the gate carries it) follows a shape over the
    // note, from its start to where it stops sounding: the notes stay plain
    // notes. The level is velocity x (Low + (1 - Low) x shape), shape 0..1:
    //   1 Swell       up in a line over Attack (a part of the note, drawn per
    //                 note between Min and Max), then down to End by the
    //                 note's end along (1 - u)^Fall
    //   2 Oscillator  one cycle of the Oscillator node over the note
    //                 (Roundness, Skew, Pulse width, Pow, BiPow: the core's
    //                 baseOscillator, as the LFO lane)
    // pianoShapeChance: the chance a note is shaped at all (else it stays at
    // Low for its whole length); notes starting together share the roll.
    // A track's Level Chance control scales it. See pianoShapeFactor.
    int pianoShapeKind = 0;
    // Piano Roll lanes: the gate delay, in milliseconds. Each note's pitch and
    // note handle values are set when it starts; its gate opens this much
    // later, so an instrument whose pitch glides (a lag on its Pitch) has
    // settled when the note strikes. 0: together, as always.
    float pianoGateDelayMs = 0.0f;
    float pianoShapeChance = 1.0f, pianoShapeLow = 0.0f;
    float pianoShapeAttackMin = 0.1f, pianoShapeAttackMax = 0.1f, pianoShapeEnd = 0.0f, pianoShapeFall = 1.0f;
    float pianoShapeRoundness = 0.5f, pianoShapeSkew = 0.0f, pianoShapePulseWidth = 0.5f, pianoShapePow = 0.0f, pianoShapeBiPow = 0.0f;
    // Piano Roll lanes: curves a piano tool automates over the clip (the
    // arpeggiator's Length, Velocity...), ordinary Curve data in source beats
    // with their real values (valueMin..valueMax), edited over the PROB strip
    // like the chance curve. Id "<lane id>/tool/<key>"; name: what the roll
    // shows. The timeline only keeps them in step with the clip's edits.
    std::vector<ofxOceanodeTimelineLane> pianoToolCurves;
    // Piano Roll lanes: the notes a piano tool derives this lane's notes
    // from (the arpeggiator's chords, while the notes are their arpeggio).
    // Kept in step with every edit of the clip, like the notes. Empty: none.
    std::vector<ofxOceanodeTimelinePianoNote> pianoSourceNotes;
    bool curveClamp = true;
    std::string curveInterpolation = "Linear";
    // Curve value scale: "" = Auto (the binding's valueScale), "Linear", "dB".
    // dB: the 0..1 point values are a decibel axis, from silence (0) through
    // ofxOceanodeTimelineScale::kDbFloor up to valueMax's level (1).
    std::string curveScale;
    // Number reuses the point list with absolute numeric values and holds
    // each value until the next point (no normalization or interpolation).
    std::vector<ofxOceanodeTimelineCurvePoint> curvePoints;
    std::vector<ofxOceanodeTimelineCurveTension> curveTensions;
    std::vector<ofxOceanodeTimelinePianoNote> pianoNotes;
    std::vector<std::string> expressionIds;
    void dropExpression(const std::string& id) {
        expressionIds.erase(std::remove(expressionIds.begin(),expressionIds.end(),id),expressionIds.end());
        for(auto& note:pianoNotes) note.expression.erase(id);
    }
    template<class Map> void remapExpression(Map map) {
        if(expressionIds.empty()) return;
        std::map<std::string,std::string> ids;
        for(auto& id:expressionIds) { auto old=id; id=map(old); ids[old]=id; }
        expressionIds.erase(std::remove(expressionIds.begin(),expressionIds.end(),std::string()),expressionIds.end());
        for(auto& note:pianoNotes) {
            auto values=std::move(note.expression); note.expression.clear();
            for(auto& v:values) if(ids.count(v.first) && !ids.at(v.first).empty()) note.expression[ids.at(v.first)]=v.second;
        }
    }

    // MultiValue / MultiGate: N independent rows, one component of a bound
    // vector-typed parameter per row (row i -> component i of whatever
    // vector<float>/vector<int>/vector<bool> parameter this lane's
    // bindingIds point at). See ofxOceanodeTimelineValueRegion/GateRegion
    // above. A lane only ever populates whichever of these two vectors
    // matches its own type; multiRowCount is shared by both so switching a
    // lane between MultiValue and MultiGate keeps the row count (not the
    // block data itself, which is type-specific).
    int multiRowCount = 4;
    std::vector<std::vector<ofxOceanodeTimelineValueRegion>> multiValueRows;
    std::vector<std::vector<ofxOceanodeTimelineGateRegion>> multiGateRows;
    // MultiValue: when true, a block's value is rounded to the nearest
    // integer everywhere it's entered or displayed (drag, the numeric edit
    // popup, and the label drawn on the block) -- purely a display/editing
    // convenience toggle on the lane, independent of whatever type the
    // bound vector parameter itself is (a vector<float> parameter still
    // happily accepts "3.0, 5.0" strings).
    bool multiValueInteger = false;
    // MultiSlider ("step value"): a DENSE per-cell value grid, one entry
    // per step (sized to stepCount, reusing this lane's own stepCount/
    // beatsPerStep grid rather than duplicating them) -- unlike the Step
    // lane's sparse `step.steps` (only has an entry where the user placed
    // one, whose height is a fire *probability*), every cell here always
    // holds a value (default 0) and that value IS the output, mapped
    // through valueMin/valueMax. Painted with a continuous vertical-drag
    // stroke, matching the old standalone "Step Value Track" node
    // (ofxSantiNodes/stepValueTrack.h).
    std::vector<float> multiSliderValues;
    // Curve / MultiSlider: optional value-axis "snap to grid" -- when >= 2,
    // the lane's value range (0..1 for Curve, valueMin..valueMax for
    // MultiSlider) is divided into this many evenly-spaced discrete levels,
    // drawn as horizontal guide lines, and any value entered by dragging or
    // painting magnetizes to the nearest one. 0 (the default) means free
    // (no value snapping) -- separate from beatsPerStep, which is the
    // existing *time*-axis grid every lane type already has.
    int valueQuantizeSteps = 0;
    // Curve lanes: snap edited values to valueQuantizeSteps levels. The step
    // count is kept when snapping is switched off.
    bool valueSnap = false;
    // Read-only remnants of the first Wave format, in which audio and its
    // volume envelope were lanes inside a clip. Nothing creates either any
    // more: createLane refuses the Wave type, no selector offers it, and
    // fromJson folds both onto the clip and its track and drops the lane.
    // They are still parsed so old presets keep loading, and are no longer
    // written back out.
    std::string waveFilePath;
    float waveGain = 1.0f;
    bool isWaveVolume = false;
    // LFO lanes: the oscillator's control sublanes, one per control (see
    // kLfoParameters), kept in that order. Each uses ordinary Curve data
    // (curvePoints / curveTensions / curveInterpolation, plus the lfo* fields
    // below) and its own muted / solo / chance, solo scoped to its siblings.
    // Kept when the lane is switched to another type, so switching back
    // restores them; only saved for LFO lanes.
    std::vector<ofxOceanodeTimelineLane> lfoControls;
    // Multi Curve lanes: the curves, in component order. Each holds ordinary
    // Curve data (curvePoints / curveTensions); everything else about them is
    // copied from the lane (ofxOceanodeTimelineSyncMultiCurves). Kept when the
    // lane is switched to another type; only saved for Multi Curve lanes.
    // A curve's `name` is its label (empty: its number).
    std::vector<ofxOceanodeTimelineLane> multiCurves;
    // Multi Curve lanes: the editor shows each curve in a lane of its own,
    // one below the other, instead of one at a time behind tabs.
    bool multiCurveStacked = false;
    // LFO control sublanes: which control this is (kLfoParameters id), so
    // the evaluator and editor do not infer it from the user-facing name.
    std::string lfoParameter;
    // LFO lanes also offer a "Value" mode (curveInterpolation == "Value"): the
    // control holds this constant (normalized 0..1 like curve point values)
    // and the curve points are kept untouched for when another mode is chosen.
    float lfoValue = 0.5f;
    // Frequency lane: point / value edits snap to the musical grid values.
    bool lfoSnap = false;
    // Frequency lane grid: 0 = straight, 1 = triplet, 2 = dotted. Changing it
    // only affects new edits; existing points keep their values.
    int lfoSnapMode = 0;
    // Drum Grid: the kit pieces (see ofxOceanodeTimelineDrumRow). Steps are
    // beatsPerStep long; probability rolls use probabilitySeed.
    std::vector<ofxOceanodeTimelineDrumRow> drumRows;
    // Swing: hits on odd multiples of drumSwingBeats are delayed by
    // drumSwing (0..0.75) of drumSwingBeats.
    float drumSwing = 0.0f;
    double drumSwingBeats = 0.25;
    // Editing grid (where new hits snap, which columns are drawn): the
    // timeline's master grid (true) or beatsPerStep. Playback never depends
    // on it. Saved as "stepFollow" in the lane's drumGrid.
    bool drumStepFollow = true;
};

// Gives an LFO lane's control sublanes the ids derived from the lane's own
// (see ofxOceanodeTimelineLfoControlKey). Called wherever a lane gets a new id.
// A Multi Curve lane's curves take their id and everything but their points
// from the lane: the curve editor and the clip operations read a curve as an
// ordinary Curve lane. Called wherever the lane's settings or id change.
inline void ofxOceanodeTimelineSyncMultiCurves(ofxOceanodeTimelineLane& lane) {
    for(size_t index = 0; index < lane.multiCurves.size(); ++index) {
        auto& curve = lane.multiCurves[index];
        curve.id = ofxOceanodeTimelineMultiCurveKey(lane.id, static_cast<int>(index));
        curve.type = ofxOceanodeTimelineLaneType::Curve;
        curve.valueMin = lane.valueMin;
        curve.valueMax = lane.valueMax;
        curve.curveClamp = lane.curveClamp;
        curve.curveInterpolation = lane.curveInterpolation;
        curve.curveScale = "Linear"; // no decibel axis: one range for every curve
        curve.valueSnap = lane.valueSnap;
        curve.valueQuantizeSteps = lane.valueQuantizeSteps;
        curve.curveTensions.resize(curve.curvePoints.empty() ? 0 : curve.curvePoints.size() - 1);
    }
}

// Grows (each new curve a 0..1 ramp over the content) or shrinks (dropping
// the last curves) a Multi Curve lane's curves.
inline void ofxOceanodeTimelineSetMultiCurveCount(ofxOceanodeTimelineLane& lane, int count, double contentDurationBeats) {
    count = std::max(1, std::min(kOfxOceanodeTimelineMaxMultiCurves, count));
    while(static_cast<int>(lane.multiCurves.size()) < count) {
        ofxOceanodeTimelineLane curve;
        curve.curvePoints = {{0.0, 0.0f}, {std::max(1.0 / 24.0, contentDurationBeats), 1.0f}};
        lane.multiCurves.push_back(std::move(curve));
    }
    lane.multiCurves.resize(static_cast<size_t>(count));
    ofxOceanodeTimelineSyncMultiCurves(lane);
}

inline void ofxOceanodeTimelineSyncLfoControlIds(ofxOceanodeTimelineLane& lane) {
    for(auto& control : lane.lfoControls)
        control.id = ofxOceanodeTimelineLfoControlKey(lane.id, control.lfoParameter);
    for(auto& curve : lane.pianoChanceCurve) curve.id = lane.id + "/chance";
    for(auto& curve : lane.pianoToolCurves) {
        const auto at = curve.id.rfind("/tool/");
        curve.id = lane.id + "/tool/" + (at == std::string::npos ? curve.id : curve.id.substr(at + 6));
    }
    ofxOceanodeTimelineSyncMultiCurves(lane);
}

// A piano tool's curve over a lane (pianoToolCurves), by its key.
inline std::string ofxOceanodeTimelinePianoToolCurveKey(const ofxOceanodeTimelineLane& curve) {
    const auto at = curve.id.rfind("/tool/");
    return at == std::string::npos ? std::string() : curve.id.substr(at + 6);
}
inline ofxOceanodeTimelineLane* ofxOceanodeTimelinePianoToolCurve(ofxOceanodeTimelineLane& lane, const std::string& key) {
    for(auto& curve : lane.pianoToolCurves) if(ofxOceanodeTimelinePianoToolCurveKey(curve) == key) return &curve;
    return nullptr;
}
inline const ofxOceanodeTimelineLane* ofxOceanodeTimelinePianoToolCurve(const ofxOceanodeTimelineLane& lane, const std::string& key) {
    for(const auto& curve : lane.pianoToolCurves) if(ofxOceanodeTimelinePianoToolCurveKey(curve) == key) return &curve;
    return nullptr;
}
// Made flat at `value` over the content when the lane has none of that key.
inline ofxOceanodeTimelineLane& ofxOceanodeTimelineEnsurePianoToolCurve(ofxOceanodeTimelineLane& lane, const std::string& key,
                                                                        const std::string& name, float valueMin, float valueMax,
                                                                        float value, double contentDurationBeats) {
    auto* curve = ofxOceanodeTimelinePianoToolCurve(lane, key);
    if(curve == nullptr) {
        lane.pianoToolCurves.emplace_back();
        curve = &lane.pianoToolCurves.back();
        curve->id = lane.id + "/tool/" + key;
        curve->curvePoints = {{0.0, value}, {std::max(1.0 / 24.0, contentDurationBeats), value}};
    }
    curve->name = name;
    curve->type = ofxOceanodeTimelineLaneType::Curve;
    curve->valueMin = valueMin;
    curve->valueMax = valueMax;
    curve->curveClamp = true;
    curve->curveScale = "Linear";
    if(curve->curveInterpolation != "Step" && curve->curveInterpolation != "Sigmoid" && curve->curveInterpolation != "LogExp")
        curve->curveInterpolation = "Linear";
    curve->curveTensions.resize(curve->curvePoints.empty() ? 0 : curve->curvePoints.size() - 1);
    return *curve;
}
// Its value at a source beat (flat before its first point and after its last).
inline float ofxOceanodeTimelinePianoToolCurveAt(const ofxOceanodeTimelineLane& curve, double sourceBeat) {
    if(curve.curvePoints.empty()) return curve.valueMin;
    return std::max(curve.valueMin, std::min(curve.valueMax, ofxOceanodeTimelineCurve::valueAtBeat(
        curve.curvePoints, curve.curveTensions, curve.curveInterpolation, sourceBeat, curve.curvePoints.front().value)));
}
inline void ofxOceanodeTimelineRemovePianoToolCurve(ofxOceanodeTimelineLane& lane, const std::string& key) {
    lane.pianoToolCurves.erase(std::remove_if(lane.pianoToolCurves.begin(), lane.pianoToolCurves.end(),
        [&](const auto& curve) { return ofxOceanodeTimelinePianoToolCurveKey(curve) == key; }), lane.pianoToolCurves.end());
}

// The rules a note of this mutation group follows (0 = A; a missing group
// falls back to A).
inline ofxOceanodeTimelineMutationRules ofxOceanodeTimelineMutationRulesFor(const ofxOceanodeTimelineLane& lane, int group) {
    if(group <= 0 || group > static_cast<int>(lane.mutationGroups.size())) return lane.mutation;
    using Rules = ofxOceanodeTimelineMutationRules;
    const auto& entry = lane.mutationGroups[group - 1];
    const auto& own = entry.rules;
    Rules rules = lane.mutation;
    if(entry.overrides & Rules::PitchStrength) rules.pitchStrength = own.pitchStrength;
    if(entry.overrides & Rules::PitchRange) rules.pitchRange = own.pitchRange;
    if(entry.overrides & Rules::PitchDirection) rules.pitchDirection = own.pitchDirection;
    if(entry.overrides & Rules::ScaleMask) rules.scaleMask = own.scaleMask;
    if(entry.overrides & Rules::PitchUnit) rules.pitchUnit = own.pitchUnit;
    if(entry.overrides & Rules::OffsetStrength) rules.offsetStrength = own.offsetStrength;
    if(entry.overrides & Rules::OffsetSteps) rules.offsetSteps = own.offsetSteps;
    if(entry.overrides & Rules::LengthStrength) rules.lengthStrength = own.lengthStrength;
    if(entry.overrides & Rules::LengthSteps) rules.lengthSteps = own.lengthSteps;
    if(entry.overrides & Rules::LengthQuantum) rules.lengthQuantum = own.lengthQuantum;
    if(entry.overrides & Rules::LengthDirection) rules.lengthDirection = own.lengthDirection;
    if(entry.overrides & Rules::VelocityStrength) rules.velocityStrength = own.velocityStrength;
    if(entry.overrides & Rules::VelocityRange) rules.velocityRange = own.velocityRange;
    if(entry.overrides & Rules::OffsetDirection) rules.offsetDirection = own.offsetDirection;
    if(entry.overrides & Rules::VelocityDirection) rules.velocityDirection = own.velocityDirection;
    if(entry.overrides & Rules::OffsetQuantum) rules.offsetQuantum = own.offsetQuantum;
    return rules;
}

// A lane's in and out points as timeline beats [from, to) inside its clip.
inline bool ofxOceanodeTimelineLaneHasWindow(const ofxOceanodeTimelineLane& lane) {
    return lane.windowInBeats > 1e-9 || lane.windowOutBeats >= 0.0;
}
// What a Piano Roll lane's chance curve leaves of a note's probability
// (0..1) for a note starting at a source beat; 1 without a curve.
inline bool ofxOceanodeTimelineHasPianoChanceCurve(const ofxOceanodeTimelineLane& lane) {
    return !lane.pianoChanceCurve.empty() && !lane.pianoChanceCurve.front().curvePoints.empty();
}
inline float ofxOceanodeTimelinePianoChanceAt(const ofxOceanodeTimelineLane& lane, double sourceBeat) {
    if(!ofxOceanodeTimelineHasPianoChanceCurve(lane)) return 1.0f;
    const auto& curve = lane.pianoChanceCurve.front();
    return std::max(0.0f, std::min(1.0f, ofxOceanodeTimelineCurve::valueAtBeat(
        curve.curvePoints, curve.curveTensions, curve.curveInterpolation, sourceBeat, 1.0f)));
}
// The lane's chance curve, made (flat at 100% over the content) when it has none.
inline ofxOceanodeTimelineLane& ofxOceanodeTimelineEnsurePianoChanceCurve(ofxOceanodeTimelineLane& lane, double contentDurationBeats) {
    if(lane.pianoChanceCurve.empty()) lane.pianoChanceCurve.emplace_back();
    lane.pianoChanceCurve.resize(1);
    auto& curve = lane.pianoChanceCurve.front();
    curve.id = lane.id + "/chance";
    curve.type = ofxOceanodeTimelineLaneType::Curve;
    curve.valueMin = 0.0f; curve.valueMax = 1.0f;
    curve.curveClamp = true;
    curve.curveScale = "Linear";
    if(curve.curveInterpolation != "Step" && curve.curveInterpolation != "Sigmoid" && curve.curveInterpolation != "LogExp")
        curve.curveInterpolation = "Linear";
    if(curve.curvePoints.empty())
        curve.curvePoints = {{0.0, 1.0f}, {std::max(1.0 / 24.0, contentDurationBeats), 1.0f}};
    curve.curveTensions.resize(curve.curvePoints.size() - 1);
    return curve;
}

// Removes group (1..3); its notes go back to A and later groups move down.
inline void ofxOceanodeTimelineRemoveMutationGroup(ofxOceanodeTimelineLane& lane, int group) {
    if(group <= 0 || group > static_cast<int>(lane.mutationGroups.size())) return;
    lane.mutationGroups.erase(lane.mutationGroups.begin() + (group - 1));
    for(auto& note : lane.pianoNotes) {
        if(note.mutationGroup == group) note.mutationGroup = 0;
        else if(note.mutationGroup > group) --note.mutationGroup;
    }
}

// A Global Track keyframe: the patch's state at one position of its clip.
// Values are the parameters' automation texts (parameterValueForAutomation)
// by path, relative to the sequence's canvas like a binding's path. The map
// is shared between copies (an engine's played copy, undo snapshots) and
// never edited in place: a change makes a new map and a new stamp, so the
// stamp alone tells whether the content changed (see sequenceSignature).
struct ofxOceanodeTimelineGlobalKeyframe {
    double beat = 0.0; // the clip's source beats
    std::shared_ptr<const std::map<std::string, std::string>> values;
    // The easing of the transition from this keyframe to the next: a
    // sigmoid like a Curve lane's segment (neutral: linear). It shapes how
    // far along the way every interpolated parameter is.
    ofxOceanodeTimelineCurveTension ease;
    uint64_t stamp = 0;
    static uint64_t nextStamp() {
        static std::atomic<uint64_t> counter{0};
        return ++counter;
    }
    // Counts the loads of keyframes from a file. A preset load sets the
    // parameters to their saved values behind a playing track's back, so
    // every track writes its values again after one.
    static std::atomic<uint64_t>& loadCount() {
        static std::atomic<uint64_t> counter{0};
        return counter;
    }
};

// The transition into a clip of a Macro Morphing Track, from the clip it
// overlaps (ofxOceanodeTimelineClip::morphIn): what the MacroMixer node asks
// for when it starts one. Its length is the overlap, its progress the
// playhead's position in it. Kept on the later clip, so it follows that clip
// when the clips are moved.
struct ofxOceanodeTimelineMorphTransition {
    bool morph = false;      // Morph; off: Mix
    float biPow = 0.0f;      // the shape of the progress, -1..1 (the node's Bi Pow; 0: linear)
    float logBlend = 1.0f;   // the amount of log blending of a morph, 0..1 (the node's Log Blend)
    // A Morph on the outgoing source's own graph when the two sources allow
    // it (one graph instead of two); on two graphs otherwise.
    bool inPlace = false;
    // The morph policies of this transition and the mix policy of each
    // router it overrides, as the track's engine reads them (null: the
    // track's defaults). JSON, so the model needs no mixer header.
    ofJson morphPolicies;
    ofJson routerOverrides;
    // Changes whenever the two JSON values do, so a signature hashes the
    // stamp instead of them (see setMorphTransition). Not saved.
    uint64_t stamp = 0;
    static uint64_t nextStamp() {
        static std::atomic<uint64_t> counter{0};
        return ++counter;
    }
    bool isDefault() const {
        return !morph && !inPlace && biPow == 0.0f && logBlend == 1.0f && morphPolicies.is_null() && routerOverrides.is_null();
    }
};

struct ofxOceanodeTimelineClip {
    std::string id;
    std::string name;
    double startBeat = 0.0;
    double durationBeats = 4.0;
    // The source length is kept separately so a clip can be stretched without
    // destroying its original content length.
    double contentDurationBeats = 4.0;
    // Timeline beats occupied by one source beat. Keeping this independently
    // from the total clip duration lets a stretched cycle retain its scale
    // when the visible clip edge is later extended to add repetitions.
    double contentStretch = 1.0;
    bool repeatContent = true;
    // Where in its content the clip starts playing, in source beats
    // (0 <= offset < contentDurationBeats): the content plays rotated, from
    // there to its end and on from its start. Automation clips only; Wave
    // clips keep their file position in waveSourceStartBeat, and use this
    // only while they repeat: where in the slice the first pass starts.
    double contentOffsetBeats = 0.0;
    // Added to it while playing, never saved nor edited: the notes node's
    // Step Offset (ofxOceanodeTimelineInstrument::playOffsetBeats), set each
    // frame (refreshPlayOffsets). Its sign follows contentOffsetBeats: a
    // positive play offset delays the notes, so it is subtracted there.
    mutable double playOffsetBeats = 0.0;
    // What a Trim of the clip's start hides (resizeClipStart): the content
    // that was before the clip's start, as a clip of its own -- its lanes
    // (by id) hold what was cut from this clip's, over [0, its
    // contentDurationBeats). Never played or drawn; trimming the start back
    // out joins it to the clip again. Replaced, never edited in place.
    // (A Wave clip hides nothing here: its file is always whole.)
    std::shared_ptr<const ofxOceanodeTimelineClip> hiddenStart;
    // A macro clip (on a macro track) plays its macro's timeline through its
    // own timing: content length = one pass of that timeline, stretch = its
    // tempo ratio, offset = which section plays. The macro snapshot recalled
    // when it starts (-1: none).
    int macroSnapshot = -1;
    // A macro clip playing its macro's timeline backwards (the timeline
    // itself is shared and stays as written). Other clips reverse by
    // rewriting their content (reverseClip); Wave clips use waveReverse.
    bool reversed = false;
    // A clip of a timeline track: the pattern of the placed timeline it plays
    // (ofxOceanodeTimelineSequence::pattern, 0-based), whichever pattern that
    // timeline shows; -1: the one it is on. Arrangements: blocks of patterns.
    int placedPattern = -1;
    // A clip of a Macro Morphing Track (ofxOceanodeTimelineTrack::isMorphTrack)
    // plays one source of the track's engine: that source's id there. Where
    // it overlaps the clip before it, the two are in transition: morphIn says
    // how. No lanes.
    std::string morphSource;
    ofxOceanodeTimelineMorphTransition morphIn;
    bool muted = false; // Preserve content while removing this clip from playback.
    // Probability (0..1) that the whole clip plays. Rolled again every time
    // the clip starts: each play/seek and each loop pass. The result is not
    // stored here: see ofxOceanodeTimelineClipChanceSilenced().
    float chance = 1.0f;
    // The clip whose roll this one shares (its id; empty: its own): linked,
    // the two play or rest together on every pass (a gap that only cuts when
    // the hit it frames plays). Its chance follows that clip's
    // (setClipChanceLink); edited by hand, the link goes.
    std::string chanceLink;
    // FX Track clips (ofxOceanodeTimelineFxTracks.inl): each block of the
    // clip's Toggle lane plays one of its track's effects, or none. fxChance:
    // the chance a block plays one at all; then one is drawn by its weight
    // in fxWeights (effect id -> weight; an effect not listed weighs 1, 0
    // leaves it out). Rolled per block, repeat and loop pass.
    float fxChance = 1.0f;
    std::map<std::string, float> fxWeights;
    // Created by "Capture state as curve points". A track keeps at most one
    // such clip and grows it as captures are made at new playhead positions.
    // This is persisted so the workflow continues after loading a preset.
    bool isStateCapture = false;
    // Audio clips belong to a Wave track. These fields intentionally live on
    // the clip rather than on a lane: a Wave track can contain several
    // independently placed files. Volume is not here -- it belongs to the
    // whole track (gain plus an envelope in timeline-beat space), which is
    // what evaluateWaveClipVolume resolves.
    std::string waveFilePath;
    float waveGain = 1.0f;
    // Set by normalizeWaveClip, apart from waveGain and on top of it: what
    // brings the file's loudest peak to full scale, however quiet it is (up
    // to kWaveNormalizeGainMax). 1 means not normalized.
    float waveNormalizeGain = 1.0f;
    // Base playback multiplier for this audio clip. Stretching the clip
    // changes the effective rate sent to the audio provider, while this
    // value remains the user-facing clip property. It is tape speed, so
    // it is the clip's transposition as well: 2^(semitones / 12).
    float wavePlaybackRate = 1.0f;
    // Offset into the full source file, expressed in source beats. A newly
    // loaded clip starts at zero; splitting a clip advances this for the
    // right-hand slice while keeping both clips pointed at the same file.
    // Trimming an edge moves this and contentDurationBeats (the slice's
    // length): the file itself is never cut, so a trim can always be undone
    // by trimming back out. With repeatContent the slice loops, each pass
    // contentStretch timeline beats per source beat.
    double waveSourceStartBeat = 0.0;
    // Full-file duration in the same source-beat domain as
    // waveSourceStartBeat. Keeping this fixed when BPM changes makes slice
    // boundaries stable instead of recomputing the file length from the
    // current transport tempo every frame.
    double waveFileDurationBeats = 0.0;
    bool waveReverse = false;
    // A clip longer or shorter than its sound plays it faster or slower.
    // Off, that is tape speed: the pitch follows. On, the audio backend
    // stretches it in time and keeps its pitch (when it can: see
    // ofxOceanodeTimelineWaveAudioProvider::setWaveClipTimestretch).
    bool waveTimestretch = false;
    // Fades at the clip's two ends, in timeline beats of the visible clip:
    // the volume rises from silence over the first and falls to it over the
    // second (see ofxOceanodeTimelineWaveform::fadeGain).
    double waveFadeInBeats = 0.0;
    double waveFadeOutBeats = 0.0;
    // Each fade's curve: a sigmoid segment, as a Curve lane's (an S by
    // default; inflection 0.5 with steepness 1 is a straight line).
    ofxOceanodeTimelineCurveTension waveFadeInTension{0.5f, 2.0f};
    ofxOceanodeTimelineCurveTension waveFadeOutTension{0.5f, 2.0f};
    // Where this clip starts over an earlier clip of its track that is still
    // sounding, the two crossfade over the overlap: this names the curve
    // (one of ofxOceanodeTimelineWaveform::crossfadeCurves()).
    std::string waveCrossfadeCurve = "Equal power";
    int waveNumChannels = 0;
    double waveFileDurationMs = 0.0;
    // The file's envelope: for each channel, a run of [min, max] pairs over
    // equal slices of the whole file (see ofxOceanodeTimelineWaveform).
    // Rebuilt from the file by reloadWaveform, never saved.
    std::vector<float> waveformPeaks;
    std::vector<ofxOceanodeTimelineLane> lanes;
    // A Global Track's clip: the patch states it interpolates between,
    // sorted by beat. No lanes.
    std::vector<ofxOceanodeTimelineGlobalKeyframe> globalKeyframes;
};

inline bool ofxOceanodeTimelineClipHasLfoLane(const ofxOceanodeTimelineClip& clip) {
    for(const auto& lane : clip.lanes)
        if(ofxOceanodeTimelineIsLfoLane(lane.type)) return true;
    return false;
}

// A lane's in and out points as timeline beats [from, to) inside its clip.
inline void ofxOceanodeTimelineLaneWindow(const ofxOceanodeTimelineClip& clip, const ofxOceanodeTimelineLane& lane,
                                         double& fromBeat, double& toBeat) {
    const double end = clip.startBeat + std::max(0.0, clip.durationBeats);
    fromBeat = std::min(end, clip.startBeat + std::max(0.0, lane.windowInBeats));
    toBeat = lane.windowOutBeats < 0.0 ? end : std::max(fromBeat, std::min(end, clip.startBeat + lane.windowOutBeats));
}
// Whether the lane plays at a beat of its clip's timeline (always, without a window).
inline bool ofxOceanodeTimelineLaneCoversBeat(const ofxOceanodeTimelineClip& clip, const ofxOceanodeTimelineLane& lane, double beat) {
    if(!ofxOceanodeTimelineLaneHasWindow(lane)) return true;
    double fromBeat = 0.0, toBeat = 0.0;
    ofxOceanodeTimelineLaneWindow(clip, lane, fromBeat, toBeat);
    return beat >= fromBeat - 1e-9 && beat < toBeat - 1e-9;
}

struct ofxOceanodeTimelineTrack;
// A wave clip's envelope cache (ofxOceanodeTimelineClip::waveformPeaks):
// channels x bins x [min, max], each bin an equal slice of the whole file.
namespace ofxOceanodeTimelineWaveform {
    // Bins per channel for a long file; a file with fewer frames gets one per frame.
    constexpr int kMaxBins = 4096;
    // Bins per channel in a cache, 0 when it does not have this layout.
    inline int binCount(const std::vector<float>& peaks, int channels) {
        if(channels <= 0 || peaks.empty() || peaks.size() % (static_cast<size_t>(channels) * 2) != 0) return 0;
        return static_cast<int>(peaks.size() / (static_cast<size_t>(channels) * 2));
    }
    // The lowest and highest sample of a channel between two positions in the
    // file (0..1, from < to). A span wider than a bin takes every bin it
    // touches; a narrower one is interpolated between bins, so a zoomed-in
    // waveform is a smooth shape rather than steps. False when there is no data.
    inline bool range(const std::vector<float>& peaks, int channels, int channel,
                      double from, double to, float& low, float& high) {
        const int bins = binCount(peaks, channels);
        if(bins <= 0 || channel < 0 || channel >= channels || !(to > from)) return false;
        const float* data = peaks.data() + static_cast<size_t>(channel) * bins * 2;
        from = std::max(0.0, std::min(1.0, from));
        to = std::max(0.0, std::min(1.0, to));
        if((to - from) * bins >= 1.0) {
            const int first = std::min(bins - 1, static_cast<int>(from * bins));
            const int last = std::max(first, std::min(bins - 1, static_cast<int>(std::ceil(to * bins)) - 1));
            low = data[first * 2]; high = data[first * 2 + 1];
            for(int bin = first + 1; bin <= last; ++bin) {
                low = std::min(low, data[bin * 2]);
                high = std::max(high, data[bin * 2 + 1]);
            }
            return true;
        }
        // Bin values sit at their bins' centres.
        auto at = [&](double position, float& lo, float& hi) {
            const double p = std::max(0.0, std::min(static_cast<double>(bins - 1), position * bins - 0.5));
            const int a = static_cast<int>(p), b = std::min(bins - 1, a + 1);
            const float t = static_cast<float>(p - a);
            lo = data[a * 2] + (data[b * 2] - data[a * 2]) * t;
            hi = data[a * 2 + 1] + (data[b * 2 + 1] - data[a * 2 + 1]) * t;
        };
        float lowEnd = 0.0f, highEnd = 0.0f;
        at(from, low, high);
        at(to, lowEnd, highEnd);
        low = std::min(low, lowEnd);
        high = std::max(high, highEnd);
        return true;
    }
    // The slice of its file a clip plays, as the audio pass maps it: where it
    // starts and how much it spans, in fractions of the file. bpm: for a
    // clip whose file length in beats is not known yet. False when empty.
    bool slice(const ofxOceanodeTimelineClip& clip, float bpm, double& start, double& span);
    // The loudest sample (0..1 for a file within full scale) of that slice,
    // in any channel, before the clip's gain.
    float peak(const ofxOceanodeTimelineClip& clip, float bpm);
    // A clip's fade lengths as they apply: inside the clip, never overlapping.
    inline void fades(const ofxOceanodeTimelineClip& clip, double& in, double& out) {
        const double length = std::max(0.0, clip.durationBeats);
        in = std::max(0.0, std::min(clip.waveFadeInBeats, length));
        out = std::max(0.0, std::min(clip.waveFadeOutBeats, length - in));
    }
    // The fades a clip plays with on its track. An end that overlaps
    // another clip crossfades with it over the overlap (replacing the clip's
    // own fade there); the other end keeps the clip's own fade.
    struct Fades {
        double in = 0.0, out = 0.0;               // beats, inside the clip, never overlapping
        bool crossIn = false, crossOut = false;   // that end is a crossfade
        std::string inCurve, outCurve;            // the crossfade's curve
        std::string crossOutClipId;               // the clip coming in over this one's end
        ofxOceanodeTimelineCurveTension inTension, outTension;
    };
    // The curves a crossfade can take, the default first.
    const std::vector<std::string>& crossfadeCurves();
    // How far in the incoming clip is (0..1) at a position through a
    // crossfade; the outgoing one is at the same curve read from the end.
    float crossfadeShape(const std::string& curve, float position);
    Fades resolveFades(const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineClip& clip);
    // What fades leave of a clip's volume (0..1) at a beat counted from its start.
    float fadeGain(const Fades& fades, const ofxOceanodeTimelineClip& clip, double localBeat);
    // The same with the clip's own fades alone (no neighbours).
    float fadeGain(const ofxOceanodeTimelineClip& clip, double localBeat);
}

// Canonical conversion between source beats (the data stored in a clip) and
// timeline beats (where the clip is displayed and played). Keeping this in
// the model prevents the controller and evaluator from developing subtly
// different stretch/repeat behaviour.
namespace ofxOceanodeTimelineClipTime {
    double sourceDuration(const ofxOceanodeTimelineClip& clip);
    double stretch(const ofxOceanodeTimelineClip& clip);
    // One-shots fit their source to the visible length, even when an external
    // producer has not synchronized the stored contentStretch field.
    double effectiveStretch(const ofxOceanodeTimelineClip& clip);
    double cycleDuration(const ofxOceanodeTimelineClip& clip);
    double sourceToTimelineBeat(const ofxOceanodeTimelineClip& clip,
                                double sourceBeat, int64_t cycle = 0);
    double timelineToSourceBeat(const ofxOceanodeTimelineClip& clip,
                                double timelineBeat);
    int64_t cycleIndex(const ofxOceanodeTimelineClip& clip,
                       double timelineBeat);
    // contentOffsetBeats kept inside [0, source duration).
    double contentOffset(const ofxOceanodeTimelineClip& clip);
    // What plays: contentOffset with the clip's play offset (the notes node's
    // Step Offset), inside [0, source duration). The source <-> timeline
    // mappings use it; edits keep using contentOffset.
    double playedOffset(const ofxOceanodeTimelineClip& clip);
    // Whether the clip shows repeats of its content: it is set to repeat and
    // plays more than one pass of it, or plays it turned (from an offset).
    // These are what the Edge tool's Trim keeps. (New clips are set to
    // repeat; one that shows a single pass or less has no repeats to keep.)
    bool showsRepeats(const ofxOceanodeTimelineClip& clip);
}

// Where a sequence's beats sit on the main timeline: sequence beat b plays at
// offset + b * ratio. The main timeline plays through the identity map; a
// macro clip gives its macro's sequence the map of each of its repeats
// (matching ofxOceanodeTimelineClipTime). Both
// evaluation walks and the Wave pass convert through it, in one place.
struct ofxOceanodeTimelineTimeMap {
    double offset = 0.0;  // main-timeline beat of sequence beat 0
    double ratio = 1.0;   // main-timeline beats per sequence beat (> 0)
    double toTimeline(double sequenceBeat) const { return offset + sequenceBeat * ratio; }
    double toSequence(double timelineBeat) const { return (timelineBeat - offset) / ratio; }
    // The map of a sequence placed inside this one by `inner`.
    ofxOceanodeTimelineTimeMap then(const ofxOceanodeTimelineTimeMap& inner) const {
        return {toTimeline(inner.offset), ratio * inner.ratio};
    }
};

// What evaluation rolls for: clip chance, step/note/gate probability,
// mutation and drift. Playback state, passed to evaluation and never stored
// on the timeline data, so the scheduler can probe the next loop pass without
// touching what the current frame plays.
struct ofxOceanodeTimelinePlayContext {
    uint64_t generation = 0; // transport generation (play, seek, stop)
    uint64_t pass = 0;       // loop pass
    uint64_t salt = 0;       // per session, so a fresh launch rolls anew
    // The copy of a sequence being evaluated; 0 is the main timeline, whose
    // rolls it leaves unchanged.
    uint64_t instanceKey = 0;
    // The seed step/note probability and mutations roll with.
    uint64_t epoch() const;
    ofxOceanodeTimelinePlayContext nextPass() const {
        auto next = *this;
        ++next.pass;
        return next;
    }
};
// Whether a clip's chance leaves it out of this pass of this copy.
bool ofxOceanodeTimelineClipChanceSilenced(const ofxOceanodeTimelineClip& clip,
                                           const ofxOceanodeTimelinePlayContext& context);
bool ofxOceanodeTimelineLaneChanceSilenced(const ofxOceanodeTimelineLane& lane,
                                           const ofxOceanodeTimelinePlayContext& context);
// A Curve lane's normalized value where its clip starts (atEnd false) or
// ends (its last value, before a repeat wraps): what playback chases into
// the gaps around the clip (see collectActiveValues). False for other lanes
// and for a curve without points.
bool ofxOceanodeTimelineCurveEdgeValue(const ofxOceanodeTimelineClip& clip, const ofxOceanodeTimelineLane& lane,
                                       bool atEnd, float& value);
// Where no clip plays one of a track's targets, the normalized value playback
// chases there (see collectActiveValues), as the editors draw it: before the
// first clip its first value, after a clip (the one ending latest) its last,
// up to the next clip or, after the last, forever (toBeat infinite). From
// audible Curve lanes of unmuted clips only; none for a bypassed target or a
// piano gate's (it rests at 0). Track audibility is the caller's to check.
struct ofxOceanodeTimelineCurveChaseSegment {
    double fromBeat = 0.0, toBeat = 0.0;
    const ofxOceanodeTimelineClip* clip = nullptr; // whose value it holds
    const ofxOceanodeTimelineLane* lane = nullptr;
    float value = 0.0f;
};
std::vector<ofxOceanodeTimelineCurveChaseSegment> ofxOceanodeTimelineCurveChaseSegments(
    const ofxOceanodeTimelineTrack& track, const std::string& bindingId);

// Curve lanes in decibels (a gain parameter): shared by the evaluator and the
// editor so the curve always draws what it applies. Normalized 0 is silence,
// anything above runs from kDbFloor dB to the level of valueMax (its top).
namespace ofxOceanodeTimelineScale {
    constexpr float kDbFloor = -60.0f;
    bool isDecibels(const ofxOceanodeTimelineLane& lane, const ofxOceanodeTimelineParameterBinding* binding);
    float topDb(const ofxOceanodeTimelineLane& lane);
    float normalizedToDb(const ofxOceanodeTimelineLane& lane, float normalized);   // -inf at 0
    float dbToNormalized(const ofxOceanodeTimelineLane& lane, float db);
    float normalizedToGain(const ofxOceanodeTimelineLane& lane, float normalized);
    float gainToNormalized(const ofxOceanodeTimelineLane& lane, float gain);
}

// A track's LFO sampled at a timeline beat (see ofxOceanodeTimelineManager::evaluateLfoTrack):
// the first LFO lane of each of its clips.
struct ofxOceanodeTimelineLfoSample {
    bool active = false;  // a clip with an LFO lane covers this beat
    float value = 0.0f;   // shaped LFO result, normalized 0..1 (as the lane draws it)
    float phase = 0.0f;   // raw 0..1 ramp of the current cycle, before shaping/phase offset
    double cycle = 0.0;   // whole cycles counted from the timeline start, continuous across
                          // clips and repeats; increments exactly when phase wraps
};

namespace ofxOceanodeTimelineLfo {
    // Normalized (0..1, as stored in curve points / lfoValue) <-> real value
    // for an LFO lane. The frequency lane is logarithmic: every halving of the
    // cycle length gets the same vertical space; other lanes are linear.
    float laneValueFromNormalized(const ofxOceanodeTimelineLane& lane, float normalized);
    float laneNormalizedFromValue(const ofxOceanodeTimelineLane& lane, float value);
    // Musical reference values (cycle length in beats) for the frequency lane:
    // grid lines in the editor and snap targets. mode: 0 straight (powers of
    // two), 1 triplet (x 2/3), 2 dotted (x 3/2), within the frequency range.
    const std::vector<float>& frequencyGridValues(int mode = 0);
    float snapFrequencyValue(float beats, int mode = 0);
    // Label for a grid value, e.g. 1/4, 2T (triplet), 1/2. (dotted)
    std::string frequencyGridLabel(float beats, int mode = 0);

    // Evaluates an LFO lane's complete result in normalized 0..1 space. The
    // shape is intentionally shared by playback and the editor's result view.
    float evaluate(const ofxOceanodeTimelineLane& lfoLane, double sourceBeat,
                   const ofxOceanodeTimelinePlayContext* context = nullptr);
    // Oscillator cycles accumulated from source beat 0 (integrated frequency).
    double cyclesAt(const ofxOceanodeTimelineLane& lfoLane, double sourceBeat,
                    const ofxOceanodeTimelinePlayContext* context = nullptr);
    // One control's real value (e.g. beats for frequency) at a source beat.
    float evaluateParameter(const ofxOceanodeTimelineLane& lfoLane,
                            const std::string& parameter,
                            double sourceBeat, float fallback,
                            const ofxOceanodeTimelinePlayContext* context = nullptr);
    // Whether a control sublane takes part: not muted, and soloed when one
    // of its siblings is.
    bool controlAudible(const ofxOceanodeTimelineLane& lfoLane, const ofxOceanodeTimelineLane& control);
    // Adds any control sublane the lane is missing (a new LFO lane, a lane
    // switched to LFO, a file from before a control existed), each at its
    // control's default over contentDurationBeats, in kLfoParameters order.
    void ensureControls(ofxOceanodeTimelineLane& lfoLane, double contentDurationBeats);
    // The first LFO lane of a clip, nullptr when it has none.
    const ofxOceanodeTimelineLane* firstLane(const ofxOceanodeTimelineClip& clip);
}

// A note group shows the parameters a piano roll drives (pitch, gate,
// velocity) as a single timeline row. The member bindings stay ordinary
// bindings of the track, kept adjacent in its binding order; every piano-roll
// lane that uses a member follows the group's roles.
struct ofxOceanodeTimelineNoteGroup {
    std::string id;
    std::string name;
    std::string pitchBindingId;
    std::string gateBindingId;
    std::string velocityBindingId;
    // A kit's Duration input (Drum Grid lanes only; piano lanes ignore it).
    std::string durationBindingId;
    // The Duration role was set (or cleared) by the user or adopted once from
    // the instrument. While false and empty, the timeline adopts the
    // instrument's Duration as soon as it offers one (groups saved before it
    // existed). Saved as "durationDecided".
    bool durationDecided = false;
    // A kit's Filter input, adopted / decided like the Duration ("filter",
    // "filterDecided").
    std::string filterBindingId;
    bool filterDecided = false;
    // A kit's Stutter input, the same way ("stutter", "stutterDecided").
    std::string stutterBindingId;
    bool stutterDecided = false;
    bool expanded = false;       // show the member rows under the group row
    float rowHeight = 48.0f;     // height of the group row in the timeline
    // Voice slots the piano roll writes to vector targets. 0 = the bound
    // instrument's own count (ofxOceanodeNodeModel::getTimelineInstrument), or
    // as many as the notes overlap when the targets are not an instrument.
    int voices = 0;
    std::vector<std::string> members() const {
        std::vector<std::string> ids;
        for(const auto* id : {&pitchBindingId, &gateBindingId, &velocityBindingId, &durationBindingId, &filterBindingId,
                              &stutterBindingId})
            if(!id->empty()) ids.push_back(*id);
        return ids;
    }
    bool contains(const std::string& bindingId) const {
        return !bindingId.empty() &&
            (pitchBindingId == bindingId || gateBindingId == bindingId || velocityBindingId == bindingId ||
             durationBindingId == bindingId || filterBindingId == bindingId || stutterBindingId == bindingId);
    }
};

// How a piano-roll lane's notes map onto voice slots. A note keeps its slot
// from start to end, so a held note never changes voice when another starts.
// A pure function of the lane's notes (and the voice count), so playback and
// the scheduler's lookahead allocate identically. Indexed like pianoNotes.
struct ofxOceanodeTimelinePianoVoicing {
    int width = 1;                        // slots notes play in
    int outputWidth = 1;                  // values written to a vector target (>= width:
                                          // the instrument's voices; the rest stay closed)
    bool kit = false;                     // slot = key - 36 (a drum kit's pads)
    bool instrument = false;              // plays an instrument node: its gate is a level (the velocity)
    std::vector<int> slot;                // -1: plays nowhere (a kit key out of range)
    std::vector<double> end;              // source beat it stops (earlier when its slot is stolen)
    std::vector<uint8_t> retrigger;       // its slot was still busy at its start: gate opens after a gap
    std::vector<uint8_t> wrapRetrigger;   // same, against the previous repeat of the clip
    std::vector<std::vector<size_t>> slotNotes; // per slot, its notes in start order
    bool chance = false;                  // a note may not sound (probability < 1): the
                                          // slots then depend on the repeat being played
};

// A marker of a Marker Track (ofxOceanodeTimelineTrack::isMarkerTrack): a
// moment of the timeline with a title, a description and the colour of the
// section it starts (up to the next marker). Not the ruler's markers
// (ofxOceanodeTimelineMarker, the global transport's). Its number, the one
// Go To Marker takes, is its place in time order (0 the earliest): not
// stored, it follows the markers as they move.
struct ofxOceanodeTimelineTrackMarker {
    int uid = 0;                 // stable within its track (edits find it by this)
    double beat = 0.0;           // timeline beats
    std::string title;           // short, drawn on the track
    std::string description;     // long text
    ofColor color = ofColor(210, 80, 80, 255); // every new marker's, until changed
};

// FX Track (ofxOceanodeTimelineFxTracks.inl): a parameter of one of an
// effect's nodes the track sets while a block plays that effect (`block`,
// ramping to `end` over the block when `ramp`) and everywhere else (`rest`):
// a repeater's Go, a filter sweep. Values in the parameter's own units.
struct ofxOceanodeTimelineFxValue {
    std::string node;        // the node's escaped name, in its track's fxCanvas
    std::string parameter;   // the parameter's escaped name
    float block = 1.0f;
    float end = 1.0f;
    bool ramp = false;
    float rest = 0.0f;
    // Not empty: each block draws one of these instead (evenly), say a
    // repeater's length; `block` and the ramp are then not used.
    std::vector<float> choices;
};
// One effect of an FX track: its node, fed by the track's return node and
// playing into a mixer strip of its own (found from the patch), and the
// values it plays its blocks with.
struct ofxOceanodeTimelineFxEffect {
    std::string id;          // stable within its track ("fx1"...)
    std::string name;
    std::string model;       // what it was made of: made again from this if its node is missing on load
    std::string node;        // its node's escaped name, in the track's fxCanvas
    ofColor color = ofColor(150, 120, 210, 255);
    std::vector<ofxOceanodeTimelineFxValue> values;
};

struct ofxOceanodeTimelineTrack {
    std::string id;
    std::string name;
    ofColor color = ofColor(65, 165, 245, 255);
    bool collapsed = false;
    // The height of its row under an unfolded macro track, dragged from that
    // row's bottom edge (0: the default one).
    float unfoldedRowHeight = 0.0f;
    // The height of its own row in the Clips view, dragged from that row's
    // bottom edge (0: the view's default, ofxOceanodeTimelineViewState::trackHeight).
    // A Wave track uses waveTrackHeight instead. A folder uses this one for
    // its row, in either view (0: its compact height).
    float trackHeight = 0.0f;
    bool muted = false;
    bool solo = false;
    std::vector<ofxOceanodeTimelineParameterBinding> bindings;
    // The clips of the timeline's current pattern (ofxOceanodeTimelineSequence::pattern):
    // everything that edits, draws or plays clips sees only these.
    std::vector<ofxOceanodeTimelineClip> clips;
    // The other patterns' clips, by pattern (0-based), kept aside until the
    // timeline switches to them (switchPattern swaps them with clips). No
    // entry for an empty pattern, nor for the current one.
    std::map<int, std::vector<ofxOceanodeTimelineClip>> patternClips;
    std::vector<ofxOceanodeTimelineNoteGroup> noteGroups;
    // A Wave Track is created via ofxOceanodeTimelineManager::createWaveTrack
    // and never gets any bindings -- it isn't automation for a parameter at
    // all, just audio clips (each carrying its own file) arranged on the
    // timeline. Kept as a plain flag on an ordinary track, rather than a
    // parallel data structure, so it still gets every other track feature
    // (color, collapse, clip grouping, JSON persistence) for free; the
    // controller uses this flag to render it as a single always-visible row
    // (there's nothing to expand into per-binding rows) and to skip the
    // usual parameter-picking step when creating a clip on it.
    bool isWaveTrack = false;
    // A Global Track (createGlobalTrack) has no bindings either: its clips
    // hold keyframes of the whole patch (ofxOceanodeTimelineGlobalKeyframe)
    // and playback interpolates every parameter that differs between them.
    // A parameter another track automates, or one with an incoming
    // connection, is left alone.
    bool isGlobalTrack = false;
    // Height of the single Wave Track row in the timeline. Not persisted:
    // editor layout (lane heights, collapsed lanes, zoom, snap) is session
    // state everywhere else in the timeline, and this was the one exception.
    float waveTrackHeight = 96.0f;
    // Track-wide volume controls. The automation points live in global
    // timeline-beat space and affect every clip on this Wave Track.
    float waveVolume = 1.0f;
    bool waveVolumeAutomationEnabled = true;
    // Draws the clips' waveforms through the track's volume curve too (their
    // gain and fades always show).
    bool waveVolumeShapesWaveform = false;
    // Sigmoid: each segment bends by its tension (a straight line when
    // neutral, which is what "Linear" in older files becomes).
    std::string waveVolumeInterpolation = "Sigmoid";
    std::vector<ofxOceanodeTimelineCurvePoint> waveVolumePoints;
    std::vector<ofxOceanodeTimelineCurveTension> waveVolumeTensions;
    // Wave tracks: a filter over every clip of the track (played by the audio
    // backend: ofxOceanodeTimelineWaveAudioProvider::setWaveClipFilter).
    // Type: 0 off, 1 low-pass, 2 high-pass, 3 band-pass. Cutoff and resonance
    // are 0..1 (cutoff 20 Hz..20 kHz, exponential: see
    // ofxOceanodeTimelineWaveFilter). Each has an optional curve in timeline
    // beats, like the volume's, that replaces the fixed value while enabled.
    int waveFilterType = 0;
    float waveFilterCutoff = 1.0f;
    float waveFilterResonance = 0.0f;
    bool waveFilterCutoffAutomation = false;
    bool waveFilterResonanceAutomation = false;
    std::vector<ofxOceanodeTimelineCurvePoint> waveFilterCutoffPoints, waveFilterResonancePoints;
    std::vector<ofxOceanodeTimelineCurveTension> waveFilterCutoffTensions, waveFilterResonanceTensions;
    // Latency correction, milliseconds: shifts when this track's scheduled
    // events reach their backend (positive later, negative earlier). Only
    // sample-accurate targets move; frame-rate parameters cannot be shifted.
    float latencyOffsetMs = 0.0f;
    // Folders: a folder is a track with no bindings or clips that holds the
    // tracks whose parentId is its id (folders nest). Its mute, solo and
    // latency apply to everything inside it. The sequence keeps each folder
    // followed by its contents (see ofxOceanodeTimelineSequence::normalizeFolders).
    bool isFolder = false;
    std::string parentId; // empty: at the top level
    // Macro track: its clips play the timeline of this macro (the canvas id
    // of the macro's container, relative to the sequence's own container:
    // absolute on the main timeline). Empty: an ordinary track. A macro
    // track has no bindings, and its clips no lanes.
    // "." is the sequence's own canvas (another timeline of it). Which of
    // that canvas's timelines it plays: macroTimeline ("" its default one).
    std::string macroCanvas;
    std::string macroTimeline;
    bool isMacroTrack() const { return !macroCanvas.empty(); }
    // Gating: the macro is switched on (its Active) only around this track's
    // clips: preRollMs before one starts (at least the macro's earliest
    // negative latency) until tailMs after it ends, so its nodes start up
    // before the first events and its gates and releases finish after the
    // rest values went out.
    bool macroGate = false;
    // Unfolded: the editor shows the macro's tracks as rows under this one,
    // with its clips where this track's clips play them, editable in place.
    bool macroUnfolded = false;
    // Unfolded, each timeline its clips play (the one placed, then those of
    // the same macro they carry) has a row of its own with its tracks under
    // it: the ids of the timelines whose tracks are folded away again.
    std::vector<std::string> macroFoldedTimelines;
    float macroPreRollMs = 100.0f;
    float macroTailMs = 500.0f;
    // Macro Morphing Track (createMorphTrack): the MacroMixer node laid out
    // in time. Each clip plays one source of the track's engine
    // (ofxOceanodeTimelineClip::morphSource) and the overlap of two
    // neighbouring clips is the transition between them. Not a macro track
    // (macroCanvas stays empty); no bindings, and its clips no lanes. A
    // timeline has at most one. It unfolds with macroUnfolded and
    // macroFoldedTimelines, as a macro track does.
    bool isMorphTrack = false;
    // Its engine's state (routers, sources, kept-out nodes, default
    // policies) as the engine saves it. Opaque here.
    ofJson morphState;
    // Changes whenever morphState does, so a signature hashes the stamp
    // instead of the state (see setMorphState). Not saved.
    uint64_t morphStateStamp = 0;
    // How long before a clip starts its source is loaded (0: when the
    // playhead reaches it, which can stall that frame). Loaded ahead, the
    // source runs silent until its clip starts.
    float morphPreloadSeconds = 0.0f;
    // Unfolded, the sources that are not playing at the playhead are rows
    // under an "Other tracks" folder row: folded away, all of them at once.
    bool morphOthersFolded = false;
    // Marker Track (createMarkerTrack): no bindings and no clips, only
    // markers in timeline beats, kept sorted by beat (a marker's index is
    // its number). A timeline has at most one; a Timeline node pointing at
    // it publishes Go To Marker.
    bool isMarkerTrack = false;
    std::vector<ofxOceanodeTimelineTrackMarker> trackMarkers;
    // Mute Track (createMuteTrack, ofxOceanodeTimelineMuteTracks.inl): its
    // clips hold one Toggle lane (a one-row Multi Gate); while a block is on,
    // the mixer strips of the tracks it targets are silenced, gliding
    // muteGlideMs each way, the glide ending on the block's edges. Targets,
    // by track id: muteAll, every channel track except those listed in
    // muteTracks (and the returns, groups or master listed there); otherwise
    // only those listed. A folder listed counts for the channel tracks in
    // it. Saved without bindings: an engine's played copy gets one per
    // target strip's mute gate (the audio-graph provider's stripMuteGate),
    // so strips found again after a move or a new track follow the rule.
    // Several may exist; on one strip they add up as OR (Max).
    bool isMuteTrack = false;
    bool muteAll = true;
    std::vector<std::string> muteTracks;
    float muteGlideMs = 10.0f;
    // FX Track (createFxTrack, ofxOceanodeTimelineFxTracks.inl): effects
    // played on chosen tracks in blocks. Its targets (fxAll / fxTracks, as a
    // Mute Track's, channel tracks and group folders) play through the
    // mixer's FX output fxSlot into its return node fxReturn (in canvas
    // fxCanvas), which feeds a dry strip and each effect's strip. Its clips
    // hold one Toggle lane: each block plays one effect, drawn by the clip's
    // fxChance / fxWeights (fxSeed 0: fresh draws every pass; above 0: the
    // same draws every time), crossfading over fxGlideMs, the fade ending on
    // the block's edges. Saved without bindings: an engine's played copy gets
    // the strips' gates and the effects' values (bindFxTracks). Several may
    // exist, each with its own FX output.
    bool isFxTrack = false;
    bool fxAll = true;
    std::vector<std::string> fxTracks;
    float fxGlideMs = 10.0f;
    int fxSeed = 0;
    int fxSlot = -1;
    std::string fxCanvas, fxReturn;
    std::vector<ofxOceanodeTimelineFxEffect> fxEffects;
    // Only in an engine's played copy (never saved): 1 the track of the
    // strips' gates, 2 the track of the effects' values.
    int fxRole = 0;
    // Channel track (ofxOceanodeTimelineAudioGraph.h): the instrument node
    // this track was made with, by its escaped name, and the canvas id of the
    // container it lives in (absolute, as canvasIdOf gives it). Its effects
    // and its mixer strip are read from the patch, never stored. Empty: an
    // ordinary track. Its note group plays the node like any instrument track.
    std::string channelSource;
    std::string channelCanvas;
    bool isChannelTrack() const { return !channelSource.empty(); }
    // The track's Relations: what every Piano Roll lane of its clips takes
    // when it has none of its own (ofxOceanodeTimelineLane::relationTrackId,
    // same fields, same meaning). One per other track, any number: what each
    // leaves of a note's chance is multiplied (a drum that avoids both a
    // choir and a flute plays only where neither sounds). Set from the
    // track's menu; empty: none.
    struct Relation {
        std::string trackId;
        // 0 Avoid, 1 Follow, 2 Answer: plays where the other track has just
        // stopped (it sounded `after` beats before, and does not now).
        int mode = 0;
        double after = 2.0;
        float amount = 1.0f;
        float low = 0.0f, high = 1.0f;
        // What it reads of the other track: 0 its notes' level (as their
        // level shape moves it), 1 whether one of its clips is playing there
        // (a whole phrase, rests included: 1 or 0), 2 the velocity of the note
        // held there, whatever its level shape does meanwhile (a note whose
        // swell stays down is not there).
        int reads = 0;
        // What it holds back: 0 each note (its chance), 1 the whole clip
        // (read once, where the clip starts: the phrase plays or does not),
        // 2 the swell (the chance of the lane's level shape: the note sounds,
        // at its low level).
        int acts = 0;
    };
    std::vector<Relation> relations;
    // The track's phrases: what "the whole phrase" is for its chances.
    // phraseMax 0: a phrase is a clip. Above 0: the timeline is cut, from
    // its start, into phrases of phraseMin..phraseMax beats (whole beats;
    // each drawn in that range, again in every pass unless phraseSeed is
    // above 0), whatever the clips are. phraseChance: the chance a phrase
    // plays at all (its notes; the track's Clip Chance control scales it
    // where phrases have a length of their own). A Relation on "the whole
    // clip" is read where the phrase starts, and another track reading this
    // one's "whole clips" reads its phrases.
    double phraseMin = 0.0, phraseMax = 0.0;
    float phraseChance = 1.0f;
    int phraseSeed = 0;
    bool ownPhrases() const { return phraseMax > 0.0; }
    bool gatesPhrases() const {
        if(ownPhrases() || phraseChance < 1.0f) return true;
        // (A Wave track's clips are its phrases: every Relation of it is on the whole clip.)
        for(const auto& relation : relations) if(relation.acts == 1 || isWaveTrack) return true;
        return false;
    }
    const Relation* relationWith(const std::string& trackId) const {
        for(const auto& relation : relations) if(relation.trackId == trackId) return &relation;
        return nullptr;
    }
    // A strip of the Song's mixer shown as a track (docs/daw-channels-plan.md,
    // phase 3): "return" (an aux return: a shared reverb), "group" (on a
    // folder: its channel tracks play into a bus) or "master". mixerIndex:
    // the return's or bus's index. The mixer by its canvas and node name.
    // Saved only when set; copies are plain tracks (or folders).
    std::string mixerRole;
    int mixerIndex = -1;
    std::string mixerCanvas, mixerNode;
    bool isMixerTrack() const { return !mixerRole.empty(); }
    // Its Track graph's pads, by node (escaped name): folded to their title,
    // and the controls a pad shows when chosen (empty: all of them). Saved
    // only when set.
    std::vector<std::string> foldedPads;
    std::map<std::string, std::vector<std::string>> padControls;
};
// Two neighbouring clips of a Macro Morphing Track that overlap: the
// transition from the earlier one into the later one, over these beats.
struct ofxOceanodeTimelineMorphOverlap {
    std::string earlierClipId;
    std::string laterClipId;
    double fromBeat = 0.0;  // the later clip's start
    double toBeat = 0.0;    // the earlier clip's end
};
// A source of a Macro Morphing Track that is not playing at the playhead:
// its timelines as they are kept (read from its folder, with the edits made
// since), to show, not to edit: they belong to no canvas until it plays.
class ofxOceanodeTimelineSequence;
struct ofxOceanodeTimelineMorphIdleSource {
    std::string id, name;
    std::vector<const ofxOceanodeTimelineSequence*> timelines;
};
// Something a Macro Morphing Track's clip has to say about its source or
// the transition into it, as the MacroMixer's Details do: severe (red: the
// source fails, or the whole graph falls back) or not (orange).
struct ofxOceanodeTimelineMorphWarning {
    bool severe = false;
    std::string text;
};
// What a Macro Morphing Track holds at a beat: no clip (a gap: both ids
// empty), one clip (the origin alone), or two in transition, with how far
// through their overlap the beat is (0 at its start, towards 1 at its end:
// linear, before the transition's Bi Pow).
struct ofxOceanodeTimelineMorphScene {
    std::string originClipId;
    std::string targetClipId;
    float position = 0.0f;
};
constexpr float kMaxMacroGateMs = 5000.0f;
constexpr float kMaxTrackLatencyOffsetMs = 250.0f;

// A lightweight cross-track grouping: it holds no automation data of its
// own, just references to existing clips by (trackId, clipId). Each member
// clip still belongs to its own track and serializes exactly as before --
// the group is purely coordination metadata layered on top, so the
// controller can fan a move/stretch drag on any one member out to the rest.
// (This is "option A" from the multi-lane clip design notes: a first-class
// track-independent clip would be the "real" version of a combined clip,
// but is a much bigger restructure than what grouping already-existing
// clips needs.)
// A named position on the timeline (a cue): shown on the ruler, jumped to
// by clicking it.
struct ofxOceanodeTimelineMarker {
    std::string id;
    std::string name;
    double beat = 0.0;
};

struct ofxOceanodeTimelineClipGroup {
    std::string id;
    // (trackId, clipId) pairs, in the order they were grouped -- not
    // necessarily timeline order.
    std::vector<std::pair<std::string, std::string>> members;
};

constexpr float kMinTrackHeight = 40.0f;
constexpr float kMaxTrackHeight = 240.0f;

// Editor viewport state belongs to the preset just like the timeline data:
// switching presets should restore both the horizontal scale and the place
// the user was looking at. Keeping it on the manager also means savePreset()
// always sees the latest values even though the editor is owned by a separate
// controller.
struct ofxOceanodeTimelineViewState {
    float pixelsPerSecond = 140.0f;
    float scrollX = 0.0f;
    // Pinned left column width (track pads / lane properties), in pixels.
    float labelWidth = 280.0f;
    // Default height of a track row in the Clips view: a track whose bottom
    // edge was dragged has its own (ofxOceanodeTimelineTrack::trackHeight),
    // and so does every Wave track.
    float trackHeight = kMinTrackHeight;
    // The Harmony row unfolded: its knobs and a keyboard under each chord
    // (a view: kept with the zoom, not in a timeline's undo).
    bool harmonyUnfolded = false;
};

// Optional, addon-agnostic hook that lets a project which also includes
// ofxOceanodeSuperCollider drive REAL audio playback for Wave tracks,
// without ofxOceanodeTimeline itself ever depending on SuperCollider types
// -- this header and its .cpp include nothing SC-specific, and never will.
// The conditional-compilation boundary the user asked for (Wave audio only
// available when ofxOceanodeSuperCollider is in the project) lives entirely
// on the implementer's side: a small bridge class inside
// ofxOceanodeSuperCollider, gated by its own build flag, implements this
// interface and registers itself via addWaveAudioProvider below. With no
// provider registered, wave clips are visual-only -- the waveform displays
// and the clip can be positioned/stretched like any other clip, but
// nothing actually plays.
// A Wave track's filter (ofxOceanodeTimelineTrack::waveFilter*).
namespace ofxOceanodeTimelineWaveFilter {
    inline const char* typeName(int type) {
        return type == 1 ? "Low-pass" : type == 2 ? "High-pass" : type == 3 ? "Band-pass" : "Off";
    }
    // 0..1 -> 20 Hz..20 kHz, three decades.
    inline float cutoffHz(float normalized) {
        return 20.0f * std::pow(1000.0f, std::max(0.0f, std::min(1.0f, normalized)));
    }
    // The cutoff (0..1) and resonance (0..1) a track's filter has at a beat.
    inline float cutoffAt(const ofxOceanodeTimelineTrack& track, double beat) {
        if(!track.waveFilterCutoffAutomation || track.waveFilterCutoffPoints.empty()) return track.waveFilterCutoff;
        return std::max(0.0f, std::min(1.0f, ofxOceanodeTimelineCurve::valueAtBeat(
            track.waveFilterCutoffPoints, track.waveFilterCutoffTensions, "Sigmoid", beat, track.waveFilterCutoff)));
    }
    inline float resonanceAt(const ofxOceanodeTimelineTrack& track, double beat) {
        if(!track.waveFilterResonanceAutomation || track.waveFilterResonancePoints.empty()) return track.waveFilterResonance;
        return std::max(0.0f, std::min(1.0f, ofxOceanodeTimelineCurve::valueAtBeat(
            track.waveFilterResonancePoints, track.waveFilterResonanceTensions, "Sigmoid", beat, track.waveFilterResonance)));
    }
}

class ofxOceanodeTimelineWaveAudioProvider {
public:
    virtual ~ofxOceanodeTimelineWaveAudioProvider() = default;
    // Called before each updateWaveClip: the filter of the clip's track now
    // (type 0 off, 1 low-pass, 2 high-pass, 3 band-pass; resonance 0..1). A
    // backend without a filter ignores it.
    virtual void setWaveClipFilter(const std::string& trackId, const std::string& clipId,
                                   int type, float cutoffHz, float resonance) {}
    // Called before each updateWaveClip: whether that clip keeps its pitch
    // when it plays at another speed than its file's (see
    // ofxOceanodeTimelineClip::waveTimestretch). A backend that cannot
    // ignores it and plays the clip at tape speed.
    virtual void setWaveClipTimestretch(const std::string& trackId, const std::string& clipId, bool timestretch) {}
    // Called before each updateWaveClip: how a looping clip plays its slice.
    // playedSourceBeats is the source beats the whole clip plays, every
    // repeat counted (0: the slice once, as a clip that does not repeat);
    // loopOffsetBeats is where in the slice the first pass starts. For such
    // a clip updateWaveClip's clipContentStartBeat runs on through the
    // repeats, from 0 to playedSourceBeats: the slice position is
    // (loopOffsetBeats + clipContentStartBeat) modulo contentDurationBeats.
    // A backend that ignores this plays the slice once.
    virtual void setWaveClipRepeat(const std::string& trackId, const std::string& clipId,
                                   double playedSourceBeats, double loopOffsetBeats) {}
    // Called once per frame for every clip on every Wave track. inactive is
    // sent too, which lets a backend stop voices as the playhead leaves a
    // clip without needing a separate begin/end-frame callback.
    virtual void updateWaveClip(const std::string& trackId, const std::string& clipId,
                                const std::string& filePath, float gain, float trackVolume,
                                int numChannels, double clipContentStartBeat, double contentDurationBeats,
                                double sourceStartBeat, double sourceFileDurationBeats,
                                float playbackRate, bool reverse, float bpm, bool isPlaying, bool active,
                                bool forceTransportSync) = 0;
    virtual void releaseWaveClip(const std::string& trackId, const std::string& clipId) = 0;
    // A parameter of the node that plays a track (trackId as updateWaveClip
    // gets it), for "Show source in canvas"; nullptr when none plays it.
    virtual ofxOceanodeAbstractParameter* waveTrackCanvasParameter(const std::string& trackId) { return nullptr; }
};

// Every registered backend as one: the timeline reports each Wave clip to all
// of them, so several nodes can each play a track of their own (a backend
// that does not play a track keeps its voices silent). Not owning.
class ofxOceanodeTimelineWaveAudioFanout : public ofxOceanodeTimelineWaveAudioProvider {
public:
    void add(ofxOceanodeTimelineWaveAudioProvider* provider) {
        if(provider == nullptr || provider == this) return;
        if(std::find(providers.begin(), providers.end(), provider) == providers.end()) providers.push_back(provider);
    }
    void remove(ofxOceanodeTimelineWaveAudioProvider* provider) {
        providers.erase(std::remove(providers.begin(), providers.end(), provider), providers.end());
    }
    bool empty() const { return providers.empty(); }

    void setWaveClipFilter(const std::string& trackId, const std::string& clipId,
                           int type, float cutoffHz, float resonance) override {
        for(auto* provider : providers) provider->setWaveClipFilter(trackId, clipId, type, cutoffHz, resonance);
    }
    void setWaveClipTimestretch(const std::string& trackId, const std::string& clipId, bool timestretch) override {
        for(auto* provider : providers) provider->setWaveClipTimestretch(trackId, clipId, timestretch);
    }
    void setWaveClipRepeat(const std::string& trackId, const std::string& clipId,
                           double playedSourceBeats, double loopOffsetBeats) override {
        for(auto* provider : providers) provider->setWaveClipRepeat(trackId, clipId, playedSourceBeats, loopOffsetBeats);
    }
    void updateWaveClip(const std::string& trackId, const std::string& clipId,
                        const std::string& filePath, float gain, float trackVolume,
                        int numChannels, double clipContentStartBeat, double contentDurationBeats,
                        double sourceStartBeat, double sourceFileDurationBeats,
                        float playbackRate, bool reverse, float bpm, bool isPlaying, bool active,
                        bool forceTransportSync) override {
        for(auto* provider : providers)
            provider->updateWaveClip(trackId, clipId, filePath, gain, trackVolume, numChannels, clipContentStartBeat,
                                     contentDurationBeats, sourceStartBeat, sourceFileDurationBeats, playbackRate,
                                     reverse, bpm, isPlaying, active, forceTransportSync);
    }
    void releaseWaveClip(const std::string& trackId, const std::string& clipId) override {
        for(auto* provider : providers) provider->releaseWaveClip(trackId, clipId);
    }
    // The first backend that plays the track.
    ofxOceanodeAbstractParameter* waveTrackCanvasParameter(const std::string& trackId) override {
        for(auto* provider : providers)
            if(auto* parameter = provider->waveTrackCanvasParameter(trackId)) return parameter;
        return nullptr;
    }

private:
    std::vector<ofxOceanodeTimelineWaveAudioProvider*> providers;
};

// A note tool another addon gives the piano roll (ofxOceanodeSuperCollider's
// arpeggiator, built on its ArpeggiatorBox engine): the roll's properties get
// a tab that draws it. Like the wave audio provider above, the timeline knows
// nothing about the tool: it lends the tab the lane and its selection, the
// tool writes ordinary notes and keeps what it needs in the lane's
// pianoToolState. With none registered the piano roll has no such tab.
struct ofxOceanodeTimelineHarmony;
struct ofxOceanodeTimelinePianoToolContext {
    ofxOceanodeTimelineLane& lane;      // the piano roll the tab works on
    std::set<int>& selection;           // its selected notes (indices into lane.pianoNotes);
                                        // the tool leaves the notes it wrote selected
    double contentBeats;                // the length of the clip's content (the notes' beats)
    // Set by the tool: the key of one of its curves (pianoToolCurves) for the
    // roll to show and edit over its PROB strip now.
    std::string showCurve = {};
    // The timeline's harmony track (none: nullptr), and where a beat of the
    // notes falls on the timeline: a tool may take its chords from it.
    const ofxOceanodeTimelineHarmony* harmony = nullptr;
    std::function<double(double)> toTimeline = {};
    // A note handle's name (the parameter it sets) by its binding id, for a
    // tab that lists the lane's handles. Unset where nothing draws.
    std::function<std::string(const std::string&)> handleName = {};
};
struct ofxOceanodeTimelinePianoTool {
    std::string name;                   // its name, its key in pianoToolState ("Arpeggiator")
    std::string tab;                    // the tab's label ("Arp")
    std::string description;            // what it does, a line or two
    std::function<void(ofxOceanodeTimelinePianoToolContext&)> draw;   // the tab's contents (ImGui)
    // Each time the roll draws a lane, tab shown or not: the tool keeps the
    // lane's notes in step with what it derives them from (the arpeggio of
    // the source notes and curves). Must cost nothing when nothing changed.
    std::function<void(ofxOceanodeTimelinePianoToolContext&)> refresh;
    // Optional: whether refresh would write now (read only, cheap). The
    // timeline asks this every frame before copying a lane to refresh it.
    std::function<bool(ofxOceanodeTimelinePianoToolContext&)> stale;
    // Optional: choices the tool rolls again in every repeat of the clip (the
    // Arp's "each loop" boxes). rerolls: whether the lane has any (cheap: asked
    // as playback is laid out). repeatNotes: the lane's notes for one repeat
    // (salt: that repeat and pass, never 0); false when they play as written.
    // As many as the lane has, in its order: each takes its pitch, start,
    // length and velocity from the tool and the rest from the written note
    // at its place. Another number (hits drawn again): the tool's notes play
    // whole, each with its own chance. May run off the UI thread,
    // on the playing engine's copy of the lane: it reads the lane only.
    std::function<bool(const ofxOceanodeTimelineLane&)> rerolls;
    std::function<bool(const ofxOceanodeTimelineLane&, uint64_t salt, std::vector<ofxOceanodeTimelinePianoNote>&)> repeatNotes;
    // A tool whose repeatNotes are always this repeat's notes whole (their
    // handle values and slides are part of what it draws), even when they
    // are as many as the written ones.
    bool repeatWhole = false;
    // A generator of random notes: drawn in the lane's Random tab, above the
    // random deviation, instead of the tools' tab.
    bool inRandomTab = false;
};
inline std::vector<ofxOceanodeTimelinePianoTool>& ofxOceanodeTimelinePianoTools() {
    static std::vector<ofxOceanodeTimelinePianoTool> tools;
    return tools;
}
// Whether a tool rolls some of the lane's notes again in each repeat.
inline bool ofxOceanodeTimelinePianoToolRerolls(const ofxOceanodeTimelineLane& lane) {
    if(lane.pianoToolState.is_null()) return false;
    for(const auto& tool : ofxOceanodeTimelinePianoTools())
        if(tool.rerolls && tool.rerolls(lane)) return true;
    return false;
}
// The lane's notes as a tool rolls them for one repeat: pitch, start, length
// and velocity from the tool, everything else (chance, mutation, handles...)
// from the written note at the same place. False: they play as written.
inline bool ofxOceanodeTimelinePianoToolRepeatNotes(const ofxOceanodeTimelineLane& lane, uint64_t salt,
                                                     std::vector<ofxOceanodeTimelinePianoNote>& out) {
    if(lane.pianoToolState.is_null()) return false;
    for(const auto& tool : ofxOceanodeTimelinePianoTools()) {
        if(!tool.repeatNotes) continue;
        std::vector<ofxOceanodeTimelinePianoNote> rolled;
        if(!tool.repeatNotes(lane, salt == 0 ? 1 : salt, rolled)) continue;
        // Another number of notes (a generator drawing its hits again): this
        // repeat's notes are the tool's own, whole.
        if(tool.repeatWhole || rolled.size() != lane.pianoNotes.size()) { out = std::move(rolled); return true; }
        out = lane.pianoNotes;
        for(size_t n = 0; n < out.size(); ++n) {
            out[n].pitch = rolled[n].pitch;
            out[n].startBeat = rolled[n].startBeat;
            out[n].durationBeats = rolled[n].durationBeats;
            out[n].velocity = rolled[n].velocity;
        }
        return true;
    }
    return false;
}
// (Registering a name again replaces that tool.)
inline void ofxOceanodeTimelineRegisterPianoTool(ofxOceanodeTimelinePianoTool tool) {
    auto& tools = ofxOceanodeTimelinePianoTools();
    for(auto& existing : tools) if(existing.name == tool.name) { existing = std::move(tool); return; }
    tools.push_back(std::move(tool));
}

// A generator another addon gives the Drum Grid (ofxOceanodeSuperCollider's
// MetroBox, on the MetroBox engine): the grid's properties get a tab that
// draws it, as the piano roll's tools get theirs. The timeline knows nothing
// about it: the tool writes ordinary hits into the lane's rows and keeps
// what it needs in the lane's pianoToolState (the lane's tool state, whatever
// its type), under its name.
struct ofxOceanodeTimelineDrumToolContext {
    ofxOceanodeTimelineLane& lane;      // the Drum Grid the tab works on
    int row;                            // the row in focus (-1: none)
    double contentBeats;                // the length of the clip's content
};
struct ofxOceanodeTimelineDrumTool {
    std::string name;                   // its name, its key in the lane's tool state ("MetroBox")
    std::string tab;                    // the tab's label ("Metro")
    std::string description;
    std::function<void(ofxOceanodeTimelineDrumToolContext&)> draw;   // the tab's contents (ImGui)
    // Each time the grid draws a lane (and once a frame for every lane a tool
    // is on): the tool keeps the rows in step with its settings and the
    // clip's length. Must cost nothing when nothing changed.
    std::function<void(ofxOceanodeTimelineDrumToolContext&)> refresh;
    // Optional: whether refresh would write now (read only, cheap).
    std::function<bool(ofxOceanodeTimelineDrumToolContext&)> stale;
    // Optional: the rows of one repeat of the clip, when the pattern goes on
    // changing from repeat to repeat (the grid shows the first). nullptr:
    // the rows play as written. What it returns stays valid until the next
    // call on the same thread. epoch: the clip start (a pass of the loop).
    // May run off the UI thread, on the playing engine's copy of the lane.
    std::function<const std::vector<ofxOceanodeTimelineDrumRow>*(const ofxOceanodeTimelineLane&, int64_t repeat, uint64_t epoch,
                                                                 double contentBeats)> repeatRows;
};
inline std::vector<ofxOceanodeTimelineDrumTool>& ofxOceanodeTimelineDrumTools() {
    static std::vector<ofxOceanodeTimelineDrumTool> tools;
    return tools;
}
inline void ofxOceanodeTimelineRegisterDrumTool(ofxOceanodeTimelineDrumTool tool) {
    auto& tools = ofxOceanodeTimelineDrumTools();
    for(auto& existing : tools) if(existing.name == tool.name) { existing = std::move(tool); return; }
    tools.push_back(std::move(tool));
}
// A Drum Grid's rows as they play in one repeat: a tool's, or the written ones.
inline const std::vector<ofxOceanodeTimelineDrumRow>& ofxOceanodeTimelineDrumRowsPlayed(const ofxOceanodeTimelineLane& lane, int64_t repeat,
                                                                                         uint64_t epoch, double contentBeats) {
    if(lane.pianoToolState.is_object())
        for(const auto& tool : ofxOceanodeTimelineDrumTools())
            if(tool.repeatRows)
                if(const auto* rows = tool.repeatRows(lane, repeat, epoch, contentBeats)) return *rows;
    return lane.drumRows;
}

// Finds parameters by timeline path relative to the container a sequence
// lives in: the root for the main timeline (absolute paths, as saved in
// every file), a macro's container for that macro's sequence -- so one
// shared sequence reaches each copy's own parameters.
// A macro timeline's target outside its macro: a parameter of a canvas above
// it. Its path starts with one "../" for each canvas up, then goes on as that
// canvas's own timelines would keep it ("../../Node/Param"). Such a target is
// never saved with the macro: the canvas the parameter lives in keeps it,
// under the Macro node the way down starts from (see outsideTargetsJson).
namespace ofxOceanodeTimelineOutside {
    // How many canvases up the path starts (0: a target inside the macro).
    size_t levels(const std::string& path);
    inline bool isOutside(const std::string& path) { return path.compare(0, 3, "../") == 0; }
    // A path from the root as a timeline of `canvas` keeps it: inside the
    // canvas the usual way, anywhere else with its "../".
    std::string relativePath(const std::string& canvas, const std::string& absolutePath);
    // And back: a path a timeline of `canvas` keeps, from the root.
    std::string absolutePath(const std::string& canvas, const std::string& path);
    // A canvas id's macros, from the root down (none for the root).
    std::vector<std::string> canvasLevels(const std::string& canvas);
    std::string joinLevels(const std::vector<std::string>& levels, size_t from, size_t to);
}

struct ofxOceanodeTimelineResolver {
    ofxOceanodeContainer* base = nullptr;
    // The patch's root: where a target outside base is looked up from.
    ofxOceanodeContainer* root = nullptr;
    ofxOceanodeAbstractParameter* find(const std::string& path) const;
    // Empty when the parameter is not inside base: what a sequence drives
    // inside the container it belongs to.
    std::string pathOf(ofxOceanodeAbstractParameter& parameter) const;
    // The "../" path of a parameter outside base (empty: inside it, or
    // base is the root).
    std::string outsidePathOf(ofxOceanodeAbstractParameter& parameter) const;
};

// Wander: the settings a tempo lane's points were last drawn with (the
// lane's "Wander..." popup; ofxOceanodeTimelineTempoWander.h draws them). A
// new tempo every `every` beats, anywhere from low to high; with dipChance
// a period ends down toward dipFloor instead (the piece slows right down
// and comes back over the next period). The points are ordinary ones: the
// written map is one for every pass (a tempo drawn while it plays: the
// lane's LFOs, below).
struct ofxOceanodeTimelineTempoWander {
    double every = 16.0;             // beats between points
    double length = 0.0;             // beats drawn, from 0 (0: the loop when it is on, else 64 periods)
    float low = 100.0f, high = 120.0f;
    float dipChance = 0.0f;          // 0..1, per period
    float dipFloor = 40.0f;
    int seed = 1;                    // above 0; "Another" takes the next
    bool drawn = false;              // the lane's points came from these settings (saved only then)
    bool operator==(const ofxOceanodeTimelineTempoWander& o) const {
        return every == o.every && length == o.length && low == o.low && high == o.high && dipChance == o.dipChance &&
               dipFloor == o.dipFloor && seed == o.seed && drawn == o.drawn;
    }
    bool operator!=(const ofxOceanodeTimelineTempoWander& o) const { return !(*this == o); }
};

// A tempo LFO: one voice of the live layer over a BPM lane (the lane's
// "LFOs" button; ofxOceanodeTimelineTempoLfo.h evaluates it). A cycle lasts
// `every` beats. It adds low..high BPM to the tempo over the cycle, or, with
// toward, pulls it to a tempo drawn between low and high each cycle, all the
// way at the shape's top. A cycle acts with `chance`. Seed 0: drawn again in
// every pass and every play.
struct ofxOceanodeTimelineTempoLfo {
    bool on = true;
    int shape = 4;           // Sine, Triangle, Ramp, Smooth ramp, Random smooth, Random steps
    double every = 16.0;
    float phase = 0.0f;      // 0..1 of a cycle
    bool toward = false;
    float low = -10.0f, high = 10.0f;
    float wait = 0.0f;       // this part of the cycle passes first, the shape takes the rest (not the random ones)
    float curve = 1.0f;      // the shape to this power (above 1: it waits, then moves at the end); not the random ones
    float chance = 1.0f;
    int seed = 0;
    bool operator==(const ofxOceanodeTimelineTempoLfo& o) const {
        return on == o.on && shape == o.shape && every == o.every && phase == o.phase && toward == o.toward && low == o.low && high == o.high &&
               wait == o.wait && curve == o.curve && chance == o.chance && seed == o.seed;
    }
};
// A BPM lane's LFOs, in order, and what the tempo is held between after them.
struct ofxOceanodeTimelineTempoLive {
    std::vector<ofxOceanodeTimelineTempoLfo> lfos;
    float minimum = 20.0f, maximum = 300.0f;
    bool operator==(const ofxOceanodeTimelineTempoLive& o) const { return lfos == o.lfos && minimum == o.minimum && maximum == o.maximum; }
    bool operator!=(const ofxOceanodeTimelineTempoLive& o) const { return !(*this == o); }
};

// How a timeline plays: its name, clock source (free, or linked to the
// global transport), tempo (a fixed BPM, a ratio of the clock's, or a BPM
// lane: used while it plays free), loop, meter and launch quantize. A
// timeline linked to the global transport takes its tempo lane and meter
// from the manager (they are the global ones); its loop is its own, like
// every timeline's: the global transport never loops, the timeline wraps
// that transport's position in its loop itself.
struct ofxOceanodeTimelinePlaySettings {
    std::string name;                // empty: named after its canvas
    // Free: its own transport and tempo. Off: linked to the global transport
    // (its position, play state and tempo; the loop stays the timeline's
    // own). Neither applies while the timeline is placed as clips in
    // another: it then depends on that one.
    bool free = false;
    float bpm = 120.0f;
    bool followClockTempo = false;   // tempo = the clock's x tempoRatio
    float tempoRatio = 1.0f;
    bool bpmAutomationEnabled = false;
    float bpmMinimum = 20.0f;
    float bpmMaximum = 300.0f;
    std::string bpmInterpolation = "Linear";
    std::vector<ofxOceanodeTimelineCurvePoint> bpmPoints;
    std::vector<ofxOceanodeTimelineCurveTension> bpmTensions;
    ofxOceanodeTimelineTempoWander bpmWander;   // how "Wander" last drew the lane's points (ofxOceanodeTimelineTempoWander.h)
    ofxOceanodeTimelineTempoLive bpmLive;       // the lane's LFOs (ofxOceanodeTimelineTempoLfo.h)
    bool loopEnabled = false;
    double loopStartBeat = 0.0;
    double loopEndBeat = 4.0;
    int timeSignatureNumerator = 4;
    int timeSignatureDenominator = 4;
    int quantize = 2;                // play/stop on: 0 now, 1 the next beat, 2 the next bar
    // Playing on its own: starts from its beginning once a preset (the
    // project's or its macro's) loads, and whenever its macro turns active;
    // waits while the macro (or one around it) is inactive, stops when it is.
    bool playOnLoad = false;
    // The colour its window's scope bar is tinted with; off: its kind's colour.
    bool customColor = false;
    ofColor color = ofColor(160, 100, 210);
    // A macro canvas's timeline: nodes inside the macro (Time Source Auto)
    // follow the clip playing it (beat, stretched tempo, restarting with each
    // clip) instead of the canvas around it. At most one timeline of a
    // canvas has it. Saved with the macro.
    bool nodesFollowClips = false;
    // Its BPM lane in the editor (view state, left out of the comparison).
    bool bpmLaneVisible = false;
    bool bpmLaneCollapsed = true;
    bool operator==(const ofxOceanodeTimelinePlaySettings& other) const;
    bool operator!=(const ofxOceanodeTimelinePlaySettings& other) const { return !(*this == other); }
};

// The arrangement of one timeline: its tracks (with their bindings, clips and
// lanes), clip groups and the counters new ids start from. Every timeline of
// every canvas is one; an engine plays a copy of one. Data and plain lookups
// only: parameters, playback, scheduling and undo stay with the manager.
// The harmony track's content (docs/harmony-track-design.md): keys and
// chords over the timeline's beats, sorted by beat. A key lasts until the
// next; a chord lasts its length. Plain data: the theory is
// ofxOceanodeHarmonyTheory.h (core), read through ofxOceanodeTimelineHarmony.h.
struct ofxOceanodeTimelineHarmonyKey {
    double beat = 0.0;
    int tonic = 0;          // pitch class
    int mode = 0;           // harmonybox::Mode (0 major ... 5 minor ...)
    // The scale its notes are read in, where it is not the mode's: steps
    // above the tonic, 0 first (chromatic, hirajoshi, any scale of the
    // list). Empty: the mode's (and under a chord, the key bent to it). The
    // mode still names the key and its chords' numerals.
    std::vector<int> scale;
};
// A step of a Markov region (docs/harmony-track-design.md, "Markov regions
// and Variation"): what it plays, written as the Harmony row reads text: a
// chord ("Dm7", absolute), a numeral in the key there ("ii7", "bVII"), or a
// scale ("C dorian", "ii:phrygian"), picked from the key's choices or typed
// ("User", read as ChordBox reads names), maybe with alternatives it plays
// instead by their weights; and how likely each step follows it
// (0..1 each, shared out; all 0: the next step). Transpose and inversion
// are Variation's, over every chord that plays.
// One chord or scale a step may play, and how likely (0..1, shared out
// among the step's pool).
struct ofxOceanodeTimelineHarmonyMarkovChoice {
    std::string text = "I";
    bool typed = false;             // written by hand ("User"), else picked from the key's choices
    float weight = 1.0f;
};
struct ofxOceanodeTimelineHarmonyMarkovState {
    std::string text = "I";         // its first chord or scale
    std::vector<float> weights;     // its jumps
    bool typed = false;             // the first written by hand ("User"), else picked from the key's choices
    float weight = 1.0f;            // the first's weight in the pool
    // More it may play instead (its colour): each time the step is drawn,
    // one of the first and these by their weights (all 0: the first).
    std::vector<ofxOceanodeTimelineHarmonyMarkovChoice> alternatives;
};
struct ofxOceanodeTimelineHarmonyMarkov {
    double step = 4.0;              // each step's length; the region starts on its first step
    std::vector<ofxOceanodeTimelineHarmonyMarkovState> states;
    // Drift: each loop pass, the chance a chord is drawn again; otherwise it
    // plays what it played the pass before (1: every pass anew; 0: a loop).
    float drift = 1.0f;
    // The step its last chord always is (-1: none).
    int landing = -1;
    // -1 smooth .. 1 bold: the jumps tilted toward chords sharing notes with
    // the one playing (smooth) or toward distant ones (bold); 0 as weighted.
    float boldness = 0.0f;
};
struct ofxOceanodeTimelineHarmonyChord {
    double beat = 0.0, length = 4.0;
    int root = 0;           // pitch class
    int bass = -1;          // slash bass pitch class, -1: the root
    std::vector<int> intervals{0, 4, 7};
    std::string quality;    // its symbol after the root ("m7", "maj9"...)
    // A scale instead of a chord (Dorian, whole-tone, a set of its own):
    // intervals are its steps above the root (0 first). What plays it as a
    // chord takes its 1-3-5(-7); what follows a scale takes all of it.
    bool scale = false;
    // A scale stack (stackSize above 0): a chord built on its root by stacking
    // scale steps of the key there, stackSize notes, each stackStep steps above
    // the last (4 by 3: the fourths chord; 5 by 2: the ninth chord in thirds).
    // Its intervals hold what that gave where it was written or drawn; what
    // counts a chord's tones counts these (no third or fifth is looked for).
    int stackSize = 0, stackStep = 0;
    bool isStack() const { return stackSize > 0 && !scale; }
    // A Markov region (one element) instead of a chord: its chords are drawn
    // from its states when it plays (theory::soundingAt); root and intervals
    // are unused. Moved, cut and written over as any region.
    std::vector<ofxOceanodeTimelineHarmonyMarkov> markov;
    // In a sounding copy: the region (its index) a drawn chord came from;
    // -1 written. Not saved.
    int drawnFrom = -1;
    bool isMarkov() const { return !markov.empty(); }
};
// Variation: random transpose, random inversion and a transposition
// sequencer over whatever chords play (written or drawn). Each counts in a
// unit: 0 chords (every N chords), 1 beats (every N beats), 2 loop passes.
struct ofxOceanodeTimelineHarmonyVariation {
    float transposeChance = 0.0f;   // 0..1, per period
    int transposeRange = 0, transposeQuantize = 1;
    bool transposeDiatonic = false; // steps along the key, else semitones (keys move too)
    int transposeUnit = 0;
    double transposeEvery = 1.0;
    // Which way it may go: 0 up or down, 1 up only, 2 down only. Accumulate:
    // each move adds to where the ones before it (in this pass) left the
    // harmony, instead of moving one period away from the written chords and
    // back. (Up a fifth with a chance, accumulated: the key wanders round the
    // circle of fifths.) It starts over with each loop pass.
    int transposeDirection = 0;
    bool transposeAccumulate = false;
    // Random mode: each period the key's mode is drawn from `modes`
    // (harmonybox::Mode numbers) on the same tonic, and the chords move with
    // it degree by degree (I stays I: C major's Em becomes C phrygian's Eb).
    // Empty: off.
    std::vector<int> modes;
    int modeUnit = 0;
    double modeEvery = 1.0;
    float inversionChance = 0.0f;
    int inversionRange = 0;
    int inversionUnit = 0;
    double inversionEvery = 1.0;
    // The sequencer: each period adds its next interval (cycling); the sum
    // wraps at modulo (0: never).
    std::vector<int> sequence;
    int sequenceUnit = 2;
    double sequenceEvery = 1.0;
    int sequenceModulo = 12;
    bool sequenceDiatonic = false;
    bool transposes() const { return transposeChance > 0.0f && transposeRange > 0 && transposeRange >= std::max(1, transposeQuantize); }
    bool inverts() const { return inversionChance > 0.0f && inversionRange > 0; }
    bool sequences() const { return std::any_of(sequence.begin(), sequence.end(), [](int v) { return v != 0; }); }
    bool remodes() const { return !modes.empty(); }
    bool on() const { return transposes() || inverts() || sequences() || remodes(); }
    bool defaults() const { return !on() && transposeChance == 0.0f && transposeRange == 0 && inversionChance == 0.0f &&
                                   inversionRange == 0 && sequence.empty() && transposeDirection == 0 && !transposeAccumulate; }
};
struct ofxOceanodeTimelineHarmony {
    bool shown = false;     // the timeline has its Harmony track (one at most)
    std::vector<ofxOceanodeTimelineHarmonyKey> keys;
    std::vector<ofxOceanodeTimelineHarmonyChord> chords;
    // Global Pitch nodes that follow it (their timeline parameter paths'
    // node part: "canvas::Node_1"), and how: 0 the key's scale, 1 the
    // chord's scale (the key bent to the chord), 2 the chord's tones.
    std::vector<std::string> followers;
    int follow = 1;
    // The instrument track a clicked chord is heard on (its id); empty: the
    // selected instrument track, else the first one.
    std::string auditionTrack;
    // Live: what it plays as, the chords staying as written (theory::sounding
    // applies them; everything that follows it reads that). In order: Shift
    // (degrees along the key, each tone: I becomes ii), Negative (mirrored
    // around the key's axis, as Global Pitch's), Transpose (semitones, keys
    // too), Inversion (which chord tone is the bass, chords with no slash).
    int transpose = 0, degreeShift = 0, inversion = 0;
    bool negative = false;
    // The chord-change glide: beats a change of chord or key takes to reach
    // the notes its Global Pitch followers hold (set as their Shift Glide, in
    // seconds at the timeline's tempo). < 0: off, they keep their own.
    float glide = -1.0f;
    // Variation and the seed of every draw (Markov regions, Variation):
    // 0 draws anew each loop pass (and on a seek); above 0 the same draws
    // every pass (a pass count still moves what counts in passes).
    ofxOceanodeTimelineHarmonyVariation variation;
    int seed = 0;
    bool transformed() const { return transpose != 0 || degreeShift != 0 || inversion != 0 || negative; }
    bool hasMarkov() const { return std::any_of(chords.begin(), chords.end(), [](const auto& c) { return c.isMarkov(); }); }
    // Drawn as it plays: what plays depends on the pass (theory::soundingAt).
    bool live() const { return variation.on() || hasMarkov(); }
    bool empty() const { return !shown && keys.empty() && chords.empty() && followers.empty() && !transformed() && glide < 0.0f &&
                                variation.defaults() && seed == 0; }
};

// Turns: who has the floor. A region lists tracks, each with a weight; at
// every step of the region the weights are a lottery, and the tracks that
// win its seats play while the other listed ones start no note (a track the
// region does not list is left alone; all weights 0: nobody is held back).
// A track's weights are a row, one per step, read round and round: rows of
// different lengths drift against each other (a row of one value is the same
// weight at every step). Hold: the floor is drawn again only at a step whose
// weights differ from the step before (constant weights: one draw for the
// whole region). Seed above 0: the same draws in every pass. Regions may
// overlap (independent groups).
struct ofxOceanodeTimelineTurn {
    std::string id;
    double startBeat = 0.0, durationBeats = 16.0;
    double stepBeats = 4.0;
    int seats = 1;
    bool hold = false;
    int seed = 0;
    // Mixer solo: an audio solo. The listed tracks all keep playing their
    // notes, and those without the floor are silenced at their mixer strips
    // (the Mute Tracks' gates), on the step: what they sound is cut, and a
    // track is heard mid-note when its turn comes. Off: the tracks without
    // the floor start no note, and tails ring on.
    bool mixerSolo = false;
    std::vector<std::pair<std::string, std::vector<float>>> weights;   // track id, its row of weights 0..1 (never empty)
    bool lists(const std::string& trackId) const {
        for(const auto& entry : weights) if(entry.first == trackId) return true;
        return false;
    }
    static float weightAt(const std::vector<float>& row, int64_t step) {
        if(row.empty()) return 0.0f;
        const int64_t size = static_cast<int64_t>(row.size());
        return row[static_cast<size_t>(((step % size) + size) % size)];
    }
    // The step a beat falls in, and (Hold) the step whose draw it keeps.
    int64_t stepAt(double beat) const { return static_cast<int64_t>(std::floor((beat - startBeat) / std::max(1.0 / 24.0, stepBeats) + 1e-9)); }
    int64_t drawnAt(int64_t step) const {
        if(!hold) return step;
        auto same = [&](int64_t a, int64_t b) {
            for(const auto& entry : weights) if(weightAt(entry.second, a) != weightAt(entry.second, b)) return false;
            return true;
        };
        int guard = 0;
        while(step > 0 && guard++ < 100000 && same(step, step - 1)) --step;
        return std::max<int64_t>(0, step);
    }
};
// Density: one control over the whole chance-based composition, kept with
// the Dialogue. 1 plays the piece as written (nothing below is consulted:
// the rolls are exactly those of a timeline without it). Below 1 it thins:
// every note, clip or phrase it acts on has one draw of its own for the pass
// (apart from its chance draw) and is held back when the draw is not under
// the density, so what plays at 0.5 also plays at 0.7. Above 1 it fills: an
// item its own chance left out comes back when that draw is under density - 1
// (what Relations and Turns hold back stays held back). The density at a
// beat is amount x live x the curve there, within 0..2; a note reads it where
// it starts, a clip or a phrase where it starts. It touches the tracks with
// notes (a Piano Roll lane in some clip) and the Wave tracks (their clips, as
// clips), unless immune.
struct ofxOceanodeTimelineDensity {
    float amount = 1.0f;                              // 0..2
    std::vector<std::pair<double, float>> points;     // the curve: (beat, value 0..2), by beat; none: 1 everywhere
    int acts = 2;                                     // 0 notes, 1 clips and phrases, 2 both
    // 0 evenly: every track it touches at the same density. 1 one by one:
    // below 1 the tracks leave one at a time, the last of the order first
    // (with N tracks, the one at rank r plays at density x N - r, within 0..1).
    int mode = 0;
    bool relax = false;                               // above 1, Avoid relations weaken too (their amount x (2 - density))
    std::vector<std::string> immune;                  // track ids it never touches
    std::vector<std::string> order;                   // one by one: first = leaves last; tracks not listed follow in track order
    // The "Density" router of the timeline's canvas, read at every update
    // (not saved; 1 without one). Multiplies amount.
    float live = 1.0f;
    bool neutral() const { return amount == 1.0f && live == 1.0f && points.empty(); }
    bool defaults() const { return amount == 1.0f && points.empty() && acts == 2 && mode == 0 && !relax && immune.empty() && order.empty(); }
    bool isImmune(const std::string& trackId) const { return std::find(immune.begin(), immune.end(), trackId) != immune.end(); }
    // The curve alone: linear between points, the first and last held outside.
    float curveAt(double beat) const {
        if(points.empty()) return 1.0f;
        if(beat <= points.front().first) return points.front().second;
        if(beat >= points.back().first) return points.back().second;
        const auto next = std::upper_bound(points.begin(), points.end(), beat, [](double b, const auto& point) { return b < point.first; });
        const auto before = std::prev(next);
        const double span = next->first - before->first;
        if(span <= 1e-9) return next->second;
        return before->second + (next->second - before->second) * static_cast<float>((beat - before->first) / span);
    }
    float at(double beat) const {
        if(neutral()) return 1.0f;
        const float value = amount * live * curveAt(beat);
        return std::isfinite(value) ? std::max(0.0f, std::min(2.0f, value)) : 1.0f;
    }
};
// Silence: the piece holds its breath before a downbeat. The downbeats are at
// offset + k x every; the window before each is [downbeat - length, downbeat).
// Each window has one draw per pass (by the seed instead, above 0): when it
// wins, nothing starts inside it on the tracks that are not immune (no note,
// no Drum Grid hit, no Wave clip), while what already sounds rings on. Audio
// is never muted. chance 0: off, and nothing here is consulted.
struct ofxOceanodeTimelineSilence {
    float chance = 0.0f;                 // 0..1
    double every = 16.0, offset = 0.0;   // beats
    double length = 4.0;                 // beats, above 0 and below `every`
    std::vector<std::string> immune;     // track ids that keep starting things (a swell into the downbeat)
    int seed = 0;
    // The "Silence" router of the timeline's canvas, read at every update (not saved; 1 without one). Multiplies chance.
    float live = 1.0f;
    bool on() const { return chance * live > 0.0f; }
    bool defaults() const { return chance == 0.0f && every == 16.0 && offset == 0.0 && length == 4.0 && immune.empty() && seed == 0; }
    bool isImmune(const std::string& trackId) const { return std::find(immune.begin(), immune.end(), trackId) != immune.end(); }
    double period() const { return std::max(1.0 / 16.0, std::isfinite(every) ? every : 16.0); }
    double span() const { return std::max(1.0 / 96.0, std::min(period() - 1.0 / 96.0, std::isfinite(length) ? length : 4.0)); }
    double downbeat(int64_t window) const { return offset + static_cast<double>(window) * period(); }
    // The window a beat falls in (the one before the next downbeat after it); false: between windows.
    bool windowAt(double beat, int64_t& window) const {
        window = static_cast<int64_t>(std::floor((beat - offset) / period() + 1e-9)) + 1;
        return beat >= downbeat(window) - span() - 1e-9;
    }
    // Whether a window wins its draw in a pass (its epoch).
    bool wins(int64_t window, uint64_t epoch) const {
        const float odds = chance * live;
        if(odds <= 0.0f) return false;
        if(odds >= 1.0f) return true;
        uint64_t hash = (seed != 0 ? static_cast<uint64_t>(seed) * 0x9e3779b97f4a7c15ULL : epoch) ^
                        (static_cast<uint64_t>(window) + 0x51EULL) * 0xbf58476d1ce4e5b9ULL ^ 0x51E9CE51E9CEULL;
        hash ^= hash >> 30; hash *= 0xbf58476d1ce4e5b9ULL;
        hash ^= hash >> 27; hash *= 0x94d049bb133111ebULL;
        hash ^= hash >> 31;
        return static_cast<float>(hash & 0xffffffULL) / 16777216.0f < odds;
    }
    // Whether nothing of a track may start at a beat in that pass.
    bool holds(const std::string& trackId, double beat, uint64_t epoch) const {
        if(chance <= 0.0f) return false;
        int64_t window = 0;
        return windowAt(beat, window) && !isImmune(trackId) && wins(window, epoch);
    }
};
struct ofxOceanodeTimelineTurns {
    bool shown = false;   // the Dialogue row (the regions and who plays), a view kept with the timeline
    std::vector<ofxOceanodeTimelineTurn> regions;
    ofxOceanodeTimelineDensity density;
    ofxOceanodeTimelineSilence silence;
};

class ofxOceanodeTimelineSequence {
public:
    ofxOceanodeTimelineHarmony harmony;
    ofxOceanodeTimelineTurns turns;
    std::vector<ofxOceanodeTimelineTrack> tracks;
    std::vector<ofxOceanodeTimelineClipGroup> clipGroups;
    // The container its binding paths are relative to (not saved; nullptr:
    // the root canvas, absolute paths).
    ofxOceanodeContainer* base = nullptr;
    // Set when the timeline is read from a file (a preset, a Macro's or a
    // MacroMixer source's folder), later loads higher; 0: made here. Not
    // saved. The editor fits its view to a timeline it has not shown since
    // that load.
    uint64_t loadStamp = 0;
    static uint64_t nextLoadStamp() { static uint64_t stamp = 0; return ++stamp; }
    // First number tried for each kind of new id.
    uint64_t nextTrackNumber = 1;
    uint64_t nextBindingNumber = 1;
    uint64_t nextClipNumber = 1;
    uint64_t nextLaneNumber = 1;
    uint64_t nextGroupNumber = 1;
    // Its name, clock source, tempo, loop, meter and the rest of its settings.
    ofxOceanodeTimelinePlaySettings play;
    // Its id within its canvas ("tl_N"; empty for a copy or a scratch sequence).
    std::string timelineId;
    // Patterns: every track is common to all of them; each pattern holds
    // its own clips on those tracks (and its own clip groups). The current
    // one (0-based, shown as 1..) is in each track's clips, the others in
    // patternClips. A timeline that never switches is pattern 0 and saves
    // as before.
    static constexpr int kMaxPatterns = 99;
    int pattern = 0;
    std::map<int, std::vector<ofxOceanodeTimelineClipGroup>> patternClipGroups;
    // Makes `next` the current pattern: each track's clips go aside and the
    // next pattern's come in (empty when it has none yet). Data only: the
    // manager's setPattern also refreshes playback.
    void switchPattern(int next);
    // The highest pattern holding a clip, the current one included (0: none other).
    int lastUsedPattern() const;
    // Every pattern holding a clip, in order (the current one included).
    std::vector<int> usedPatterns() const;

    // Linear lookups by id (nullptr when missing).
    ofxOceanodeTimelineTrack* findTrack(const std::string& trackId);
    const ofxOceanodeTimelineTrack* findTrack(const std::string& trackId) const;
    ofxOceanodeTimelineClip* findClip(const std::string& trackId, const std::string& clipId);
    const ofxOceanodeTimelineClip* findClip(const std::string& trackId, const std::string& clipId) const;
    ofxOceanodeTimelineLane* findLane(const std::string& trackId, const std::string& clipId, const std::string& laneId);
    const ofxOceanodeTimelineLane* findLane(const std::string& trackId, const std::string& clipId,
                                            const std::string& laneId) const;
    ofxOceanodeTimelineParameterBinding* findBinding(const std::string& trackId, const std::string& bindingId);
    const ofxOceanodeTimelineParameterBinding* findBinding(const std::string& trackId,
                                                           const std::string& bindingId) const;

    // "prefix_number", the form of every timeline id.
    static std::string makeId(const char* prefix, uint64_t number);
    // Ids not used anywhere in this sequence, from the counters on.
    std::string makeUniqueTrackId() const;
    std::string makeUniqueBindingId() const;
    std::string makeUniqueClipId() const;
    std::string makeUniqueLaneId() const;
    std::string makeUniqueGroupId() const;
    // The requested name, or it with the first free " 2", " 3"... suffix.
    std::string makeUniqueTrackName(const std::string& requestedName) const;
    static std::string makeUniqueClipName(const ofxOceanodeTimelineTrack& track, const std::string& requestedName);

    // ---- Folders ----
    // The folder a track is in (nullptr at the top level).
    const ofxOceanodeTimelineTrack* parentOf(const ofxOceanodeTimelineTrack& track) const;
    // How many folders a track is inside.
    int depthOf(const ofxOceanodeTimelineTrack& track) const;
    // True when trackId is folderId or anywhere inside it.
    bool isWithin(const std::string& trackId, const std::string& folderId) const;
    // Index one past the last track inside the track at `index` (its whole subtree).
    size_t subtreeEnd(size_t index) const;
    // Clears parents that are missing, not folders, or would make a cycle,
    // and reorders tracks so each folder is followed by its contents, keeping
    // the relative order of siblings. A list without folders is unchanged.
    void normalizeFolders();
};

// Whether a timeline's Density touches a track: one with notes (a Piano Roll's, or a Drum Grid's hits), or a
// Wave track with clips, not immune.
inline bool ofxOceanodeTimelineDensityTouches(const ofxOceanodeTimelineDensity& density, const ofxOceanodeTimelineTrack& track) {
    if(density.isImmune(track.id)) return false;
    if(track.isWaveTrack) {
        if(!track.clips.empty()) return true;
        for(const auto& stored : track.patternClips) if(!stored.second.empty()) return true;
        return false;
    }
    auto notes = [](const std::vector<ofxOceanodeTimelineClip>& clips) {
        for(const auto& clip : clips)
            for(const auto& lane : clip.lanes) if(ofxOceanodeTimelineLaneUsesNoteRoles(lane.type)) return true;
        return false;
    };
    if(notes(track.clips)) return true;
    for(const auto& stored : track.patternClips) if(notes(stored.second)) return true;
    return false;
}
// The tracks Density touches, in the order they leave last to first (One by one).
inline std::vector<std::string> ofxOceanodeTimelineDensityRanks(const ofxOceanodeTimelineSequence& sequence) {
    const auto& density = sequence.turns.density;
    std::vector<std::string> ranks;
    auto listed = [&](const std::string& id) { return std::find(ranks.begin(), ranks.end(), id) != ranks.end(); };
    for(const auto& id : density.order)
        for(const auto& track : sequence.tracks)
            if(track.id == id && !listed(id) && ofxOceanodeTimelineDensityTouches(density, track)) ranks.push_back(id);
    for(const auto& track : sequence.tracks)
        if(!listed(track.id) && ofxOceanodeTimelineDensityTouches(density, track)) ranks.push_back(track.id);
    return ranks;
}
// Counts the edits that may change which tracks Density touches or their order (the manager's
// invalidateEvaluationIndexes): what ofxOceanodeTimelineDensityFor remembers of them is of one count.
inline std::atomic<uint64_t>& ofxOceanodeTimelineDensityEdited() { static std::atomic<uint64_t> edits{1}; return edits; }
// The density of one track at a beat of its timeline: 1 leaves it as written.
// kind: 0 for a note, 1 for a clip or a phrase (1 when Density does not act
// on that kind, or does not touch the track).
inline float ofxOceanodeTimelineDensityFor(const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTrack& track,
                                           double beat, int kind) {
    const auto& density = sequence.turns.density;
    if(density.neutral() || (density.acts != 2 && density.acts != kind)) return 1.0f;
    const float value = density.at(beat);
    if(value == 1.0f || !ofxOceanodeTimelineDensityTouches(density, track)) return 1.0f;
    if(density.mode != 1 || value > 1.0f) return value;
    // Its rank and how many there are. Asked for every note and clip of the frame: the ranks are remembered
    // for the frame, until a timeline is edited (ofxOceanodeTimelineDensityEdited).
    struct Memo { const ofxOceanodeTimelineSequence* sequence = nullptr; uint64_t edits = 0, frame = 0; std::vector<std::string> ranks; };
    thread_local Memo memo;
    const uint64_t edits = ofxOceanodeTimelineDensityEdited().load(), frame = static_cast<uint64_t>(ofGetFrameNum());
    if(memo.sequence != &sequence || memo.edits != edits || memo.frame != frame) memo = Memo{&sequence, edits, frame, ofxOceanodeTimelineDensityRanks(sequence)};
    const auto found = std::find(memo.ranks.begin(), memo.ranks.end(), track.id);
    if(found == memo.ranks.end()) return 1.0f;
    const int count = static_cast<int>(memo.ranks.size()), rank = static_cast<int>(found - memo.ranks.begin());
    const float local = value * static_cast<float>(count) - static_cast<float>(rank);
    return std::max(0.0f, std::min(1.0f, local));
}
// Whether a track's notes are rolled because of Density or Silence (they may all be certain otherwise).
inline bool ofxOceanodeTimelineDensityRollsNotes(const ofxOceanodeTimelineSequence* sequence, const ofxOceanodeTimelineTrack& track) {
    if(sequence == nullptr) return false;
    if(sequence->turns.silence.on() && !sequence->turns.silence.isImmune(track.id)) return true;
    const auto& density = sequence->turns.density;
    return !density.neutral() && density.acts != 1 && ofxOceanodeTimelineDensityTouches(density, track);
}
// What Relax leaves of an Avoid relation's amount for a track at a beat (1: all of it).
inline float ofxOceanodeTimelineDensityRelax(const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTrack& track, double beat) {
    const auto& density = sequence.turns.density;
    if(!density.relax || density.neutral()) return 1.0f;
    const float value = density.at(beat);
    if(value <= 1.0f || !ofxOceanodeTimelineDensityTouches(density, track)) return 1.0f;
    return 2.0f - value;
}
// Density's own draw for an item (a note, a clip, a phrase: `identity`) in a
// pass (its
// epoch): uniform in 0..1, apart from the item's chance draw.
float ofxOceanodeTimelineDensityDraw(uint64_t identity, uint64_t epoch);
// Whether a clip is left out of this pass: by its own chance
// (ofxOceanodeTimelineClipChanceSilenced), as its timeline's Density thins or
// fills it. byDensity: set when Density alone holds it back.
bool ofxOceanodeTimelineClipSilenced(const ofxOceanodeTimelineSequence* sequence, const ofxOceanodeTimelineTrack& track,
                                     const ofxOceanodeTimelineClip& clip, const ofxOceanodeTimelinePlayContext& context,
                                     bool* byDensity = nullptr);

// One canvas's timelines (the root canvas's, or a macro's): any number, none
// special, in the order they were made. A canvas may have none.
struct ofxOceanodeTimelineCanvas {
    std::vector<std::shared_ptr<ofxOceanodeTimelineSequence>> timelines;
    // First number tried for a new timeline's id (saved: a deleted
    // timeline's id is never given to a new one, so tracks, windows and
    // time sources that still name it stay unbound).
    uint64_t nextTimelineNumber = 1;
    // The container the timelines' paths are relative to (nullptr: the root).
    ofxOceanodeContainer* base = nullptr;
    // The targets outside their macro of the macro timelines below this
    // canvas whose parameters live in it, as its file had them (see
    // ofxOceanodeTimelineManager::outsideTargetsJson): given to those
    // timelines once this canvas has loaded.
    ofJson outsideTargets = ofJson::array();
    ofxOceanodeTimelineSequence* find(const std::string& timelineId) const {
        for(const auto& timeline : timelines) if(timeline->timelineId == timelineId) return timeline.get();
        return nullptr;
    }
};

// A timeline, by its canvas (the canvas id as the core reports it, "" for
// the root) and its id within the canvas ("tl_N"). An empty id names no
// timeline ({} is "none"). The manager calls it TimelineRef.
struct ofxOceanodeTimelineRef {
    std::string canvas;
    std::string timeline;
    bool operator==(const ofxOceanodeTimelineRef& other) const { return canvas == other.canvas && timeline == other.timeline; }
    bool operator!=(const ofxOceanodeTimelineRef& other) const { return !(*this == other); }
    bool operator<(const ofxOceanodeTimelineRef& other) const {
        return canvas != other.canvas ? canvas < other.canvas : timeline < other.timeline;
    }
};

// Reading the timelines of a patch without the manager's header (defined
// with the manager). `container`: any canvas of the patch.
namespace ofxOceanodeTimelineQuery {
    // Every timeline of the patch, each with its data.
    std::vector<std::pair<ofxOceanodeTimelineRef, const ofxOceanodeTimelineSequence*>> timelines(ofxOceanodeContainer& container);
    // One timeline's data; nullptr when it is gone.
    const ofxOceanodeTimelineSequence* find(ofxOceanodeContainer& container, const ofxOceanodeTimelineRef& ref);
}

#endif /* ofxOceanodeTimelineModel_h */
