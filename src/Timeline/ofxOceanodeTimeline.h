#ifndef ofxOceanodeTimeline_h
#define ofxOceanodeTimeline_h
#ifndef OFX_OCEANODE_HAS_TIMELINE
#define OFX_OCEANODE_HAS_TIMELINE 1
#endif

#include "ofxOceanodeTimelineModel.h"
#include <array>
#include <unordered_map>
#include "ofxOceanodeTransport.h"
#include "ofxOceanodeScheduling.h"
#include "ofxOceanodeTimelineAliases.h"
#include "ofxOceanodeTimelineMetronome.h"
#include "ofxOceanodeTimelineAudioGraph.h"
#include "ofxOceanodeTimelineLiveInput.h"
#include "Nodes/MacroMixerMixing.h"

class ofxOceanodeTimelineManager {
public:
    // A timeline is named by its canvas (the canvas id as the core reports
    // it, "" for the root) and its id within the canvas ("tl_N"). An empty
    // id names no timeline ({} is "none").
    // (Declared at namespace level, ofxOceanodeTimelineModel.h, so code that
    // only reads timelines needs no manager.)
    using TimelineRef = ofxOceanodeTimelineRef;
    // Editing operations come in pairs: one takes the Sequence to edit (a
    // timeline as kept here), the other is an engine's, on the copy it plays
    // (playedSequence). The primary keeps every canvas's timelines, the
    // global transport's settings, the players and the undo histories, and
    // plays nothing itself.
    explicit ofxOceanodeTimelineManager(ofxOceanodeContainer* container = nullptr);

    ~ofxOceanodeTimelineManager();

    void setContainer(ofxOceanodeContainer* container);
    // Applies automation for the current frame. Equivalent to calling
    // evaluateAutomation() followed by applyAutomation().
    void update();
    // Recomputes this frame's active lane values, resolves the loop/BPM
    // automation, and applies live piano-roll pitch ranges. Call once per
    // frame, before node updates.
    void evaluateAutomation();
    // Parameter lookups by path are cached between these two calls (while
    // no node can be added or deleted). Nothing is kept across frames.
    void beginParameterCache();
    void endParameterCache();
    // Re-applies the values computed by the last evaluateAutomation() call,
    // without recomputing them. Intended to be called again after node
    // updates, so a node that writes back to its own parameter during
    // update() doesn't silently override automation for that frame -
    // without paying for a second full evaluation pass.
    void applyAutomation();
    // See ofxOceanodeTimelineParameterBinding::hasLiveOverride. setLiveOverride
    // takes effect starting with the next evaluateAutomation()/applyAutomation()
    // pass; the caller is responsible for calling clearLiveOverride once the
    // interaction ends (e.g. on mouse release) -- there's no timeout.
    // Live overrides are playback state: they live in the engine playing
    // the timeline (the sequence overloads find it; nothing happens while
    // the timeline has no engine yet) and are kept across the engine's
    // copy rebuilds. The id-only overloads are the engine's own, on its copy.
    void setLiveOverride(const std::string& trackId, const std::string& bindingId, const std::string& value);
    void clearLiveOverride(const std::string& trackId, const std::string& bindingId);
    void setLiveOverride(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& bindingId, const std::string& value);
    void clearLiveOverride(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& bindingId);
    // The piano roll's keyboard: a key sounds in one voice (a kit: its own
    // pad) through live overrides on the lane's gate and pitch, until cleared.
    void setPianoKeyPreview(const std::string& trackId, const std::string& clipId, const std::string& laneId, int pitch);
    void clearPianoKeyPreview(const std::string& trackId, const std::string& clipId, const std::string& laneId);
    void setPianoKeyPreview(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId, const std::string& laneId, int pitch);
    void clearPianoKeyPreview(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId, const std::string& laneId);
    // Several keys at once (dragging a chord): each pitch in its own voice
    // slot, the first one alone on a scalar target.
    void setPianoChordPreview(const std::string& trackId, const std::string& clipId, const std::string& laneId, const std::vector<int>& pitches);
    void setPianoChordPreview(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId, const std::string& laneId, const std::vector<int>& pitches);
    void clear();

    static ofColor defaultTrackColor(size_t trackIndex);
    std::string createTrack(const std::string& requestedName = "Timeline Track");
    std::string createTrack(ofxOceanodeTimelineSequence& sequence, const std::string& requestedName = "Timeline Track");
    // A track with no bindings, dedicated to Wave clips (see
    // ofxOceanodeTimelineTrack::isWaveTrack). Reuses createTrack for the
    // usual id/uniqueness/list bookkeeping and just marks the result.
    std::string createWaveTrack(const std::string& requestedName = "Wave Track");
    std::string createWaveTrack(ofxOceanodeTimelineSequence& sequence, const std::string& requestedName = "Wave Track");
    // ---- Global Track (see ofxOceanodeTimelineTrack::isGlobalTrack) ----
    // One per timeline: returns the existing one's id when there is one.
    // It is made with one empty clip, which grows as keyframes are added.
    std::string createGlobalTrack(ofxOceanodeTimelineSequence& sequence, const std::string& requestedName = "Global Track");
    static const ofxOceanodeTimelineTrack* globalTrackOf(const ofxOceanodeTimelineSequence& sequence);
    // Captures every storable parameter of the sequence's canvas (and the
    // macros inside it) at a timeline beat: a new keyframe, or the one
    // already there overwritten. A beat outside the clip grows the clip to
    // it (an unstretched clip only). clipId empty: the clip at the beat, or
    // the nearest one. Returns how many parameters were captured (0: none).
    int addGlobalKeyframe(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                           const std::string& clipId, double timelineBeat);
    bool removeGlobalKeyframe(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                               const std::string& clipId, size_t index);
    // The easing from keyframe `index` to the next one (see ofxOceanodeTimelineGlobalKeyframe::ease).
    bool setGlobalKeyframeEase(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                const std::string& clipId, size_t index, const ofxOceanodeTimelineCurveTension& ease);
    // Moves a keyframe to a timeline beat inside its clip; returns its new index (-1: not moved).
    int moveGlobalKeyframe(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                            const std::string& clipId, size_t index, double timelineBeat);
    // Moves several keyframes of a clip together, keeping their spacing:
    // the one at `anchorIndex` goes to a timeline beat as for
    // moveGlobalKeyframe, as far as the first and last of them stay inside
    // the clip's content. Returns their new indexes, in the order of
    // `indexes` (empty: not moved).
    std::vector<int> moveGlobalKeyframes(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                         const std::string& clipId, const std::vector<size_t>& indexes,
                                         size_t anchorIndex, double timelineBeat);
    // Removes several keyframes of a clip at once; returns how many.
    int removeGlobalKeyframes(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                               const std::string& clipId, std::vector<size_t> indexes);
    // Copy and paste of keyframes, between the Global Track clips of any
    // timelines (the clipboard is the manager's: every Timeline window
    // shares it). A copy keeps the keyframes' values, easings and spacing,
    // and takes the place of copied tracks or clips (as those do of it).
    // Returns how many were copied.
    int copyGlobalKeyframes(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                             const std::string& clipId, const std::vector<size_t>& indexes);
    int copiedGlobalKeyframeCount() const { return static_cast<int>(copiedGlobalKeys.size()); }
    // Pastes them into a clip, the earliest at a timeline beat and the
    // others as far after it as they were copied (in the clip's source
    // beats). A keyframe already at one of those places is overwritten. An
    // unstretched clip grows to hold them, as for addGlobalKeyframe; in a
    // stretched, repeated or offset one, those past its content are left
    // out. Returns the pasted keyframes' indexes.
    std::vector<int> pasteGlobalKeyframes(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                          const std::string& clipId, double timelineBeat);
    // ---- Mute Track (see ofxOceanodeTimelineTrack::isMuteTrack) ----
    // A new one, targeting every channel track. Any number per timeline.
    std::string createMuteTrack(ofxOceanodeTimelineSequence& sequence, const std::string& requestedName = "Mute");
    // Whether `mute` silences `candidate` (both of `sequence`): its rule.
    static bool muteTrackTargets(const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTrack& mute,
                                 const ofxOceanodeTimelineTrack& candidate);
    // The tracks a Mute Track can target: channel tracks, returns and groups
    // (the master has no gate), and plain folders (for the channels in them).
    static bool muteTrackTargetable(const ofxOceanodeTimelineTrack& candidate);
    // Its rule, edited (true when it changed): `candidate` in or out of it,
    // keeping every other track where it is; all channel tracks or only the
    // listed ones (the list is rewritten so no target changes); the glide.
    bool setMuteTrackTarget(ofxOceanodeTimelineSequence& sequence, const std::string& muteId, const std::string& candidateId, bool on);
    bool setMuteTrackAll(ofxOceanodeTimelineSequence& sequence, const std::string& muteId, bool all);
    bool setMuteTrackGlide(ofxOceanodeTimelineSequence& sequence, const std::string& muteId, float milliseconds);
    // A track's Relations (ofxOceanodeTimelineTrack::relations): `sourceId`
    // is a track every Piano Roll lane of its clips avoids (mode 0) or
    // follows (1), unless the lane has a Relation of its own; mode -1 takes
    // that one away. Any number of them, one per other track. Not itself,
    // and not a track that already takes a Relation from it.
    bool setTrackRelation(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& sourceId, int mode);
    // (which: a track may read the same other track more than once, for
    // instance its level and its held notes; 0 is the first such reading.
    // addTrackRelationReading adds one, a copy of the first that reads
    // something else; removeTrackRelationReading takes one away;
    // setTrackRelation with mode -1 takes them all.)
    bool setTrackRelationRange(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& sourceId,
                               float amount, float low, float high, int which = 0);
    bool addTrackRelationReading(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& sourceId);
    bool removeTrackRelationReading(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& sourceId, int which);
    // What that Relation reads: 0 the other track's notes, 1 its clips (whether one plays there).
    bool setTrackRelationReads(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& sourceId, int reads, int which = 0);
    // What a Relation holds back: 0 each note, 1 the whole clip, 2 the swell.
    // The track's phrases (ofxOceanodeTimelineTrack::phraseMin...): lengths in beats (max 0: a phrase is a clip),
    // the chance a phrase plays, the seed of the lengths (0: drawn again in every pass).
    bool setTrackPhrases(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, double minBeats, double maxBeats, float chance, int seed);
    // How long before the note an Answer looks for the other track (beats).
    bool setTrackRelationAfter(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& sourceId, double beats, int which = 0);
    // ---- Turns (ofxOceanodeTimelineTurn). addTurn returns the region's id.
    std::string addTurn(ofxOceanodeTimelineSequence& sequence, double startBeat, double durationBeats);
    bool removeTurn(ofxOceanodeTimelineSequence& sequence, const std::string& turnId);
    // (weights: as given; a track not in it is not part of the region)
    bool setTurn(ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTurn& turn);
    // ---- Density (ofxOceanodeTimelineDensity, kept with the Dialogue): sets the whole of it, within its ranges
    // (the live multiplier stays the router's).
    bool setDensity(ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineDensity& density);
    // ---- Silence (ofxOceanodeTimelineSilence, kept with the Dialogue): sets the whole of it, within its ranges.
    // silenceInPass: whether a window (the one before downbeat offset + window x every) happens in the pass on show.
    bool setSilence(ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineSilence& silence);
    bool silenceInPass(const ofxOceanodeTimelineSequence& sequence, int64_t window) const;
    // The tracks that have the floor of a region at a beat of the pass on show ("" seats left out: fewer
    // tracks with a weight than seats). Empty: the region holds nobody back there.
    std::vector<std::string> turnWinners(const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTurn& turn, double beat) const;
    // Whether Turns keep a track from starting a note at a beat (a region that lists it gave the floor to others).
    // A Turns region's Mixer solo (lane.turnSoloId / turnSoloTrack, in a played
    // copy): whether that track's strip is silenced at the beat.
    bool turnSoloSilences(const ofxOceanodeTimelinePlayContext& context, const ofxOceanodeTimelineSequence& sequence,
                          const ofxOceanodeTimelineLane& lane, double beat) const;
    bool turnsHoldBack(const ofxOceanodeTimelinePlayContext& context, const ofxOceanodeTimelineSequence& sequence,
                       const ofxOceanodeTimelineTrack& track, double beat) const;
    std::vector<std::string> turnWinnersIn(const ofxOceanodeTimelinePlayContext& context, const ofxOceanodeTimelineSequence& sequence,
                                           const ofxOceanodeTimelineTurn& turn, double beat) const;
    bool setTrackRelationActs(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& sourceId, int acts, int which = 0);
    // The level a Relation reads on a track at a beat of its sequence, as it
    // plays now: the loudest velocity sounding on its Piano Rolls, slides
    // and level shapes included; 0 when nothing sounds.
    float pianoTrackLevel(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId, double beat) const;
    // The Mute Track's mixer strips found in the patch now (for its header):
    // targets with a strip, and how many targets found none.
    int muteTrackStripCount(const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTrack& mute, int* missing = nullptr) const;
    // ---- FX Track (see ofxOceanodeTimelineTrack::isFxTrack) ----
    // A new one, targeting every channel track. Its return node and dry
    // strip are made in the root update (serviceFxTracks), in the Song's
    // mixer; any number per timeline, up to the mixer's FX outputs.
    std::string createFxTrack(ofxOceanodeTimelineSequence& sequence, const std::string& requestedName = "FX");
    // Its rule, as a Mute Track's: channel tracks and group folders (never
    // a return, the master, a Mute or an FX track).
    static bool fxTrackTargets(const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTrack& fx,
                               const ofxOceanodeTimelineTrack& candidate);
    static bool fxTrackTargetable(const ofxOceanodeTimelineTrack& candidate);
    bool setFxTrackTarget(ofxOceanodeTimelineSequence& sequence, const std::string& fxId, const std::string& candidateId, bool on);
    bool setFxTrackAll(ofxOceanodeTimelineSequence& sequence, const std::string& fxId, bool all);
    bool setFxTrackGlide(ofxOceanodeTimelineSequence& sequence, const std::string& fxId, float milliseconds);
    bool setFxTrackSeed(ofxOceanodeTimelineSequence& sequence, const std::string& fxId, int seed);
    // An effect of `model` (a node the audio provider can make) added: its
    // node and strip are made in the root update, then it joins the track
    // (one undo step with them). Removed: its node goes, its strip stays.
    void requestFxEffect(ofxOceanodeTimelineSequence& sequence, const std::string& fxId, const std::string& model,
                         const std::string& name);
    void requestFxEffectRemoval(ofxOceanodeTimelineSequence& sequence, const std::string& fxId, const std::string& effectId);
    // An effect's values (the parameters its blocks set): edited in place.
    ofxOceanodeTimelineFxEffect* getFxEffect(ofxOceanodeTimelineSequence& sequence, const std::string& fxId, const std::string& effectId);
    bool addFxValue(ofxOceanodeTimelineSequence& sequence, const std::string& fxId, const std::string& effectId,
                    const std::string& node, const std::string& parameter);
    bool removeFxValue(ofxOceanodeTimelineSequence& sequence, const std::string& fxId, const std::string& effectId, size_t index);
    // A clip's choices: the chance a block plays an effect, each effect's weight.
    bool setClipFxChance(ofxOceanodeTimelineSequence& sequence, const std::string& fxId, const std::string& clipId, float chance);
    bool setClipFxWeight(ofxOceanodeTimelineSequence& sequence, const std::string& fxId, const std::string& clipId,
                         const std::string& effectId, float weight);
    // A clip's blocks written by a pattern: the last `lastBeats` beats of
    // every `everyBars` bars of the clip (its Toggle lane's one row replaced).
    bool fillFxPattern(ofxOceanodeTimelineSequence& sequence, const std::string& fxId, const std::string& clipId,
                       int everyBars, double lastBeats);
    // Its nodes found in the patch now: the return, and each effect's node
    // (nullptr when missing). And the strips' count it routes.
    ofxOceanodeNodeModel* fxReturnNode(const ofxOceanodeTimelineTrack& fx) const;
    ofxOceanodeNodeModel* fxEffectNode(const ofxOceanodeTimelineTrack& fx, const ofxOceanodeTimelineFxEffect& effect) const;
    int fxTrackStripCount(const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTrack& fx, int* missing = nullptr) const;
    // The root update's part: FX tracks' requested and missing nodes made.
    void serviceFxTracks();
    // ---- Marker Track (see ofxOceanodeTimelineTrack::isMarkerTrack) ----
    // One per timeline: returns the existing one's id when there is one.
    std::string createMarkerTrack(ofxOceanodeTimelineSequence& sequence, const std::string& requestedName = "Markers");
    static ofxOceanodeTimelineTrack* markerTrackOf(ofxOceanodeTimelineSequence& sequence);
    static const ofxOceanodeTimelineTrack* markerTrackOf(const ofxOceanodeTimelineSequence& sequence);
    // A new marker at a timeline beat (the default colour, titled
    // "Marker"); returns its uid (-1: not a marker track).
    int addTrackMarker(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, double beat);
    bool removeTrackMarker(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, int uid);
    // Moves it and keeps the markers in time order; returns its new index (-1: none).
    int moveTrackMarker(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, int uid, double beat);
    // Moves several markers together, keeping their distances: the one
    // with `anchorUid` goes to a timeline beat, as far as the earliest of
    // them stays at or after beat 0. False: not moved (a uid with no
    // marker, or they are already there).
    bool moveTrackMarkers(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                          const std::vector<int>& uids, int anchorUid, double beat);
    bool setTrackMarkerText(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, int uid,
                            const std::string& title, const std::string& description);
    bool setTrackMarkerColor(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, int uid, const ofColor& color);
    // The marker with that uid and its index (number); nullptr: none.
    static const ofxOceanodeTimelineTrackMarker* findTrackMarker(const ofxOceanodeTimelineTrack& track, int uid, int* index = nullptr);
    // The beat of marker number `index` of the timeline's Marker Track (false: none).
    static bool trackMarkerBeat(const ofxOceanodeTimelineSequence& sequence, int index, double& beat);
    // Independent copy immediately below the source, with fresh routing/content IDs.
    std::string duplicateTrack(const std::string& trackId);
    std::string duplicateTrack(ofxOceanodeTimelineSequence& sequence, const std::string& trackId);
    // Replaces one multi-lane automation clip with independent single-lane tracks.
    std::vector<std::pair<std::string, std::string>> breakClipLanesIntoTracks(
        const std::string& trackId, const std::string& clipId);
    std::vector<std::pair<std::string, std::string>> breakClipLanesIntoTracks(ofxOceanodeTimelineSequence& sequence, 
        const std::string& trackId, const std::string& clipId);
    bool removeTrack(const std::string& trackId);
    bool removeTrack(ofxOceanodeTimelineSequence& sequence, const std::string& trackId);
    ofxOceanodeTimelineTrack* getTrack(const std::string& trackId);
    ofxOceanodeTimelineTrack* getTrack(ofxOceanodeTimelineSequence& sequence, const std::string& trackId);
    const ofxOceanodeTimelineTrack* getTrack(const std::string& trackId) const;
    const ofxOceanodeTimelineTrack* getTrack(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId) const;
    // Every timeline as kept here, with its reference (the root canvas's,
    // then each macro's), for callers outside the manager.
    std::vector<std::pair<TimelineRef, ofxOceanodeTimelineSequence*>> allTimelineSequences() const;

    // ---- Macro Morphing Track: macro sources in time, overlaps as transitions ----
    // (ofxOceanodeTimelineTrack::isMorphTrack. The model only: the engine
    // that plays the sources keeps its state in the track's morphState.)
    // A timeline has at most one: the id of the new track, empty when the
    // timeline already has one.
    std::string createMorphTrack(const std::string& requestedName = "Macro Morphing");
    std::string createMorphTrack(ofxOceanodeTimelineSequence& sequence, const std::string& requestedName = "Macro Morphing");
    // A timeline's Macro Morphing Track (nullptr: none).
    ofxOceanodeTimelineTrack* morphTrackOf(ofxOceanodeTimelineSequence& sequence);
    const ofxOceanodeTimelineTrack* morphTrackOf(const ofxOceanodeTimelineSequence& sequence) const;
    // A clip playing the source `sourceId` of the track's engine, named
    // after it. The timing is held to the overlap rules below (the nearest
    // valid one); empty when the clip fits nowhere near there.
    std::string createMorphClip(const std::string& trackId, const std::string& sourceId,
                                double startBeat, double durationBeats);
    std::string createMorphClip(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                const std::string& sourceId, double startBeat, double durationBeats);
    // The same after the track's last clip, overlapping it by overlapSeconds
    // at the tempo there (never more than half of the shorter of the two
    // clips); at beat 0 on an empty track.
    std::string appendMorphClip(const std::string& trackId, const std::string& sourceId,
                                double durationBeats, double overlapSeconds = 4.0);
    std::string appendMorphClip(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                const std::string& sourceId, double durationBeats, double overlapSeconds = 4.0);
    // The overlap rules of a Macro Morphing Track's clips, which
    // setClipTiming, resizeClipEnd, trimClipStart, createClip, duplicateClip
    // and importClip keep by holding a clip at the nearest valid timing: in
    // start order, a clip overlaps only the clip before it and the one after
    // it (at most two play at any beat), and neither its start nor its end
    // comes within kMorphMinOffsetBeats of a neighbour's (none lies inside
    // another). A move takes a clip past a neighbour when it fits beyond it
    // at its length and that is nearer to where it was asked to go.
    static constexpr double kMorphMinOffsetBeats = 1.0 / 24.0;
    // The transitions of a track: its neighbouring clips that overlap, in
    // start order. Clips that only touch are a hard switch: no entry.
    static std::vector<ofxOceanodeTimelineMorphOverlap> morphOverlaps(const ofxOceanodeTimelineTrack& track);
    // What the track holds at a beat (a clip runs from its start up to, not
    // including, its end). Muted clips count: muting is playback's matter.
    static ofxOceanodeTimelineMorphScene morphSceneAt(const ofxOceanodeTimelineTrack& track, double beat);
    // The track's engine state and a clip's transition are JSON: set through
    // these, their stamps follow (a signature hashes the stamps). False:
    // not a Macro Morphing Track, or no such clip.
    bool setMorphState(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const ofJson& state);
    bool setMorphTransition(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                            const ofxOceanodeTimelineMorphTransition& transition);
    // ---- Macro Morphing Track: the engine playing its sources ----
    // (ofxOceanodeTimelineMorph.cpp. Kept by the primary, one per timeline
    // that has the track; every frame it is told the scene at the timeline's
    // playhead: MacroMixerRuntime::present.)
    // The engine of a timeline's morph track; null without one. Created
    // lazily, with the timeline's canvas container as parent.
    MacroMixerRuntime* morphEngine(const ofxOceanodeTimelineSequence& sequence);
    const MacroMixerRuntime* morphEngine(const ofxOceanodeTimelineSequence& sequence) const;
    // Applies a panel's action to the engine (MacroMixerGui::apply) and
    // stores the engine's state in the track (setMorphState). Clips whose
    // source was removed are removed with it. The caller wraps it in a
    // history gesture. Inside a transition, an edit the engine refuses there
    // releases the playing sources first (they load again on the next frame).
    bool applyMorphAction(ofxOceanodeTimelineSequence& sequence, const MacroMixerGui::Action& action,
                          MacroMixerGui::State& state, std::string& error);
    // Imports a folder as a source (reusing an already imported one) and
    // appends a clip for it with the default 4 s overlap: one pass of the
    // source's first timeline long, 8 bars when it has none. The clip id,
    // or empty with the reason in error.
    std::string addMorphSource(ofxOceanodeTimelineSequence& sequence, const std::string& folder, std::string& error);
    // A source's name (its id while unknown), what the engine has to say
    // (why a scene is not ready, a failure; empty when fine) and whether
    // some Timeline node points at this timeline (its routers reach the patch).
    std::string morphSourceName(const ofxOceanodeTimelineSequence& sequence, const std::string& sourceId) const;
    std::string morphEngineStatus(const ofxOceanodeTimelineSequence& sequence) const;
    bool morphHasPublisher(const ofxOceanodeTimelineSequence& sequence) const;
    // The tempo a source was made at (0: none of its own): its first
    // timeline's when that one plays free at a tempo of its own, else the
    // BPM its preset was saved with (its folder's transport.json). A source
    // without timelines has none: a clip's stretch changes nothing in it.
    float morphSourceTempo(const ofxOceanodeTimelineSequence& host, const std::string& sourceId);
    // The stretch at which a clip plays its source at that tempo: this
    // timeline's tempo at the clip's start over the source's (a 120 BPM
    // source on a 140 BPM timeline: 7/6). 0 when the source has no tempo.
    double morphSourceTempoStretch(const ofxOceanodeTimelineSequence& host, const ofxOceanodeTimelineClip& clip);
    // Gives a clip that stretch, so its source lasts here as long as in its
    // own preset. A repeating clip keeps its repeats, a one-shot the part of
    // the source it shows; the new length is held to the overlap rules, and a
    // clip its neighbours cut short plays less of the source, at that tempo.
    // False: nothing to change. A fixed ratio: it does not follow later
    // changes of either tempo.
    bool matchMorphClipSourceTempo(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                   const std::string& clipId);
    // The same for every clip of the track, each later clip moved along so
    // that every overlap and gap keeps its length in beats (within the
    // overlap rules). How many clips changed.
    int matchMorphSourceTempos(ofxOceanodeTimelineSequence& sequence, const std::string& trackId);
    // The way back: a stretched clip plays its source beat for beat again
    // (stretch 1, whatever stretched it), with the same repeats and within
    // the overlap rules; and every stretched clip of the track, the later
    // ones moved back so that every overlap and gap keeps its length. After
    // matchMorphSourceTempos, the second gives back the layout it found,
    // unless the overlap rules held a clip on the way.
    bool restoreMorphClipLength(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                const std::string& clipId);
    int restoreMorphClipLengths(ofxOceanodeTimelineSequence& sequence, const std::string& trackId);
    // What a clip of the track shows under its name: its source's problems
    // and the issues of the last transition into it (none: all is well).
    std::vector<ofxOceanodeTimelineMorphWarning> morphClipWarnings(const ofxOceanodeTimelineSequence& sequence,
                                                                   const ofxOceanodeTimelineClip& clip) const;
    // For the Timeline nodes pointing at the timeline. The engine's Output
    // routers by router id, read once per frame (a Trigger is consumed by
    // the read), for every node to publish; null without an engine.
    using MorphValues = std::map<std::string, MacroMixerMixing::Value>;
    const MorphValues* morphOutputs(const ofxOceanodeTimelineSequence& sequence) const;
    // Called by such a node on every update: it publishes the routers.
    void noteMorphPublisher(const ofxOceanodeTimelineSequence& sequence);
    // Called by such a node from its draw, with the GL context current: the
    // engine's graphs draw once per frame (the first call), and the outputs
    // are read again (textures are rendered there).
    void drawMorphEngine(const ofxOceanodeTimelineSequence& sequence);
    // Called by such a node on its update, once its inputs are written: the
    // engine updates there (once per frame, the first call), so what the
    // node's inputs hold reaches the sources in the same frame. A timeline
    // no node points at is updated by the frame pass instead.
    void updateMorphEngine(const ofxOceanodeTimelineSequence& sequence);
    // The canvases of every engine's live graphs (one, or the two of a
    // transition), for the host's time system: their phasors and time
    // generators run with the patch's.
    void forEachMorphGraph(const std::function<void(ofxOceanodeContainer&)>& visit);
    // Called on the host's draw, before the nodes': every engine not drawn
    // yet this frame draws (a timeline no Timeline node points at too).
    void drawMorphEngines();
    // Something a Macro Morphing Track refused, said where no editor is at
    // hand (a node's menu): the next editor drawn shows it.
    void reportMorphError(const std::string& message);
    std::string takeMorphError();
    // ---- Macro Morphing Track: its sources' own timelines ----
    // Every graph built from a source's folder plays the same timelines, kept
    // here from the first load on (a source document): edits are heard at
    // once, outlive the graph (rebuilt each time the source comes to play)
    // and reach the folder only with saveMorphSource.
    // The timelines of the track's sources that are live now (the ones its
    // clips place), each with its source's id: the rows the track unfolds.
    std::vector<std::pair<ofxOceanodeTimelineSequence*, std::string>> morphLiveTimelines(
        const ofxOceanodeTimelineSequence& host, const ofxOceanodeTimelineTrack& track);
    // A source's patch, in a canvas tab of its own (the tab of the Macro its
    // graph runs in). Only while the source plays alone: a transition closes
    // it, and it goes with the graph when the source stops playing. What is
    // changed there lasts while the source plays; it is not saved.
    bool morphSourceAlone(const ofxOceanodeTimelineSequence& host, const std::string& sourceId) const;
    // Two sources are live on the track (a crossfade, or one loaded ahead).
    bool morphInTransition(const ofxOceanodeTimelineSequence& host) const;
    bool openMorphSourceCanvas(const ofxOceanodeTimelineSequence& host, const std::string& sourceId);
    // The source's patch was opened on the graph playing now, so it may have
    // been changed: saveMorphSource then writes the patch too.
    bool morphSourcePatchOpened(const ofxOceanodeTimelineSequence& host, const std::string& sourceId) const;
    // ...and was changed there by hand since it was opened or last saved: a
    // value on a node's controls, or a canvas gesture (nodes, cables), the
    // Macros inside it included.
    // (Looked at a few times a second; exact: now.)
    bool morphSourcePatchDirty(const ofxOceanodeTimelineSequence& host, const std::string& sourceId, bool exact = false) const;
    // Every source with changes not written to its folder, by name (its
    // timelines, its patch), for the host's "Save changes?" dialog; and
    // writing them all. A patch can only be written while its source plays alone.
    std::vector<std::string> morphUnsavedSources();
    bool saveMorphUnsavedSources(std::string& error);
    // The track's sources that have clips and are not live now, in the order
    // of their first clips: shown under the live ones, read-only.
    std::vector<ofxOceanodeTimelineMorphIdleSource> morphIdleSources(const ofxOceanodeTimelineSequence& host,
                                                                     const ofxOceanodeTimelineTrack& track);
    // Whether a source's timelines differ from what its folder holds
    // (looked at a few times a second; exact: now).
    bool morphSourceDirty(const ofxOceanodeTimelineSequence& host, const std::string& sourceId, bool exact = false);
    // Writes a source's timelines into its folder (the file they were read
    // from). When its patch was opened on the graph playing now and it plays
    // alone, the patch is written as well, as the preset it is: its nodes as
    // they are now, their cables, and the nodes kept out of the graph as the
    // folder had them. False, with the reason.
    bool saveMorphSource(const ofxOceanodeTimelineSequence& host, const std::string& sourceId, std::string& error);

    // ---- Macro tracks: clips that play a macro canvas's timeline ----
    // (Made by createTimelineTrack below, with the timeline placed.)
    // A clip on a macro track. A content length of 0 uses one pass of what
    // the track plays (macroPassLength). It plays the pattern the placed
    // timeline shows when that timeline uses more than one, else follows it
    // (placedPattern -1).
    std::string createMacroClip(const std::string& trackId, double startBeat, double durationBeats = 0.0);
    std::string createMacroClip(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                double startBeat, double durationBeats = 0.0);
    // The timeline a timeline track of `host` plays (nullptr: gone).
    ofxOceanodeTimelineSequence* placedTimeline(const ofxOceanodeTimelineSequence& host,
                                                const ofxOceanodeTimelineTrack& track);
    // The timelines a timeline track's clips play: the one it places, then
    // (a macro placed as a whole) the timelines of that macro no track
    // places, carried with it. Empty when the placed one is gone.
    std::vector<ofxOceanodeTimelineSequence*> carriedTimelines(const ofxOceanodeTimelineSequence& host,
                                                               const ofxOceanodeTimelineTrack& track);
    // A track of `host` whose clips play the timeline `placed`: one of the
    // same canvas or of a canvas inside it, never one that (through its own
    // timeline tracks) plays host. Its id, empty when refused.
    std::string createTimelineTrack(ofxOceanodeTimelineSequence& host, const TimelineRef& placed);
    // The name of a track placing a timeline of the macro whose canvas this
    // is: "MT:" and the title the macro's node shows in its header (its
    // local name, or the library Macro's; without one, the canvas's last step).
    std::string macroTrackName(const std::string& canvas) const;
    // Gives the macro tracks of `host` still named that way ("MT:...") the
    // current name of their macro, and their clips named after the track
    // with them. A track renamed by hand is left alone. True: one changed.
    bool syncMacroTrackNames(ofxOceanodeTimelineSequence& host);
    // A timeline clip whose speed was changed (a Stretch edit, Cmd+drag on its
    // right edge): its timeline at its natural speed again, as many repeats
    // as it had (a one-shot fitted to the clip goes back to its own length).
    bool isClipStretched(const ofxOceanodeTimelineClip& clip) const;
    bool restoreClipLength(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId);
    // Whether `from`, through its timeline tracks, plays `target` (or is it).
    bool timelineReaches(const TimelineRef& from, const TimelineRef& target);
    // The live container of the macro a macro track plays (nullptr: gone).
    ofxOceanodeContainer* findMacroContainer(const ofxOceanodeTimelineSequence& sequence,
                                             const ofxOceanodeTimelineTrack& track) const;
    // One pass of a macro timeline: the end of its last clip, at least a bar
    // of its own meter.
    double macroTimelineLength(const ofxOceanodeTimelineSequence& macroSequence) const;
    // ...of one of its patterns (-1: the one it is on).
    double macroTimelineLength(const ofxOceanodeTimelineSequence& macroSequence, int pattern) const;
    // One pass of what a timeline track's clips play: the longest of those
    // timelines (carriedTimelines), a bar of the host when there is none.
    // pattern: the placed timeline's pattern a clip plays (-1: the one it is on).
    double macroPassLength(const ofxOceanodeTimelineSequence& host, const ofxOceanodeTimelineTrack& track, int pattern = -1);
    // Gives a macro clip that pass (of its pattern) as its content length.
    // One lasting a whole number of passes is resized to as many. False:
    // not a macro clip.
    bool fitMacroClipToPass(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId);
    // The pattern a timeline clip plays (placedPattern), its content length
    // fitted to that pattern's pass as fitMacroClipToPass does. False: not a
    // timeline clip, or no change.
    bool setPlacedPattern(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                          int pattern);
    // ---- Arrangements: timelines placing a pattern timeline, clip by clip ----
    // A new timeline on the same canvas ("<name> Song") with a track placing
    // `patterns` and one clip per pattern it uses, in order, one pass each.
    // {} when it cannot place it.
    TimelineRef makeArrangement(const TimelineRef& patterns);
    // The clips of a timeline track of `host` written out into a new pattern
    // of the timeline they place (the one after its last): each clip's
    // pattern, pass by pass, cut at the clip's end, as it plays. Clips that
    // are reversed, stretched or start their content from an offset are
    // left out (counted in `skipped`). The new pattern (-1: nothing written).
    int printArrangement(ofxOceanodeTimelineSequence& host, const std::string& trackId, int* skipped = nullptr);
    // A timeline's beats per bar: the global meter for the root canvas's
    // default timeline while it is linked to the global transport, else its own.
    double beatsPerBarOf(const ofxOceanodeTimelineSequence& sequence) const;
    // A macro timeline as a reversed macro clip plays it: mirrored over one
    // pass (macroTimelineLength of the original).
    ofxOceanodeTimelineSequence reversedMacroTimeline(const ofxOceanodeTimelineSequence& macroSequence) const;

    // Where the main playhead is in this macro's timeline, through the macro
    // clip playing that macro there (repeat, tempo, offset). False when no
    // clip plays it at the playhead (or its macro track is silent).
    bool macroPlayheadBeat(const ofxOceanodeContainer& macroContainer, double& beat);

    // Plays a clip backwards at the same speed, in place: automation clips
    // get their content mirrored, macro clips play their macro's timeline
    // backwards, Wave clips toggle Reverse.
    bool reverseClip(const std::string& trackId, const std::string& clipId);
    bool reverseClip(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId);

    // ---- Encapsulation (nodes moved into a new macro) ----
    // Paths old -> new, absolute: every timeline (main and each macro's)
    // follows. Returns the bindings changed.
    int retargetAllParameterPaths(const std::map<std::string, std::string>& oldToNew);
    // Nodes of `canvas` were encapsulated into macroContainer's macro. Paths
    // follow; with moveIntoMacro, the tracks of the canvas's timeline that
    // drive only those nodes move into the macro's own timeline, and a macro
    // track with one clip plays it in their place. Returns what undo and
    // redo need (replayParameterMove).
    ofJson encapsulateParameters(ofxOceanodeContainer& canvas, ofxOceanodeContainer& macroContainer,
                                 const std::map<std::string, std::string>& oldToNew, bool moveIntoMacro);
    void replayParameterMove(ofxOceanodeContainer& canvas, ofxOceanodeContainer* macroContainer,
                             const std::map<std::string, std::string>& oldToNew, const ofJson& record, bool backwards);
    // Every parameter any timeline drives.
    void collectBoundParameters(std::unordered_set<ofxOceanodeAbstractParameter*>& result) const;
    // The parameters Global Tracks move: those whose value differs between
    // the keyframes of a clip. Not bindings (they stay hand-editable); a
    // MacroMixer morph asks, to leave them to the track.
    void collectGlobalDrivenParameters(std::unordered_set<ofxOceanodeAbstractParameter*>& result) const;
    // Drops the parameter's bindings from every timeline (a node going away).
    void removeBindingsOf(ofxOceanodeAbstractParameter& parameter);

    // ---- Macro canvases: each macro's timelines ----
    // The timelines of the macro owning this container (an empty list on
    // first use, their paths relative to the macro); nullptr when no macro
    // owns it. Copies of a library macro share one list; a local macro owns
    // its own.
    ofxOceanodeTimelineCanvas* getMacroTimelines(ofxOceanodeContainer& macroContainer);
    // How the editor names the macro: its title, else its canvas id.
    std::string getMacroSequenceLabel(ofxOceanodeContainer& macroContainer) const;
    // The macro whose canvas this is comes from the Macro library (a "global"
    // Macro, not a local one).
    bool macroIsGlobal(ofxOceanodeContainer& macroContainer) const;
    // Writes that Macro back to the library as it is now, its timelines
    // included (what its node's own save does). False: local, or not found.
    bool saveGlobalMacro(ofxOceanodeContainer& macroContainer);
    // Called with the macro's own preset or library folder (sequence.json).
    void loadMacroSequence(ofxOceanodeContainer& macroContainer, const std::string& folder);
    // Before a loadMacroSequence of that folder that should not wait for the
    // disk (a Macro Morphing Track's morph prepared ahead): a track's source
    // gets its document now, read and parsed; any other folder has its file
    // read once, so the load finds it in the system's cache.
    void prepareMacroSequence(const std::string& folder);
    bool saveMacroSequence(const ofxOceanodeContainer& macroContainer, const std::string& folder) const;
    // False once the timeline is gone, or its macro (an editor scope then closes).
    bool isLiveSequence(const ofxOceanodeTimelineSequence& sequence) const;
    // A sequence's own data as JSON (its id, "tracks", "clipGroups",
    // "play"), and back (the sequence keeps its id and canvas).
    ofJson sequenceToJson(const ofxOceanodeTimelineSequence& sequence) const;
    void sequenceFromJson(ofxOceanodeTimelineSequence& sequence, const ofJson& json);
    // Undo per timeline (each keeps its own history), and the global
    // transport's settings (markers, tempo lane, loop, meter...) apart.
    void beginTimelineEdit(const ofxOceanodeTimelineSequence& sequence);
    // True when the edit changed something (an undo step was recorded).
    bool endTimelineEdit(const ofxOceanodeTimelineSequence& sequence);
    // Whether an edit is open on it (begun, not closed yet).
    bool timelineEditOpen(const ofxOceanodeTimelineSequence& sequence) const;
    // Closes the open edit into the last step instead of a step of its own:
    // for what an edit implies, found an update later (Follow notes placed
    // in the harmony, an arp re-rendered from it). A step of its own would
    // be undone alone and made again at the next update: undo could never
    // get past the edit. (A step of its own when there is nothing to fold
    // into, something to redo, or a patch part.)
    bool foldTimelineEdit(const ofxOceanodeTimelineSequence& sequence);
    bool undoTimelineEdit(ofxOceanodeTimelineSequence& sequence);
    bool redoTimelineEdit(ofxOceanodeTimelineSequence& sequence);
    bool canUndoTimelineEdit(const ofxOceanodeTimelineSequence& sequence) const;
    bool canRedoTimelineEdit(const ofxOceanodeTimelineSequence& sequence) const;
    // A canvas to show in the editor (a macro's timelines, from its node
    // menu), picked up by the editor.
    void requestMacroScope(ofxOceanodeContainer& macroContainer) { pendingMacroScope = &macroContainer; }
    ofxOceanodeContainer* consumeMacroScopeRequest() { auto* requested = pendingMacroScope; pendingMacroScope = nullptr; return requested; }
    // Any timeline to show in the editor (picked up like the above).
    void requestTimelineScope(const TimelineRef& ref) { pendingTimelineScope = ref; timelineScopeRequested = true; }
    bool consumeTimelineScopeRequest(TimelineRef& ref) {
        if(!timelineScopeRequested) return false;
        timelineScopeRequested = false;
        ref = pendingTimelineScope;
        return true;
    }
    // Every new timeline goes through the editor's New Timeline dialog (its
    // name, colour and owner canvas), picked up like the above.
    struct NewTimelineRequest {
        std::string canvas;                  // the owner preselected ("" the root)
        std::vector<std::string> canvases;   // the owners offered; empty: every canvas
        ofxOceanodeAbstractParameter* parameter = nullptr; // put on its first track
        TimelineRef duplicateOf;             // a copy of this one (its canvas only)
        bool duplicate = false;
        int window = 0;                      // the Timeline window to show it in
    };
    void requestNewTimeline(const NewTimelineRequest& request) { pendingNewTimeline = request; newTimelineRequested = true; }
    bool consumeNewTimelineRequest(NewTimelineRequest& request) {
        if(!newTimelineRequested) return false;
        newTimelineRequested = false;
        request = pendingNewTimeline;
        return true;
    }
    // ---- The automation of copied nodes ----
    // Nodes of `canvas` were copied to the clipboard folder: the tracks
    // driving them, of that canvas's timelines and of the ones around it,
    // are saved beside them (clipboardTimelines.json; no track, no file),
    // their paths relative to the canvas, with the preset they come from.
    void saveClipboardAutomation(ofxOceanodeContainer& canvas, const std::vector<ofxOceanodeNode*>& nodes,
                                 const std::string& folder);
    // What a paste into another preset can bring along: one new timeline
    // per copied one, on the canvas pasted into, picked up by the editor,
    // which asks first.
    struct ClipboardPasteRequest {
        std::string canvas;                         // pasted into ("" the root)
        ofJson timelines;                           // [{"name", "sequence"}]
        std::map<std::string, std::string> paths;   // as copied -> as pasted, relative to the canvas
        std::vector<std::string> names;             // the timelines' names
        int tracks = 0;                             // how many tracks they hold
    };
    // The user pasted the clipboard folder's nodes into `canvas` (oldToNew:
    // their parameters' paths as copied -> now, absolute). Asks for the
    // dialog when the folder holds automation copied from another preset.
    void offerClipboardAutomation(ofxOceanodeContainer& canvas, const std::string& folder,
                                  const std::map<std::string, std::string>& oldToNew);
    bool consumeClipboardPasteRequest(ClipboardPasteRequest& request) {
        if(!clipboardPasteRequested) return false;
        clipboardPasteRequested = false;
        request = std::move(pendingClipboardPaste);
        pendingClipboardPaste = {};
        return true;
    }
    // Makes the timelines of a request, driving the pasted nodes only.
    std::vector<TimelineRef> pasteClipboardAutomation(const ClipboardPasteRequest& request);
    // What tells one preset from another: its path, or, never saved, this run.
    static std::string clipboardPresetIdentity();
    // ---- Copied tracks and clips (any timeline to any other) ----
    // A copy by value, shared by every Timeline window: the timeline it came
    // from may be gone by the paste. Paths are kept as the copied timeline
    // has them and rebased onto the canvas pasted into.
    struct TrackClipboard {
        enum class Kind { None, Tracks, Clips };
        Kind kind = Kind::None;
        std::string canvas;  // the copied timeline's canvas ("" the root)
        std::string timeline; // ...and its id (a timeline track may not play the one it is in)
        // Tracks: each copied track (a folder followed by its contents).
        // Clips: the tracks the clips are on (their bindings and note
        // groups), holding only the copied clips.
        std::vector<ofxOceanodeTimelineTrack> tracks;
        std::vector<ofxOceanodeTimelineClipGroup> groups; // among the copied clips
        double firstBeat = 0.0; // Clips: where the earliest one starts
        int count = 0;          // tracks or clips copied
        int pattern = 0;        // the pattern they were copied from (tracks: of their clips)
    };
    // Copies tracks (a folder with its contents; never the Macro Morphing
    // Track: its sources belong to its timeline). Returns how many.
    int copyTracks(const ofxOceanodeTimelineSequence& sequence, const std::vector<std::string>& trackIds);
    // Copies clips with their tracks' targets (not a Macro Morphing Track's).
    int copyClips(const ofxOceanodeTimelineSequence& sequence,
                  const std::vector<std::pair<std::string, std::string>>& clips);
    const TrackClipboard& trackClipboard() const { return copied; }
    // True when the copied clips came from another pattern of this timeline
    // (pasted, they go back onto their own tracks: pasteClips' ontoOwnTracks).
    bool clipboardFromOtherPattern(const ofxOceanodeTimelineSequence& sequence) const;
    // Pastes the copied tracks after `afterTrackId` (in its folder; empty:
    // at the end), with their targets, clips, note groups and clip groups.
    // A track that cannot be in that timeline is left out (a second Global
    // Track, a timeline track playing the timeline itself or from another
    // canvas). Returns the new tracks' ids, the top-level ones first.
    std::vector<std::string> pasteTracks(ofxOceanodeTimelineSequence& sequence, const std::string& afterTrackId,
                                         std::string* skipped = nullptr);
    // Pastes the copied clips onto a track from `startBeat`, keeping their
    // spacing; the targets the track lacks are added to it. trackId empty:
    // onto new tracks (one per copied clip's track) at the end. A clip that
    // cannot go on that track (audio onto automation...) is left out.
    // Returns the new clips (track id, clip id). ontoOwnTracks: pasted into
    // the timeline they were copied from, each clip goes onto the track it
    // was copied from (trackId only for one that is gone): a copy between
    // patterns.
    std::vector<std::pair<std::string, std::string>> pasteClips(ofxOceanodeTimelineSequence& sequence,
        const std::string& trackId, double startBeat, std::string* skipped = nullptr, bool ontoOwnTracks = false);
    // A parameter's right-click "Add to Timeline": a new clip driving it on
    // a track of that timeline (a new track when trackId is empty), a new
    // lane driving it in one of the track's clips, or one more target of an
    // existing lane, set up in the editor's dialog, picked up like the above.
    struct ParameterClipRequest {
        enum class Kind { Clip, Lane, Target };
        TimelineRef timeline;
        std::string trackId;        // empty: a new track
        std::string parameterPath;  // as that timeline saves it
        Kind kind = Kind::Clip;
    };
    void requestParameterClip(const ParameterClipRequest& request) { pendingParameterClip = request; parameterClipRequested = true; }
    bool consumeParameterClipRequest(ParameterClipRequest& request) {
        if(!parameterClipRequested) return false;
        parameterClipRequested = false;
        request = pendingParameterClip;
        return true;
    }
    // Whether a request an editor handles (a parameter lane, a track rename,
    // a parameter clip, a piano roll setup) waits, and which timeline it
    // names ({}: none named): the controller picks the window to handle it.
    bool peekEditorRequest(TimelineRef& ref) const {
        if(!pendingParameterLanes.empty()) { ref = pendingParameterLanes.front().ref; return true; }
        if(!pendingTrackRenameId.empty()) { ref = pendingTrackRenameRef; return true; }
        if(parameterClipRequested) { ref = normalizedRef(pendingParameterClip.timeline); return true; }
        if(pendingNoteGroupSetupParameter != nullptr) { ref = pendingNoteGroupSetupRef; return true; }
        return false;
    }
    // Every canvas a timeline can belong to: the root (""), then each
    // macro's, at any depth.
    std::vector<std::string> allCanvases() const;

    // ---- Timelines by reference (TimelineRef), and independent players ----
    // The canvas's container (the root for ""), nullptr when gone.
    ofxOceanodeContainer* canvasContainer(const std::string& canvas) const;
    // A canvas's id as a reference names it ("" for the root).
    std::string canvasIdOf(const ofxOceanodeContainer& canvas) const;
    // A canvas's timelines: the root's, or a macro's (its entry made on first
    // use); nullptr when the canvas is unknown. findCanvasTimelines makes
    // nothing and walks no graph.
    ofxOceanodeTimelineCanvas* canvasTimelines(const std::string& canvas);
    ofxOceanodeTimelineCanvas* findCanvasTimelines(const std::string& canvas) const;
    // The timeline itself; nullptr when its canvas or id is unknown.
    ofxOceanodeTimelineSequence* timelineFor(const TimelineRef& ref);
    // The same, making no canvas entry.
    ofxOceanodeTimelineSequence* findTimeline(const TimelineRef& ref) const;
    bool timelineExists(const TimelineRef& ref) const { return findTimeline(ref) != nullptr; }
    // Where a sequence lives (false for a copy or an unknown one).
    bool refOf(const ofxOceanodeTimelineSequence& sequence, TimelineRef& ref) const;
    TimelineRef refForCanvas(const ofxOceanodeContainer& canvas, const std::string& timeline) const;
    // The name shown for a timeline: its own, else "Timeline N".
    std::string timelineName(const TimelineRef& ref) const;
    // The name a new timeline on a canvas would get.
    std::string suggestTimelineName(const std::string& canvas) const;
    // The time source id a node saves to follow it.
    static std::string timeSourceId(const TimelineRef& ref);
    // Every timeline there is: the root canvas's, then each macro's.
    std::vector<TimelineRef> allTimelines() const;
    // Every timeline of a canvas, in order.
    std::vector<TimelineRef> timelinesOfCanvas(const std::string& canvas);
    // A new timeline on a canvas (its id, "tl_N"), named, or "Timeline N".
    std::string createTimeline(const std::string& canvas, const std::string& name);
    // The same, as a reference ({} when the canvas is unknown).
    TimelineRef addTimeline(const std::string& canvas, const std::string& name);
    // Removes a timeline with its tracks (clips placing it elsewhere then
    // play nothing). Its id is never given to another.
    bool removeTimeline(const TimelineRef& ref);
    bool renameTimeline(const TimelineRef& ref, const std::string& name);
    // Copies a timeline as a new one on the same canvas (its id).
    std::string duplicateTimeline(const TimelineRef& ref, const std::string& name = std::string());

    // Where a timeline's transport comes from. Global: it is slaved to the
    // global transport (the root's: position, play state, tempo and loop),
    // the default. Free: its own transport on the shared clock, started,
    // stopped and seeked by itself, at its own tempo (the Free setting). A
    // timeline placed as clips in another is Dependent whatever its setting:
    // it plays where the clips place it, at that timeline's tempo; its own
    // transport previews it alone (at its host's tempo), and never plays the
    // host. A macro's default timeline playing free also becomes what the
    // macro's canvas plays to, so nodes inside it set to Auto follow it.
    enum class ClockSource { Global, Free, Dependent };
    ClockSource clockSourceOf(const TimelineRef& ref);
    // The same reference however the root canvas was spelled ("" for it).
    static TimelineRef normalizedRef(TimelineRef ref);
    // The Free setting (a dependent timeline keeps it for when it is unplaced).
    bool isFree(const TimelineRef& ref) const;
    void setFree(const TimelineRef& ref, bool free);
    // The first timeline whose timeline tracks place `ref` (false: none).
    bool placedBy(const TimelineRef& ref, TimelineRef& host);
    // The tempo a dependent timeline plays at on its own: its host's now.
    float hostBpmFor(const TimelineRef& ref);
    // Its transport: the root's while it is linked to the global transport,
    // its own when free or dependent; nullptr before its player runs.
    std::shared_ptr<ofxOceanodeTransport> transportFor(const TimelineRef& ref) const;
    // The pass a timeline plays now (its transport's loop pass and
    // generation, the session's salt): what a harmony drawn as it plays is
    // drawn for (theory::soundingAt). Stopped or unknown: pass 0.
    ofxOceanodeTimelinePlayContext playContextOf(const TimelineRef& ref) const;
    // Play, stop (pause, or back to the start) and seek it, at the next
    // beat or bar of its quantize setting when quantized (the root
    // timeline's grid while it plays, else the clock's). A timeline linked
    // to the global transport plays, stops and seeks that transport, at once.
    void playTimeline(const TimelineRef& ref, bool quantized = true);
    void stopTimeline(const TimelineRef& ref, bool rewind = false, bool quantized = true);
    void seekTimeline(const TimelineRef& ref, double beat);
    // Nodes inside a macro follow, as Auto, the macro clips playing one of
    // its timelines (one that does not play on its own): its beat
    // (restarting with each clip and repeat), its stretched tempo, playing
    // while a clip plays it. Off (the default): they follow the canvas
    // around it. At most one timeline of a canvas: setting it clears the
    // others. Saved with the timeline.
    bool nodesFollowClips(const TimelineRef& ref);
    void setNodesFollowClips(const TimelineRef& ref, bool follow);
    // The timeline of a canvas whose clips its nodes follow, if any.
    bool clipFollowTimeline(const std::string& canvas, TimelineRef& ref);
    // Where its playhead is: where the clip of a playing timeline places it
    // now when it is dependent (the host drives it, as a precomposition's
    // playhead follows its composition), else its own transport's beat
    // (false: no transport yet).
    bool timelinePlayheadBeat(const TimelineRef& ref, double& beat);
    // Where a clip of a playing timeline places it now (false: none does).
    bool placedPlayheadBeat(const TimelineRef& ref, double& beat);
    // Where the last clip that ended before the playhead left it (false:
    // none has ended yet).
    bool heldPlayheadBeat(const TimelineRef& ref, double& beat);
    // Timeline windows besides the main one: which timeline each shows.
    // Saved with the timeline; the editor opens and closes them.
    // A host's window (a MacroMixer's, on a source graph's timeline) carries
    // its host label: titled "(label)" after it, its ImGui id keyed on it
    // (so docking finds it again across activations), never saved.
    // Each window keeps its own zoom, scroll and column width, and its Right
    // edge tool (all saved with it).
    struct TimelineWindow {
        int id = 0; TimelineRef ref; std::string hostLabel; ofxOceanodeTimelineViewState view;
        ofxOceanodeTimelineEndEdit rightEdgeTool = ofxOceanodeTimelineEndEdit::Trim;
    };
    const std::vector<TimelineWindow>& getTimelineWindows() const { return timelineWindows; }
    TimelineWindow* findTimelineWindow(int id) {
        for(auto& window : timelineWindows) if(window.id == id) return &window;
        return nullptr;
    }
    // A window on this timeline (one a host opened last); nullptr: none.
    const TimelineWindow* windowShowing(const TimelineRef& ref) const;
    int openTimelineWindow(const TimelineRef& ref);
    void closeTimelineWindow(int id);
    // Opens (once) or closes every window on this timeline, for a host.
    void setHostedTimelineWindow(const TimelineRef& ref, bool open, const std::string& hostLabel);
    void setTimelineWindowRef(int id, const TimelineRef& ref);
    // A timeline's play settings (nullptr: unknown timeline).
    const ofxOceanodeTimelinePlaySettings* playSettings(const TimelineRef& ref);
    void setPlaySettings(const TimelineRef& ref, const ofxOceanodeTimelinePlaySettings& settings);
    // Patterns (ofxOceanodeTimelineSequence::pattern): the timeline's current
    // pattern, 0-based (-1: unknown timeline), and switching to another, at
    // once, playing or not: its tracks then hold that pattern's clips. Not an
    // edit (no undo step; undoing an edit made in another pattern goes back
    // to it). Saved with the timeline. False when nothing changed.
    int getPattern(const TimelineRef& ref);
    bool setPattern(const TimelineRef& ref, int pattern);
    bool setPattern(ofxOceanodeTimelineSequence& sequence, int pattern);
    // A timeline's own colour (its scope bar's tint), the main one's
    // included; false when it keeps its kind's colour.
    bool customTimelineColor(const TimelineRef& ref, ofColor& color);
    void setTimelineColor(const TimelineRef& ref, const ofColor& color);
    void resetTimelineColor(const TimelineRef& ref);

    // Resolves a sequence's binding paths (its base, else this timeline's root).
    ofxOceanodeTimelineResolver resolverFor(const ofxOceanodeTimelineSequence& sequence) const {
        return {sequence.base != nullptr ? sequence.base : container, container};
    }
    // A sequence's target, by the path it keeps, looked up from its
    // container (a target outside a macro from the root).
    ofxOceanodeAbstractParameter* findTarget(const ofxOceanodeContainer& base, const std::string& path) const;
    // The canvases a timeline can take targets from: its own first, then
    // each one above it up to the root.
    std::vector<ofxOceanodeContainer*> targetCanvases(const ofxOceanodeTimelineSequence& sequence) const;
    // The outside targets to save with `canvas` ("" the root): those of the
    // macro timelines below it whose parameters live in it, each under its
    // macro (canvas id below this one), timeline and track, with the lanes
    // that use it; and what `own` still keeps for a macro that holds another
    // definition now.
    ofJson outsideTargetsJson(const std::string& canvas, const ofxOceanodeTimelineCanvas& own) const;

    std::string addBinding(const std::string& trackId,
                          ofxOceanodeAbstractParameter& parameter,
                          ofxOceanodeTimelineAutomationMode mode = ofxOceanodeTimelineAutomationMode::Replace);
    std::string addBinding(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                          ofxOceanodeAbstractParameter& parameter,
                          ofxOceanodeTimelineAutomationMode mode = ofxOceanodeTimelineAutomationMode::Replace);
    // Publish the destination on demand, then route only this lane/role to it.
    bool bindClipTarget(const std::string& trackId, const std::string& clipId,
                        const std::string& laneId, const std::string& parameterPath,
                        ofxOceanodeTimelineTargetRole role = ofxOceanodeTimelineTargetRole::Lane);
    bool bindClipTarget(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                        const std::string& laneId, const std::string& parameterPath,
                        ofxOceanodeTimelineTargetRole role = ofxOceanodeTimelineTargetRole::Lane);
    bool renameTrack(const std::string& trackId, const std::string& requestedName);
    bool renameTrack(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& requestedName);
    // Parameter menus bind immediately, then let the controller choose the clip
    // from its current selection. Existing bindings can be used by another clip.
    // Each request names its timeline ({}: the one the editor shows).
    struct ParameterLaneRequest { TimelineRef ref; std::string trackId, bindingId; };
    bool requestParameterLane(const std::string& trackId, ofxOceanodeAbstractParameter& parameter);
    bool requestParameterLane(const TimelineRef& ref, const std::string& trackId, ofxOceanodeAbstractParameter& parameter);
    std::vector<ParameterLaneRequest> consumePendingParameterLanes() {
        std::vector<ParameterLaneRequest> requests;
        requests.swap(pendingParameterLanes);
        return requests;
    }
    void requestTrackRename(const std::string& trackId, bool isNewTrack = false);
    void requestTrackRename(const TimelineRef& ref, const std::string& trackId, bool isNewTrack = false);
    bool consumePendingTrackRename(std::string& trackId, bool* isNewTrack = nullptr, TimelineRef* ref = nullptr);
    bool isParameterBound(const ofxOceanodeAbstractParameter& parameter) const;
    bool getParameterTrackColor(const ofxOceanodeAbstractParameter& parameter, ofColor& color) const;
    bool isStepLaneCompatible(const ofxOceanodeAbstractParameter& parameter) const;
    bool removeBinding(const std::string& trackId, const std::string& bindingId);
    bool removeBinding(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& bindingId);
    // A parameter was renamed: the bindings that pointed at its old path now
    // point at the new one. All pairs apply at once (names swapped between two
    // parameters stay with their parameters). Returns the bindings changed.
    int retargetParameterPaths(const std::map<std::string, std::string>& oldToNew);
    int retargetParameterPaths(ofxOceanodeTimelineSequence& sequence, const std::map<std::string, std::string>& oldToNew);
    // Moves a parameter row within its track (newIndex is clamped). The order is saved.
    bool moveBinding(const std::string& trackId, const std::string& bindingId, int newIndex);
    bool moveBinding(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& bindingId, int newIndex);
    bool setBindingMode(const std::string& trackId, const std::string& bindingId, ofxOceanodeTimelineAutomationMode mode);
    bool setBindingMode(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& bindingId, ofxOceanodeTimelineAutomationMode mode);
    bool setBindingClamp(const std::string& trackId, const std::string& bindingId, bool clampToParameterRange);
    bool setBindingClamp(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& bindingId, bool clampToParameterRange);
    ofxOceanodeTimelineParameterBinding* getBinding(const std::string& trackId, const std::string& bindingId);
    ofxOceanodeTimelineParameterBinding* getBinding(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& bindingId);
    // Samples the current numeric parameter value(s) into a dedicated Curve
    // clip at timelineBeat. Numeric vectors use their first component as one
    // scalar curve which is broadcast back across the vector's current width.
    // An empty bindingId captures every compatible binding in the track;
    // otherwise only that binding is sampled. The clip expands in either
    // direction as needed. Returns the number of points set.
    int captureStateAsCurvePoints(const std::string& trackId,
                                  const std::string& bindingId,
                                  double timelineBeat);
    int captureStateAsCurvePoints(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                  const std::string& bindingId,
                                  double timelineBeat);
    // Reorders a track's bindings to the given id order (ids not listed keep
    // their relative order at the end). Note groups are kept together.
    bool setBindingOrder(const std::string& trackId, const std::vector<std::string>& orderedBindingIds);
    bool setBindingOrder(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::vector<std::string>& orderedBindingIds);

    // Note groups: a piano roll's pitch/gate/velocity parameters as one row.
    // A binding belongs to at most one group; assigning it to a group takes
    // it out of any other.
    std::string createNoteGroup(const std::string& trackId, const std::string& name,
                                const std::string& pitchBindingId, const std::string& gateBindingId,
                                const std::string& velocityBindingId);
    std::string createNoteGroup(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& name,
                                const std::string& pitchBindingId, const std::string& gateBindingId,
                                const std::string& velocityBindingId);
    bool setNoteGroupRoles(const std::string& trackId, const std::string& groupId,
                           const std::string& pitchBindingId, const std::string& gateBindingId,
                           const std::string& velocityBindingId);
    bool setNoteGroupRoles(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& groupId,
                           const std::string& pitchBindingId, const std::string& gateBindingId,
                           const std::string& velocityBindingId);
    // A kit's Duration input (Drum Grid lanes of the group write it).
    bool setNoteGroupDuration(const std::string& trackId, const std::string& groupId,
                              const std::string& durationBindingId);
    // A kit's Filter input (Drum Grid lanes of the group write it).
    bool setNoteGroupFilter(const std::string& trackId, const std::string& groupId,
                            const std::string& filterBindingId);
    // A kit's Stutter input (Drum Grid lanes of the group write it).
    bool setNoteGroupStutter(const std::string& trackId, const std::string& groupId,
                             const std::string& stutterBindingId);
    bool renameNoteGroup(const std::string& trackId, const std::string& groupId, const std::string& name);
    // The same on a given timeline (the one an editor shows, which is not
    // always the edit target).
    bool setNoteGroupDuration(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& groupId,
                              const std::string& durationBindingId);
    bool setNoteGroupFilter(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& groupId,
                            const std::string& filterBindingId);
    bool setNoteGroupStutter(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& groupId,
                             const std::string& stutterBindingId);
    bool renameNoteGroup(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& groupId, const std::string& name);
    // removeBindings: also remove the member parameters from the timeline;
    // otherwise they become ordinary rows again.
    bool removeNoteGroup(const std::string& trackId, const std::string& groupId, bool removeBindings);
    bool removeNoteGroup(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& groupId, bool removeBindings);
    // 0 = automatic (see ofxOceanodeTimelineNoteGroup::voices).
    bool setNoteGroupVoices(const std::string& trackId, const std::string& groupId, int voices);
    bool setNoteGroupVoices(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& groupId, int voices);
    ofxOceanodeTimelineNoteGroup* getNoteGroup(const std::string& trackId, const std::string& groupId);
    ofxOceanodeTimelineNoteGroup* getNoteGroup(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& groupId);
    static const ofxOceanodeTimelineNoteGroup* findNoteGroupForBinding(const ofxOceanodeTimelineTrack& track,
                                                                        const std::string& bindingId);
    // Creates a clip with one piano-roll lane driving the group's roles; the
    // key range follows the pitch parameter's range when it is a note range.
    // laneType DrumGrid: a Drum Grid lane instead, one row per kit slot of
    // the instrument (named from its rowNames).
    std::string createNoteGroupClip(const std::string& trackId, const std::string& groupId,
                                    const std::string& requestedName, double startBeat, double durationBeats,
                                    std::string* laneIdOut = nullptr,
                                    ofxOceanodeTimelineLaneType laneType = ofxOceanodeTimelineLaneType::PianoRoll);
    std::string createNoteGroupClip(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& groupId,
                                    const std::string& requestedName, double startBeat, double durationBeats,
                                    std::string* laneIdOut = nullptr,
                                    ofxOceanodeTimelineLaneType laneType = ofxOceanodeTimelineLaneType::PianoRoll);
    // The instrument a note-role lane plays (its Gate's or Pitch's node):
    // its voice count and kit slot names. False when it plays no instrument.
    // colors (optional): its kit slot colours (rowColors), see
    // ofxOceanodeTimelineDrumGrid::rowColor.
    // instrument (optional): all it reports (row waveforms, Filter / Stutter inputs).
    bool drumGridInstrument(const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineLane& lane,
                            int& voices, std::vector<std::string>& names, bool* kit = nullptr,
                            std::vector<ofColor>* colors = nullptr,
                            ofxOceanodeTimelineInstrument* instrument = nullptr) const;
    // A Chords lane: a Multi Gate lane whose first target is a chord bank's
    // gate (see ofxOceanodeTimelineChordInstrument). False for any other lane.
    bool chordLaneInstrument(const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineLane& lane,
                             ofxOceanodeTimelineInstrument* instrument = nullptr) const;
    // The same for a note group's roles (the id overload: a track of the
    // edit target's).
    bool noteGroupInstrument(const std::string& trackId, const std::string& groupId,
                             int& voices, bool& kit, std::vector<std::string>* names = nullptr) const;
    bool noteGroupInstrument(const ofxOceanodeTimelineTrack& track, const std::string& groupId,
                             int& voices, bool& kit, std::vector<std::string>* names = nullptr) const;
    // "Add to Timeline as Piano Roll..." from a parameter's right-click menu:
    // queued here, shown by the timeline controller (like track renames).
    void requestNoteGroupSetup(ofxOceanodeAbstractParameter* parameter) { requestNoteGroupSetup(TimelineRef{}, parameter); }
    void requestNoteGroupSetup(const TimelineRef& ref, ofxOceanodeAbstractParameter* parameter) {
        pendingNoteGroupSetupParameter = parameter;
        pendingNoteGroupSetupRef = normalizedRef(ref);
    }
    ofxOceanodeAbstractParameter* consumePendingNoteGroupSetup(TimelineRef* ref = nullptr) {
        auto* parameter = pendingNoteGroupSetupParameter;
        if(ref != nullptr) *ref = pendingNoteGroupSetupRef;
        pendingNoteGroupSetupParameter = nullptr;
        pendingNoteGroupSetupRef = {};
        return parameter;
    }

    // ---- Channel tracks (ofxOceanodeTimelineAudioGraph.h) ----
    // A new track playing `instrument` through a note group, with a first
    // clip of clipBeats at clipStart: what "Add to Timeline as Instrument..."
    // makes for a new track, without its dialog. A kit gets a Drum Grid, the
    // rest a Piano Roll. Empty when the instrument has neither gate nor pitch.
    std::string createInstrumentTrack(ofxOceanodeTimelineSequence& sequence, const std::string& name,
                                      const ofxOceanodeTimelineInstrument& instrument,
                                      double clipStart, double clipBeats,
                                      std::string* clipIdOut = nullptr, std::string* laneIdOut = nullptr);
    // "+ Track > Instrument": the provider builds the patch at the next
    // update (never while a canvas draws), then the track is made.
    void requestChannel(const TimelineRef& ref, const std::string& model, const std::string& name,
                        const ofColor& color, double clipStart);
    // A new Wave track of `ref` gets a node and a mixer strip of its own (at
    // the next update), unless a node already plays it.
    void requestWaveChannel(const TimelineRef& ref, const std::string& trackId);
    // What a request made (or why it failed), for the editor to show.
    struct CreatedChannel { TimelineRef ref; std::string trackId, clipId, laneId, error; };
    bool consumeCreatedChannel(CreatedChannel& out) {
        if(createdChannels.empty()) return false;
        out = std::move(createdChannels.front());
        createdChannels.pop_front();
        return true;
    }
    // Runs the queued requests. Called by the root's update.
    void serviceChannelRequests();
    // The channel's instrument node; nullptr for an ordinary track or a gone node.
    ofxOceanodeNodeModel* channelNode(const ofxOceanodeTimelineTrack& track) const;
    // The mixer a channel's node plays into and its strip there (nullptr, -1:
    // none), as the provider finds them following the patch; kept for the
    // frame (channelNode too), forgotten when the patch changes.
    ofxOceanodeNodeModel* channelMixerOf(ofxOceanodeNodeModel& node) const { return channelLink(node).first; }
    int channelStripOf(ofxOceanodeNodeModel& node) const { return channelLink(node).second; }
    // Forget what the frame's lookups kept (after changing the patch or strips).
    void forgetChannelMemo() {
        channelMemo.frame = ~uint64_t(0);
        channelMemo.nodes.clear();
        channelMemo.links.clear();
    }
    // The channel's mixer strip takes the track's name and colour (after a
    // rename or a colour change), at the next update: strips rename node
    // parameters, never while a GUI draws them. Nothing for an ordinary track.
    void syncChannelStrip(const ofxOceanodeTimelineTrack& track);
    // Effects of a chain (the track graph), by the node's escaped name
    // in its canvas: a node of `model` inserted right after `node`, or
    // `node` itself removed. At the next update, as a channel is made.
    void requestInsertEffect(ofxOceanodeNodeModel& after, const std::string& model);
    void requestRemoveEffect(ofxOceanodeNodeModel& effect);
    // The project's channel count applied to every channel track's graph (its
    // synth, effects and mixer), at the next update. Whether any track is one.
    void requestChannelWidth(int channels) { pendingChannelWidth = std::clamp(channels, 1, 64); }
    bool hasChannelTracks() const;
    void requestMoveEffect(ofxOceanodeNodeModel& effect, ofxOceanodeNodeModel& after);
    // `node` (a synth or an effect) replaced by a node of `model` (shown as
    // `label`): the bindings and automation on it follow to the new node, a
    // channel track that played it plays the new one, and a track named
    // after the old instrument takes the new one's name.
    void requestReplaceNode(ofxOceanodeNodeModel& node, const std::string& model, const std::string& label);

    // ---- Macro controls: a channel track's graph is a macro of its own ----
    // The macro whose canvas `canvas` is; nullptr for the root (or none).
    ofxOceanodeNodeMacro* macroAround(const ofxOceanodeContainer* canvas) const;
    // The macro holding `track`'s graph (its synth and effects); nullptr when
    // they sit loose in the Song macro beside its mixer (a track made before
    // tracks had macros), or for an ordinary track.
    ofxOceanodeNodeMacro* trackMacro(const ofxOceanodeTimelineTrack& track) const;
    // A macro control: a router inside the track's macro that a hand sets
    // (a number, a switch, a list; not the notes' pins, N Chan nor the audio),
    // its pin on the macro, and what it drives inside (empty: nothing now,
    // e.g. its effect was removed). In the macro's router order.
    struct MacroControl {
        ofxOceanodeAbstractParameter* pin = nullptr;
        abstractRouter* router = nullptr;
        std::vector<ofxOceanodeAbstractParameter*> drives;
    };
    std::vector<MacroControl> macroControls(ofxOceanodeNodeMacro& macro) const;
    // Names a macro control can't take: what the channel code reads as the
    // notes' pins, the channel count or the audio out.
    static bool reservedControlName(const std::string& name);
    // At the next update, as a channel is made. `parameter` of a node in
    // `trackId`'s graph becomes a macro control: a router of its type in the
    // track's macro, with its name, value and range, cabled to it; its
    // automation moves to the new pin. A graph still loose in the Song is
    // first wrapped into a macro of its own.
    void requestMacroControl(const TimelineRef& ref, const std::string& trackId, ofxOceanodeAbstractParameter& parameter);
    // A macro control (its pin) renamed (automation follows), or removed:
    // what it drove keeps its value and takes its automation back.
    void requestRenameMacroControl(ofxOceanodeAbstractParameter& pin, const std::string& name);
    void requestRemoveMacroControl(ofxOceanodeAbstractParameter& pin);
    // At the next update: the track's macro gets the chance controls it lacks
    // (Chance, Level Chance, Relation, Clip Chance: routers 0..1 at 1, cabled to nothing;
    // the timeline reads them, see ofxOceanodeTimelineChanceControls.h). A
    // graph still loose in the Song is first wrapped into a macro.
    void requestChanceControls(const TimelineRef& ref, const std::string& trackId);
    // Whether a macro control (by its name) is one the timeline reads.
    static bool isChanceControlName(const std::string& name);
    // A channel track's chance control (a knob on its Macro pad, by its name:
    // ofxOceanodeTimelineChanceControls::kChance...), read and set from the
    // Chance tab. False: the track has no such knob.
    bool trackChanceControl(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const char* name, float& value) const;
    // The parameter behind a track's chance control (its macro's pin), for the automation menu; nullptr: none.
    ofxOceanodeAbstractParameter* trackChanceParameter(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const char* name) const;
    // The Dialogue's live knobs: a float router named "Density" (0..2) or "Silence" (0..1) in the timeline's own
    // canvas multiplies the Density's Amount or the Silence's Chance. Its Value parameter (nullptr: no such
    // router), and a request to make one (at 1: nothing changes until it is turned, cabled or automated).
    ofxOceanodeAbstractParameter* dialogueKnob(const ofxOceanodeTimelineSequence& sequence, const char* name) const;
    void requestDialogueKnob(const TimelineRef& ref, const char* name);
    bool setTrackChanceControl(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const char* name, float value);
    // The track's macro saved to the Macro library as `name` (in
    // Macros/AUDIO), with Oceanode's own macro saving: its routers become
    // the saved macro's pins, and the track's macro then uses that library
    // macro. A loose graph is wrapped first. overwrite: replace one there.
    void requestSaveTrackMacro(const TimelineRef& ref, const std::string& trackId, const std::string& name, bool overwrite);
    // A channel track whose graph is loose in its canvas (adopted from a
    // hand-made patch): the graph goes into a macro of its own, and an
    // instrument the timeline played directly gets its notes through a node
    // beside the macro (the audio provider's feedNotesThroughNode), as a
    // track made here has them. Nothing to do: nothing happens.
    void requestWrapTrack(const TimelineRef& ref, const std::string& trackId);
    // Where requestSaveTrackMacro writes `name`.
    static std::string trackMacroLibraryPath(const std::string& name);
    // Delete track for a channel track: its graph and its mixer strip go
    // too. Duplicate track: a new identical graph on a new strip, the copy's
    // automation pointing at it. At the next update; each is one undo step
    // (timeline, canvas and strips together). Other tracks: as before.
    void requestDeleteChannelTrack(const TimelineRef& ref, const std::string& trackId);
    // Selection between a timeline and its mixers: `selected`'s strip is
    // outlined in its mixer's window (when `highlight`), and a track strip
    // clicked there gives back its track's id (empty: none).
    std::string syncStripSelection(ofxOceanodeTimelineSequence& sequence, const std::string& selected, bool highlight);
    // A node patched by hand, whose sound reaches a mixer strip, as a channel
    // track ("Add to Timeline as Channel"): an instrument track playing it
    // (as "as Instrument" makes, without its dialog), its strip named after
    // it. The new track's id; empty with `error`.
    // `route`: a node whose sound reaches no strip is first routed to a new
    // strip of a Mixer Pro in its canvas (the provider's routeToMixer), in
    // the same undo step.
    std::string adoptChannel(const TimelineRef& ref, ofxOceanodeNodeModel& node, std::string& error, bool route = false);
    // adoptChannel at the next update (from a menu drawn inside the canvas:
    // its patch changes wait). A failure goes to consumeChannelError.
    void requestAdoptChannel(const TimelineRef& ref, ofxOceanodeNodeModel& node, bool route);
    // Whether `node` can be adopted (its sound reaches a mixer strip).
    bool canAdoptChannel(ofxOceanodeNodeModel& node) const;
    // Whether it could be with `route` (it takes notes, reaches no strip yet
    // and has an audio out to route).
    bool canRouteChannel(ofxOceanodeNodeModel& node) const;
    // A plain instrument track made a channel track (its instrument's sound
    // reaches a mixer strip: its graph shows, its strip follows it), or a
    // channel track made plain again (its nodes stay). One timeline step.
    bool setChannelTrack(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, bool channel, std::string& error);
    // ---- Harmony track (docs/harmony-track-design.md) ----
    // Every Global Pitch node of the patch: its key (as harmony.followers
    // keeps it: "canvas::Node_1") and a name to show.
    std::vector<std::pair<std::string, std::string>> globalPitchNodes() const;
    // The followers of each timeline's harmony take the key's or chord's
    // scale at its playhead (Scale Root and Scale), when it changes. Called
    // by the root update.
    void applyHarmonyFollowers();
    // Following piano lanes (pianoHarmony 3): a note whose pitch was edited
    // takes its new place in the harmony; the others take the pitch their
    // place has in the harmony now. The changes (none: nothing to do);
    // `apply` false only counts them. The root update runs it for every
    // timeline, in a timeline edit when anything changes.
    int reharmonize(ofxOceanodeTimelineSequence& sequence, bool apply = true);
    // The piano roll tools (the Arp) keep their lanes' notes in step with
    // what they derive them from (the Harmony track's chords...) whether or
    // not a roll shows the lane: each tool's refresh on every lane it is on.
    // In a timeline edit when anything changes; the lanes changed. Run by the
    // root update, and by the Harmony row after its edits (the same step).
    int refreshPianoTools(ofxOceanodeTimelineSequence& sequence);
    // Plays `pitches` on `trackId`'s instrument for `seconds` (a chord heard
    // when clicked on the Harmony track), as the keyboard would.
    void audition(const TimelineRef& ref, const std::string& trackId, const std::vector<int>& pitches, float seconds = 0.8f);
    // A clip on `trackId` (an instrument track) playing the harmony from
    // `from` to `to`: its chords voiced (a pad) or its bass notes (a bass
    // line), the lane following the harmony so it moves with the chords.
    // The new clip's id; empty when nothing to play.
    std::string fillFromHarmony(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, double from, double to, bool bass);

    // ---- Live input: a keyboard plays and records channel tracks ----
    // A note played now, from any thread. With MIDI in the app, every input
    // port of the root canvas pushes its notes here by itself.
    void pushLiveNote(const ofxOceanodeTimelineLiveNote& note) { liveQueue->push(note); }
    // The track the keyboard plays while no track is armed: the editor's
    // selected channel track (an empty id: none).
    void setLiveTrack(const TimelineRef& ref, const std::string& trackId);
    // Record arm (not saved). Armed tracks play the keyboard (all of them,
    // whatever is selected) and record it while Record is on and their
    // timeline plays.
    bool isTrackArmed(const TimelineRef& ref, const std::string& trackId) const;
    void setTrackArmed(const TimelineRef& ref, const std::string& trackId, bool armed);
    bool anyTrackArmed() const { return !armedTracks.empty(); }
    // Record: armed tracks capture what is played while their timeline
    // plays. Each take goes into the piano roll clip under the playhead where
    // it began, or a new clip there, when Record goes off or the timeline
    // stops: one undo step.
    bool isRecording() const { return recording; }
    void setRecording(bool on);
    // The notes held now (for a "being played" light).
    bool isLivePlaying(const TimelineRef& ref, const std::string& trackId) const;
    // Plays, captures and commits takes. Called by the root update.
    void serviceLiveInput();
    // A mixer strip a channel action added (present: there after it) or
    // took out, with its settings: kept with the action's undo step.
    // kind: 0 a track strip (by index), 1 a bus, 2 a return (the last one).
    struct StripOpRecord { std::string canvas, mixer; int index = -1; ofJson state; bool present = true; int kind = 0; };
    // ---- Mixer tracks: returns, groups, the master (phase 3) ----
    // "+ Track > Return": a new aux return on the Song's mixer (a shared
    // reverb: its reverb on, fully wet) and a track that shows it; channel
    // tracks send to it from their mixer pad. "+ Track > Master": a track for
    // the master strip (one per timeline). At the next update; one undo step.
    void requestMixerTrack(const TimelineRef& ref, const std::string& role);
    // A folder becomes a group (a new bus its channel tracks play into) or
    // stops being one (they play into the master again).
    void requestGroupFolder(const TimelineRef& ref, const std::string& folderId, bool group);
    // The mixer a mixer track shows (nullptr when gone), and what it is
    // there: 1 a bus, 2 a return, 3 the master (-1: not a mixer track).
    ofxOceanodeNodeModel* mixerOf(const ofxOceanodeTimelineTrack& track) const;
    static int mixerKind(const ofxOceanodeTimelineTrack& track) {
        return track.mixerRole == "group" ? 1 : track.mixerRole == "return" ? 2 : track.mixerRole == "master" ? 3 : -1;
    }
    // The return tracks of the mixer a channel track plays into: their names
    // by return index, for its sends.
    std::vector<std::pair<int, std::string>> returnsFor(const ofxOceanodeTimelineTrack& track) const;
    void requestDuplicateChannelTrack(const TimelineRef& ref, const std::string& trackId);
    // The bus or return (kind 1, 2) of `mixer` named `name`: `index` when it
    // is still there (or there under `previous`, the name last sent to it),
    // else the only other one so named; -1 when none or several (a mixer
    // track keeps its index then).
    int mixerStripByName(ofxOceanodeNodeModel& mixer, int kind, int index, const std::string& name,
                         const std::string& previous = std::string()) const;
    // Where a mixer track's bus or return is now: its saved index, or where
    // the sync found it again by name (kept apart from the saved index).
    int mixerIndexOf(const ofxOceanodeTimelineTrack& track) const {
        const auto found = mixerIndexMoves.find(mixerMoveKey(track));
        return found == mixerIndexMoves.end() ? track.mixerIndex : found->second;
    }
    // (Its mixer, its kind, its id and saved index: track ids repeat across timelines.)
    static std::string mixerMoveKey(const ofxOceanodeTimelineTrack& track) {
        return track.mixerCanvas + "|" + track.mixerNode + "|" + track.mixerRole + "|" + track.id + "|" + std::to_string(track.mixerIndex);
    }
    // Why the last ones failed, for the editor to show.
    bool consumeChannelError(std::string& error) {
        if(channelErrors.empty()) return false;
        error = std::move(channelErrors.front());
        channelErrors.pop_front();
        return true;
    }
    const ofxOceanodeTimelineParameterBinding* getBinding(const std::string& trackId, const std::string& bindingId) const;
    const ofxOceanodeTimelineParameterBinding* getBinding(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& bindingId) const;
    // The node a piano lane's pitch binding drives (nullptr when it has none):
    // what Global Pitch makes of the lane's notes depends on that node's ticks.
    // The sequence overload: the lane as that timeline keeps it (its paths
    // relative to its canvas).
    ofxOceanodeNodeModel* pianoPitchNode(const std::string& trackId, const ofxOceanodeTimelineLane& lane) const;
    ofxOceanodeNodeModel* pianoPitchNode(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                         const ofxOceanodeTimelineLane& lane) const;

    std::string createClip(const std::string& trackId,
                           const std::string& requestedName = "Clip",
                           double startBeat = 0.0,
                           double durationBeats = 4.0);
    std::string createClip(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                           const std::string& requestedName = "Clip",
                           double startBeat = 0.0,
                           double durationBeats = 4.0);
    // Samples a track's LFO (the first LFO lane of each clip) at a timeline
    // beat. A pure function of the beat, so playback, scrubbing and seeking
    // give identical results. Between or outside clips: active = false,
    // phase 0, cycle holds the count reached so far.
    ofxOceanodeTimelineLfoSample evaluateLfoTrack(const std::string& trackId, double beat) const;
    ofxOceanodeTimelineLfoSample evaluateLfoTrack(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId, double beat) const;
    bool renameClip(const std::string& trackId, const std::string& clipId, const std::string& requestedName);
    bool renameClip(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId, const std::string& requestedName);
    // Cuts an automation clip in two at a timeline beat; the right
    // part becomes a new clip (returned) and both halves play exactly what
    // the original played. Repeating clips are cut anywhere (the right part
    // keeps repeating from the phase it was cut at). Not for Wave clips.
    std::string splitClip(const std::string& trackId, const std::string& clipId, double timelineBeat);
    // Joins two clips of one track into one plain clip spanning both (no
    // repeat, stretch or offset: each clip's content is laid out as it
    // plays). Lanes driving the same parameters with the same kind of lane
    // become one lane; the others are kept as separate lanes holding data only
    // over their own clip's span. The earlier clip keeps its id and settings,
    // the other is removed. Refused for Wave and state-capture clips, and
    // for a Drum Grid that would need a row longer than its maximum.
    // Returns the merged clip's id ("" when refused).
    std::string mergeClips(const std::string& trackId, const std::string& firstClipId, const std::string& secondClipId);
    std::string mergeClips(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                           const std::string& firstClipId, const std::string& secondClipId);
    // Any number of clips of one track, joined the same way in start order:
    // the earliest keeps its id, and where clips overlap the later one wins.
    // All or nothing: refused (and nothing changes) when any clip could not
    // be merged.
    std::string mergeClips(const std::string& trackId, const std::vector<std::string>& clipIds);
    std::string mergeClips(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                           const std::vector<std::string>& clipIds);
    std::string splitClip(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId, double timelineBeat);
    // Copies a clip, with fresh clip/lane ids, to dstTrackId at newStartBeat
    // and returns the new clip's id ("" when it cannot go there).
    //  - dstBindingId empty: the whole clip. On another track every binding is
    //    remapped to that track's binding of the same parameter: the same
    //    path, else the same parameter of the same type of node (another
    //    instance, in another macro), else one of the same name. A piano roll
    //    or drum grid whose pitch or gate finds none plays that track's own
    //    note group (the first one no other lane of the copy drives); any
    //    other target with no match is left out, and a lane left with none
    //    stays, unbound, for its Targets list.
    //  - dstBindingId set: only the lane srcLaneId, now driving that binding (a
    //    piano roll needs a note group's row and takes its pitch/gate/velocity).
    // A clip only goes to a track of its kind (Wave clips to Wave tracks...).
    std::string duplicateClip(const std::string& srcTrackId, const std::string& clipId,
                              const std::string& dstTrackId, double newStartBeat,
                              const std::string& srcLaneId = std::string(),
                              const std::string& dstBindingId = std::string());
    std::string duplicateClip(ofxOceanodeTimelineSequence& sequence, const std::string& srcTrackId, const std::string& clipId,
                              const std::string& dstTrackId, double newStartBeat,
                              const std::string& srcLaneId = std::string(),
                              const std::string& dstBindingId = std::string());
    // Turns one multi-lane state-capture clip into one independent clip per
    // parameter lane. Timing and curve data are preserved; later captures
    // keep appending to the matching per-parameter destination.
    int separateStateCaptureClip(const std::string& trackId, const std::string& clipId);
    int separateStateCaptureClip(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId);
    // Moves a clip's start, keeping its end and what plays under it (the left
    // part is dropped). Growing to the left works for repeating clips only.
    bool trimClipStart(const std::string& trackId, const std::string& clipId, double newStartBeat);
    bool trimClipStart(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId, double newStartBeat);
    // Shift+drag of the left edge. Moving the start earlier adds empty source
    // time in front of the content, which stays where it is on the timeline
    // (works for one-shot clips too, unlike trimClipStart, which can only grow
    // repeating content by whole cycles). Moving it later is a plain trim.
    bool extendClipStart(const std::string& trackId, const std::string& clipId, double newStartBeat);
    bool extendClipStart(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId, double newStartBeat);
    // Moves a clip to another track of its kind, Wave or one that drives
    // parameters: its id, timing and group stay. A Wave clip goes as it is;
    // the lanes of another are pointed at the new track's parameters, matched
    // as duplicateClip does (unmatched targets are left out, lanes stay).
    // lanes, from lanesTrackId: the clip's lanes as they were on that track,
    // matched from there instead -- a drag passing over other tracks loses
    // nothing on the way, and back on that track they are as they were.
    // (Clips of Wave tracks and of tracks that drive parameters change track.)
    static bool clipsChangeTrack(const ofxOceanodeTimelineTrack& track);
    static bool canMoveClipBetween(const ofxOceanodeTimelineTrack& from, const ofxOceanodeTimelineTrack& to);
    bool moveClipToTrack(const std::string& srcTrackId, const std::string& clipId, const std::string& dstTrackId);
    bool moveClipToTrack(ofxOceanodeTimelineSequence& sequence, const std::string& srcTrackId, const std::string& clipId,
                         const std::string& dstTrackId, const std::string& lanesTrackId = std::string(),
                         const std::vector<ofxOceanodeTimelineLane>* lanes = nullptr);
    bool removeClip(const std::string& trackId, const std::string& clipId);
    bool removeClip(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId);
    ofxOceanodeTimelineClip* getClip(const std::string& trackId, const std::string& clipId);
    ofxOceanodeTimelineClip* getClip(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId);
    const ofxOceanodeTimelineClip* getClip(const std::string& trackId, const std::string& clipId) const;
    const ofxOceanodeTimelineClip* getClip(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId) const;
    std::string createLane(const std::string& trackId, const std::string& clipId,
                           const std::string& requestedName = "Lane",
                           ofxOceanodeTimelineLaneType type = ofxOceanodeTimelineLaneType::Step);
    std::string createLane(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                           const std::string& requestedName = "Lane",
                           ofxOceanodeTimelineLaneType type = ofxOceanodeTimelineLaneType::Step);
    // Independent content, same bindings/settings, inserted immediately after the source.
    // Legacy Wave lanes cannot be duplicated.
    std::string duplicateLane(const std::string& trackId, const std::string& clipId, const std::string& laneId);
    std::string duplicateLane(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId, const std::string& laneId);
    bool removeLane(const std::string& trackId, const std::string& clipId, const std::string& laneId);
    bool removeLane(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId, const std::string& laneId);
    bool addBindingToLane(const std::string& trackId, const std::string& clipId,
                          const std::string& laneId, const std::string& bindingId);
    bool addBindingToLane(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                          const std::string& laneId, const std::string& bindingId);
    bool removeBindingFromLane(const std::string& trackId, const std::string& clipId,
                               const std::string& laneId, const std::string& bindingId);
    bool removeBindingFromLane(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                               const std::string& laneId, const std::string& bindingId);
    // The "-" of a lane's Targets list: the lane no longer drives the target
    // nor lists it; the track's other lanes keep it as they have it. Once no
    // lane of the track drives or lists it (and no note group holds it), the
    // track lets go of it too.
    bool removeTargetFromLaneList(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                                  const std::string& laneId, const std::string& bindingId);
    ofxOceanodeTimelineLane* getLane(const std::string& trackId, const std::string& clipId, const std::string& laneId);
    ofxOceanodeTimelineLane* getLane(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId, const std::string& laneId);
    const ofxOceanodeTimelineLane* getLane(const std::string& trackId, const std::string& clipId, const std::string& laneId) const;
    const ofxOceanodeTimelineLane* getLane(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId, const std::string& laneId) const;
    bool setClipLaneType(const std::string& trackId, const std::string& clipId,
                         const std::string& laneId, ofxOceanodeTimelineLaneType type);
    bool setClipLaneType(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                         const std::string& laneId, ofxOceanodeTimelineLaneType type);
    bool setClipTiming(const std::string& trackId, const std::string& clipId,
                       double startBeat, double durationBeats);
    bool setClipTiming(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                       double startBeat, double durationBeats);
    bool isTrackAudible(const ofxOceanodeTimelineTrack& track) const;
    // ---- Folders (see ofxOceanodeTimelineTrack::isFolder) ----
    std::string createFolder(const std::string& requestedName = "Folder", const std::string& parentId = std::string());
    std::string createFolder(ofxOceanodeTimelineSequence& sequence, const std::string& requestedName = "Folder",
                             const std::string& parentId = std::string());
    // Moves a track (a folder with everything inside it) into parentId (empty:
    // the top level), at `index` among that folder's tracks (clamped).
    // Refused into the track itself or into anything inside it.
    bool moveTrack(const std::string& trackId, const std::string& parentId, size_t index);
    bool moveTrack(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                   const std::string& parentId, size_t index);
    // keepTracks: what was inside moves up to the folder's own parent;
    // otherwise it is removed with the folder.
    bool removeFolder(const std::string& folderId, bool keepTracks);
    bool removeFolder(ofxOceanodeTimelineSequence& sequence, const std::string& folderId, bool keepTracks);
    // Mute, solo and latency as playback uses them: the track's own, with
    // the folders it is in (any of them muted mutes it, soloed solos it,
    // latencies add up, clamped to +-kMaxTrackLatencyOffsetMs).
    bool isTrackMutedWithFolders(const ofxOceanodeTimelineTrack& track) const;
    bool isTrackSoloedWithFolders(const ofxOceanodeTimelineTrack& track) const;
    float trackLatencyWithFolders(const ofxOceanodeTimelineTrack& track) const;
    // The solo playback uses: the one a Toggle lane last drove, else the
    // track's own (saved) solo.
    bool isTrackSoloed(const ofxOceanodeTimelineTrack& track) const;
    // Whether the clip's chance leaves it out of the pass now playing.
    bool isClipChanceSilenced(const ofxOceanodeTimelineClip& clip) const;
    bool setTrackMuted(const std::string& trackId, bool muted);
    bool setTrackMuted(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, bool muted);
    bool setTrackSolo(const std::string& trackId, bool solo);
    bool setTrackSolo(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, bool solo);
    bool setTrackLatencyOffset(const std::string& trackId, float milliseconds);
    bool setTrackLatencyOffset(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, float milliseconds);
    bool setLaneMuted(const std::string& trackId, const std::string& clipId, const std::string& laneId, bool muted);
    bool setLaneMuted(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId, const std::string& laneId, bool muted);
    bool setLaneSolo(const std::string& trackId, const std::string& clipId, const std::string& laneId, bool solo);
    bool setLaneSolo(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId, const std::string& laneId, bool solo);
    bool setLaneChance(const std::string& trackId, const std::string& clipId, const std::string& laneId, float chance);
    bool setLaneChance(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId, const std::string& laneId, float chance);
    bool setLaneDrivesTrackSolo(const std::string& trackId, const std::string& clipId, const std::string& laneId, bool drives);
    bool setLaneDrivesTrackSolo(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId, const std::string& laneId, bool drives);
    bool setLaneTargetProbability(const std::string& trackId, const std::string& clipId, const std::string& laneId,
                                  const std::string& parameterPath, float probability);
    bool setLaneTargetProbability(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId, const std::string& laneId,
                                  const std::string& parameterPath, float probability);
    bool setClipMuted(const std::string& trackId, const std::string& clipId, bool muted);
    bool setClipMuted(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId, bool muted);
    bool setClipChance(const std::string& trackId, const std::string& clipId, float chance);
    bool setClipChance(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId, float chance);
    // `clipId` shares `leaderClipId`'s roll and chance (they play or rest
    // together on every pass); empty: its own roll again. A clip that follows
    // another can't be followed (false).
    bool setClipChanceLink(const std::string& trackId, const std::string& clipId, const std::string& leaderClipId);
    bool setClipChanceLink(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                           const std::string& leaderClipId);
    // The notes a piano lane plays in one repeat of the current clip start,
    // mutations applied (indexed like its pianoNotes). False when it has no
    // mutating notes. For the editor's preview of the playing repeat. On the
    // primary: answered by the engine playing the timeline (the edit
    // target's, or the sequence's), whose rolls are the ones heard.
    bool pianoRepeatNotes(const std::string& trackId, const std::string& clipId, const std::string& laneId,
                          int64_t repeat, std::vector<ofxOceanodeTimelinePianoNote>& out) const;
    bool pianoRepeatNotes(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                          const std::string& laneId, int64_t repeat, std::vector<ofxOceanodeTimelinePianoNote>& out) const;
    // What a piano lane plays in one repeat of the current pass, for the
    // roll while it plays: its notes (a generator's draw, mutations) and
    // which of them sound (their chance, the lane's, the clip's, the track's
    // Chance control, its Relations). False: nothing rolls there, the
    // written notes play, all of them.
    bool pianoRepeatPlays(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                          const std::string& laneId, int64_t repeat, std::vector<ofxOceanodeTimelinePianoNote>& notes,
                          std::vector<uint8_t>& sounding) const;
    // ---- The pass on show. Every roll of a pass is fixed by the pass (the
    // transport's generation and loop count), and starting a stopped
    // transport keeps both: so what the pass plays can be laid out before it
    // plays, and a stopped timeline shows exactly what Play will play. It
    // changes when the loop wraps, on a seek or Stop, when a chance control
    // moves and when the timeline is edited (a track muted, a clip removed).
    // passContext: the pass of a timeline as kept here.
    ofxOceanodeTimelinePlayContext passContext(const ofxOceanodeTimelineSequence& sequence) const;
    // A piano lane's notes in one repeat of that pass, as they play (a
    // generator's draw, mutations): which sound (chance, phrases, Relations)
    // and which swell (their level shape). Kept until the pass changes.
    // why, for a note that does not sound: 1 its own chance (its PROB, the lane's curve, the track's Chance), 2 its
    // phrase or clip did not play, 3 a Turn gave the floor to `by`, 4 the track `by` held it back (a Relation),
    // 5 the timeline's Density held it back (the note, its clip or its phrase: it would have played at density 1),
    // 6 the Dialogue's Silence: it would start inside a window that happens in this pass.
    struct PianoPassNote { ofxOceanodeTimelinePianoNote note; bool sounds = true, swells = true; int why = 0; std::string by; };
    const std::vector<PianoPassNote>& pianoPassNotes(const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTrack& track,
                                                      const ofxOceanodeTimelineClip& clip, const ofxOceanodeTimelineLane& lane, int64_t repeat) const;
    // A Drum Grid lane's hits in one repeat of that pass, as written (every pattern of the repeat): which sound
    // and, for one that does not, why (the codes of PianoPassNote). start: its source beat in that repeat;
    // row: its row among the rows played in the repeat (a generator's, or the written ones); pattern: which
    // pass of the row's pattern in the repeat. A hit of a muted
    // row, or of a track that is not audible, does not sound and has no why. Kept until the pass changes.
    struct DrumPassHit { int row = 0, slot = 0, step = 0; int64_t pattern = 0; double start = 0.0, length = 0.25; float velocity = 0.0f; bool sounds = true; int why = 0; std::string by; };
    const std::vector<DrumPassHit>& drumPassHits(const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTrack& track,
                                                  const ofxOceanodeTimelineClip& clip, const ofxOceanodeTimelineLane& lane, int64_t repeat) const;
    // Whether more than a hit's own probability decides a Drum Grid track's hits (see drumHitSounds).
    bool drumTrackInDialogue(const ofxOceanodeTimelineSequence* sequence, const ofxOceanodeTimelineTrack& track) const;
    // Whether a clip plays at all in that pass (its chance; where a phrase is a clip, the track's phrase chance
    // and its Relations on the whole clip).
    // (byDensity: set when the timeline's Density alone holds it back. bySilence: a Wave clip that would
    // start inside a Silence window that happens in the pass.)
    bool clipPlaysInPass(const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineClip& clip,
                         bool* byDensity = nullptr, bool* bySilence = nullptr) const;
    // The phrases a track cuts for itself (ofxOceanodeTimelineTrack::phraseMax) over a clip in that pass, and whether each plays.
    struct PassPhrase { double start = 0.0, end = 0.0; bool plays = true; };
    std::vector<PassPhrase> trackPhrasesInPass(const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTrack& track,
                                               const ofxOceanodeTimelineClip& clip) const;
    // The network measured: over `passes` passes to come, how much of the time each track with notes sounds, and for
    // every pair how often they sound together compared with what chance alone would give (1: independent, 0: never
    // together, above 1: they go together). together is n x n, row-major. Costly: asked for when it is shown.
    // notes: how many notes of the track start in a pass, on average.
    struct DialogueStatistics { std::vector<std::string> trackIds; std::vector<float> share, together, notes; int passes = 0; };
    DialogueStatistics dialogueStatistics(const ofxOceanodeTimelineSequence& sequence, int passes) const;
    // Moves whenever a pass could play differently: an edit, a chance control.
    uint64_t rollStamp() const;
    bool resizeClipEnd(const std::string& trackId, const std::string& clipId,
                       double durationBeats, ofxOceanodeTimelineEndEdit operation);
    bool resizeClipEnd(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                       double durationBeats, ofxOceanodeTimelineEndEdit operation);
    // The mirror of resizeClipEnd for the clip's start: it moves to
    // newStartBeat and the end stays, by the same three tools.
    //  Trim: what the clip plays stays where it is on the timeline. Moving
    //   the start in hides content (kept: hiddenStart, or a Wave clip's
    //   file); moving it out shows it again, then adds empty time (a Wave
    //   clip stops at the start of its file). A clip that shows repeats
    //   (ofxOceanodeTimelineClipTime::showsRepeats) keeps them, at either
    //   edge: Trim then acts as Repeat does. One set to repeat that shows a
    //   single pass or less becomes a one-shot of what it shows.
    //  Repeat: turns repeats on and adds or removes them at the start (the
    //   content already playing stays where it is: contentOffsetBeats).
    //  Stretch: stretchClipStart.
    // Every one of them is undone by moving the start back.
    bool resizeClipStart(const std::string& trackId, const std::string& clipId,
                         double newStartBeat, ofxOceanodeTimelineEndEdit operation);
    bool resizeClipStart(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                         double newStartBeat, ofxOceanodeTimelineEndEdit operation);
    // Stretch from the left edge: the clip starts at newStartBeat and keeps
    // its end, its content scaled over the new length (as resizeClipEnd's
    // Stretch does from the right edge).
    bool stretchClipStart(const std::string& trackId, const std::string& clipId, double newStartBeat);
    bool stretchClipStart(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                          double newStartBeat);
    // Does not write parameters, schedule events, or change source content.
    // On the primary: answered by the engine playing the edit target (made
    // and brought up to date if need be), else by the engine driving the
    // path; the sequence overload by the engine playing that timeline (its
    // paths as the sequence keeps them, relative to its canvas).
    ofxOceanodeTimelineTargetInspection inspectTarget(const std::string& parameterPath,
                                                     double beat, bool isPlaying) const;
    ofxOceanodeTimelineTargetInspection inspectTarget(const ofxOceanodeTimelineSequence& sequence, const std::string& parameterPath,
                                                     double beat, bool isPlaying) const;
    // A copy of the clip with its content laid out from where it starts
    // playing (contentOffsetBeats baked into the lanes): it sounds the same,
    // and previews can draw it without a wrap.
    ofxOceanodeTimelineClip clipAsPlayed(const ofxOceanodeTimelineClip& clip) const {
        ofxOceanodeTimelineClip played = clip;
        bakeContentOffset(played);
        return played;
    }
    // Rotates where the clip's content starts (see contentOffsetBeats);
    // refused for a Wave clip that does not repeat.
    bool setClipContentOffset(const std::string& trackId, const std::string& clipId, double offsetBeats);
    bool setClipContentOffset(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                              const std::string& clipId, double offsetBeats);
    bool setClipContentDuration(const std::string& trackId, const std::string& clipId,
                                 double contentDurationBeats, bool repeatContent);
    bool setClipContentDuration(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                                 double contentDurationBeats, bool repeatContent);
    // A Piano Roll lane's notes replaced by these (an imported MIDI file's):
    // sorted by start, the roll's keys widened to show them all. Notes that
    // go past the clip's content make it longer, to the next whole bar: a
    // repeating clip's loop grows (and the clip, when it showed less than
    // one pass), a one-shot's end moves -- up to the track's next clip.
    // Never shorter. lengthBeats: the
    // content the notes belong to (a file's length; 0 = up to the last note).
    // False when the lane is not a Piano Roll.
    bool setPianoLaneNotes(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                           const std::string& laneId, std::vector<ofxOceanodeTimelinePianoNote> notes, double lengthBeats = 0.0);
    bool consolidateClipContent(const std::string& trackId, const std::string& clipId);
    bool consolidateClipContent(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId);
    bool setClipStep(const std::string& trackId, const std::string& clipId, const std::string& laneId,
                     double startBeat, const std::string& value, double durationBeats = 0.0);
    bool setClipStep(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId, const std::string& laneId,
                     double startBeat, const std::string& value, double durationBeats = 0.0);
    bool setClipNumber(const std::string& trackId, const std::string& clipId, const std::string& laneId,
                       double beat, float value);
    bool setClipNumber(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId, const std::string& laneId,
                       double beat, float value);
    bool removeClipStep(const std::string& trackId, const std::string& clipId, const std::string& laneId,
                        double startBeat);
    bool removeClipStep(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId, const std::string& laneId,
                        double startBeat);
    // MultiValue / MultiGate row count (see ofxOceanodeTimelineLane::
    // multiRowCount). Preserves existing row data when growing; drops the
    // trailing rows' data when shrinking, the same "data is lost" tradeoff
    // the old standalone Multi Value/Gate Track nodes made when their own
    // Num Lanes shrank.
    bool setLaneMultiRowCount(const std::string& trackId, const std::string& clipId,
                              const std::string& laneId, int rowCount);
    bool setLaneMultiRowCount(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                              const std::string& laneId, int rowCount);
    // Gives a Multi Curve lane one curve per element its first vector target
    // has now (existing curves are kept, as when setting the count by hand).
    // False when the lane has no vector target to follow.
    bool fitMultiCurvesToTarget(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                                const std::string& laneId);
    // Recomputes waveNumChannels/waveFileDurationMs/waveformPeaks from
    // whatever waveFilePath currently points at (WAV files only: PCM 8 to
    // 32 bit and 32/64 bit float). Pure file IO, no
    // SuperCollider dependency -- safe to call unconditionally regardless
    // of whether a wave audio provider is registered. Called automatically
    // by fromJson()/loadPreset() for every wave clip, and by the controller
    // whenever the user points a clip at a different file. It also re-derives
    // waveFileDurationBeats at the current tempo -- see the definition.
    bool reloadWaveform(const std::string& trackId, const std::string& clipId);
    bool reloadWaveform(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId);

    // A wave clip's volume at one beat. Volume is a property of the whole
    // Wave Track (gain plus an optional envelope in timeline-beat space), so
    // this resolves the clip's track; it stays clip-scoped because that is
    // what the audio provider asks for.
    float evaluateWaveClipVolume(const std::string& trackId, const std::string& clipId,
                                 double beat) const;
    // The same for a clip of any timeline (beat: of that timeline): its
    // track's volume there, through the clip's fades.
    float evaluateWaveClipVolume(const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineClip& clip,
                                 double beat) const;
    float evaluateWaveTrackVolume(const ofxOceanodeTimelineTrack& track, double beat) const;
    // Sets a wave clip's gain to the most its loudest sample takes without
    // going over full scale (at most the gain's range, x4). False when the
    // clip is silent or has no waveform.
    bool normalizeWaveClip(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId);
    // Undoes normalizeWaveClip; the clip gain is untouched.
    bool clearWaveClipNormalization(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId);
    // Sets a wave clip's fade lengths (timeline beats), kept inside the clip
    // and off each other: the one being changed stops at the other.
    bool setWaveClipFades(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                          double fadeInBeats, double fadeOutBeats);
    // Opens/prepares the track-wide volume envelope for a Wave Track, seeding
    // a flat one from the track's gain if it has none yet. Named for the
    // per-clip lane this replaced; it creates no lane, and the returned
    // string is only a stable handle for the editor, not a lane id.
    std::string createWaveVolumeLane(const std::string& trackId, const std::string& clipId);
    std::string createWaveVolumeLane(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId);

    float evaluateWaveTrackVolume(const std::string& trackId, double beat) const;
    std::vector<ofxOceanodeTimelineCurvePoint>& getWaveTrackVolumePoints(const std::string& trackId);
    std::vector<ofxOceanodeTimelineCurvePoint>& getWaveTrackVolumePoints(ofxOceanodeTimelineSequence& sequence, const std::string& trackId);
    const std::vector<ofxOceanodeTimelineCurvePoint>& getWaveTrackVolumePoints(const std::string& trackId) const;
    const std::vector<ofxOceanodeTimelineCurvePoint>& getWaveTrackVolumePoints(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId) const;
    bool addWaveTrackVolumePoint(const std::string& trackId, double beat, float value);
    bool addWaveTrackVolumePoint(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, double beat, float value);
    bool removeWaveTrackVolumePoint(const std::string& trackId, double beat, double epsilon = 1e-6);
    bool removeWaveTrackVolumePoint(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, double beat, double epsilon = 1e-6);

    // Registers/removes an optional audio backend for Wave lanes (see
    // ofxOceanodeTimelineWaveAudioProvider above). Several can be registered
    // at once (one node per Wave track, say): every clip is reported to all
    // of them. The manager does not own a provider; the caller (typically a
    // node of ofxOceanodeSuperCollider) is responsible for its lifetime and
    // must remove it before it is destroyed. The players' engines take the
    // change at once.
    void addWaveAudioProvider(ofxOceanodeTimelineWaveAudioProvider* provider);
    void removeWaveAudioProvider(ofxOceanodeTimelineWaveAudioProvider* provider);
    // All the registered backends as one; nullptr with none registered.
    ofxOceanodeTimelineWaveAudioProvider* getWaveAudioProvider() const { return waveAudioProvider; }

    // Cross-track clip grouping (see ofxOceanodeTimelineClipGroup above).
    // groupClips folds in the membership of any group its arguments
    // already belong to, so grouping a mix of already-grouped and
    // ungrouped clips merges everything into one group instead of leaving
    // overlapping ones -- returns the new group's id, or an empty string if
    // fewer than two distinct valid clips ended up in it. ungroupClip
    // dissolves the whole group a clip belongs to (groups are flat, not
    // nested, so there's no partial-ungroup of just one member).
    std::string groupClips(const std::vector<std::pair<std::string, std::string>>& members);
    std::string groupClips(ofxOceanodeTimelineSequence& sequence, const std::vector<std::pair<std::string, std::string>>& members);
    bool ungroupClip(const std::string& trackId, const std::string& clipId);
    bool ungroupClip(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId);
    const ofxOceanodeTimelineClipGroup* getGroupForClip(const std::string& trackId, const std::string& clipId) const;
    const ofxOceanodeTimelineClipGroup* getGroupForClip(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId) const;
    const std::vector<ofxOceanodeTimelineClipGroup>& getClipGroups() const { return editSequence().clipGroups; }

    ofxOceanodeTimelineViewState& getViewState() { return viewState; }
    const ofxOceanodeTimelineViewState& getViewState() const { return viewState; }

    // Edit lock (the toolbar's padlock): every timeline window turns
    // read-only for clips, curves, tracks and markers; transport, loop,
    // scrolling and zoom stay live. For show computers. It is the
    // application's, not a preset's: one flag for every timeline, kept in
    // data/timelineLock.json across presets and restarts.
    static bool isEditLocked();
    static void setEditLocked(bool locked);

    ofxOceanodeTimelineTimebase getTimebase() const { return timebase; }
    void setTimebase(ofxOceanodeTimelineTimebase value) { timebase = value; }
    // Called before applying a manual BPM change while Time is selected.
    // Source data inside clips remains in its local beat domain; scaling each
    // clip's placement and stretch keeps every contained event at the same
    // absolute time without destructively rewriting the pattern itself.
    void retimeForBpmChange(float oldBpm, float newBpm);

    bool isBpmAutomationEnabled() const { return bpmAutomationEnabled; }
    void setBpmAutomationEnabled(bool enabled);
    bool isBpmLaneCollapsed() const { return bpmLaneCollapsed; }
    void setBpmLaneCollapsed(bool collapsed) { bpmLaneCollapsed = collapsed; }
    // Show/hide the tempo (BPM) automation row. Hidden only affects the editor:
    // tempo automation keeps playing.
    bool isBpmLaneVisible() const { return bpmLaneVisible; }
    void setBpmLaneVisible(bool visible) { bpmLaneVisible = visible; }
    const bool& bpmLaneVisibleRef() const { return bpmLaneVisible; }
    float getBpmMinimum() const { return bpmMinimum; }
    float getBpmMaximum() const { return bpmMaximum; }
    void setBpmRange(float minimum, float maximum);
    std::vector<ofxOceanodeTimelineCurvePoint>& getBpmAutomationPoints() { return bpmAutomationPoints; }
    const std::vector<ofxOceanodeTimelineCurvePoint>& getBpmAutomationPoints() const { return bpmAutomationPoints; }
    std::vector<ofxOceanodeTimelineCurveTension>& getBpmCurveTensions() { return bpmCurveTensions; }
    const std::vector<ofxOceanodeTimelineCurveTension>& getBpmCurveTensions() const { return bpmCurveTensions; }
    const std::string& getBpmInterpolation() const { return bpmInterpolation; }
    void setBpmInterpolation(const std::string& interpolation);
    float evaluateBpm(double beat, float fallbackBpm) const;
    // ---- Tempo LFOs (ofxOceanodeTimelineTempoLfo.h): a live layer over the BPM lane ----
    // The global lane's; a free timeline's are in its play settings.
    const ofxOceanodeTimelineTempoLive& getTempoLfos() const { return bpmLive; }
    void setTempoLfos(const ofxOceanodeTimelineTempoLive& live);
    // The tempo in effect at a beat of the pass a timeline plays now (its
    // next play's, stopped): the written one through the LFOs. False while
    // none acts: no LFO, the lane off, or an external clock.
    bool liveBpmAt(const TimelineRef& ref, double beat, float& bpm) const;
    double beatToSeconds(double beat, float fallbackBpm) const;
    // The inverse: the beat reached `seconds` after beat 0.
    double secondsToBeat(double seconds, float fallbackBpm) const;

    // The loop this manager plays with: an engine's is its timeline's own
    // (adopted from its play settings each pass); the primary plays nothing
    // and keeps none. A transport of the timeline's own (derived) wraps in
    // it itself; the root transport is never looped: a manager playing on
    // it wraps the position into the loop itself (loopedState).
    bool didLoopWrapThisFrame() const { return loopWrappedThisFrame; }
    // ---- Markers ----
    const std::vector<ofxOceanodeTimelineMarker>& getMarkers() const { return markers; }
    std::string addMarker(double beat, const std::string& name = std::string());
    bool removeMarker(const std::string& markerId);
    bool moveMarker(const std::string& markerId, double beat);
    bool renameMarker(const std::string& markerId, const std::string& name);
    const ofxOceanodeTimelineMarker* getMarker(const std::string& markerId) const;

    void setLoopEnabled(bool enabled);
    // An offline render (Render Audio...) plays every timeline straight
    // through: loops are ignored while this is on, their settings kept.
    static void setLoopsSuspended(bool suspended) { loopsSuspendedFlag() = suspended; }
    // Hands the root transport the loop of every timeline linked to it, so
    // the nodes following one (by Time Source, or as their canvas's first
    // linked timeline) see its looped position (ofxOceanodeTransport::LoopView).
    // Each update does it; call it after setLoopsSuspended to apply at once.
    void publishLoopViews();
    static bool loopsSuspended() { return loopsSuspendedFlag(); }
    // Play on preset load: when a preset with this on finishes loading, the
    // transport starts from the beginning (saved per preset, off by default)
    bool getPlayOnPresetLoad() const { return playOnPresetLoad; }
    void setPlayOnPresetLoad(bool enabled) { playOnPresetLoad = enabled; }
    // The project's channel count (the toolbar's, beside the meter): how
    // wide a new Song mixer is and how many channels a new instrument plays
    // on. A global setting, saved and undone with the others.
    int getProjectChannels() const { return projectChannels; }
    void setProjectChannels(int channels) { projectChannels = std::clamp(channels, 1, 64); }
    // The metronome clicks along one timeline's transport (whatever its
    // clock source), in that timeline's meter: the one it was switched on for.
    bool isMetronomeEnabled() const { return metronome != nullptr; }
    bool isMetronomeEnabled(const TimelineRef& ref) const { return metronome != nullptr && normalizedRef(ref) == metronomeRef; }
    bool setMetronomeEnabled(bool enabled, const TimelineRef& ref = TimelineRef());
    void setLoopRange(double startBeat, double endBeat);

    // The timeline isn't always 4/4: numerator/denominator are stored and
    // persisted like any other project setting, and getBeatsPerBar() is
    // what every bar-line/grid computation in the timeline UI should use
    // instead of assuming 4 beats (quarter notes) per bar.
    int getTimeSignatureNumerator() const { return timeSignatureNumerator; }
    int getTimeSignatureDenominator() const { return timeSignatureDenominator; }
    double getBeatsPerBar() const { return timeSignatureNumerator * (4.0 / timeSignatureDenominator); }
    // The timeline's grid / snap division in beats (0 = None), the "master"
    // a Drum Grid lane's editing grid may follow. Saved with the timeline
    // ("masterGridBeats"). Editing only: no lane plays differently with it.
    double getMasterGridBeats() const { return masterGridBeats; }
    void setMasterGridBeats(double beats);
    // The step length a Drum Grid lane plays with (see drumStepFollow).
    double drumStepBeats(const ofxOceanodeTimelineLane& lane) const {
        return ofxOceanodeTimelineDrumGrid::effectiveStepBeats(lane, masterGridBeats);
    }
    void setTimeSignature(int numerator, int denominator);

    // --- Timestamped scheduling -------------------------------------------
    // A parameter whose backend registered a handler through
    // ofxOceanodeScheduling receives its discrete events (steps, notes, gates,
    // multi-value blocks) ahead of time, with the exact instant they are due,
    // instead of on the GUI frame that happens to cross them. Continuous lanes
    // (curves) and any parameter without such a backend keep the frame path.
    void setSchedulingEnabled(bool enabled);
    bool isSchedulingEnabled() const { return schedulingEnabled; }
    // The longest window events are handed to the backend ahead of time. The
    // scheduler uses three recent frame intervals plus 10 ms (at least 50 ms)
    // up to this limit: a longer window survives longer GUI stalls, a shorter
    // one leaves less already-sent content that a stop, seek or edit can only
    // correct, not cancel.
    void setSchedulingLookaheadMs(double milliseconds);
    double getSchedulingLookaheadMs() const { return schedulingLookaheadMs; }
    // Off: the window is always getSchedulingLookaheadMs().
    void setSchedulingLookaheadAdaptive(bool adaptive) { schedulingLookaheadAdaptive = adaptive; }
    bool isSchedulingLookaheadAdaptive() const { return schedulingLookaheadAdaptive; }
    // The window actually used: long enough for the recent frame intervals,
    // never longer than getSchedulingLookaheadMs().
    double effectiveSchedulingLookaheadMs() const;
    // Editors may call this after changing clip/lane/loop data; the scheduler
    // also repairs itself when it notices the playhead's value is not the one
    // the backend was given. Corrections go out on the next update.
    void invalidateSchedule();
    // Hash of everything in a lane that changes what it plays (not its name or
    // view settings). Editors that write lanes in place compare it before and
    // after drawing, and invalidate the schedule when it changed.
    static uint64_t lanePlaybackSignature(const ofxOceanodeTimelineLane& lane);

    // Like canvas history, transactions span a complete user gesture. Runtime
    // automation and view scrolling/zooming are never recorded. The global
    // edit covers the global transport's settings (markers, tempo lane,
    // loop, meter, timebase, scheduling); each timeline has its own history
    // (beginTimelineEdit(sequence)...).
    void beginGlobalEdit();
    bool endGlobalEdit();
    bool undoGlobalEdit();
    bool redoGlobalEdit();
    bool canUndoGlobalEdit() const { return !timelineUndo.empty(); }
    bool canRedoGlobalEdit() const { return !timelineRedo.empty(); }
    // Every history: the global one and each timeline's.
    void clearTimelineHistory();
    // ---- The edit target: the timeline the id-only overloads act on ----
    // An engine: the copy it plays. The primary: the timeline set here (a
    // caller keeping one timeline; the tests), else a scratch sequence that
    // is never shown or played. Nothing is made by itself.
    void setEditTarget(const TimelineRef& ref) { editTarget = normalizedRef(ref); }
    TimelineRef getEditTarget() const { return editTarget; }
    ofxOceanodeTimelineSequence& editSequence();
    const ofxOceanodeTimelineSequence& editSequence() const;
    // The edit target's history, with the global one: one gesture over both.
    void beginTimelineEdit();
    bool endTimelineEdit();
    bool undoTimelineEdit();
    bool redoTimelineEdit();
    bool canUndoTimelineEdit() const;
    bool canRedoTimelineEdit() const;

    ofJson toJson() const;
    void fromJson(const ofJson& json);
    // Authored root and macro timelines, without running clocks or editor views.
    ofJson presetEditState() const;
    // Portable clip documents contain one clip and only its target descriptors.
    // Map saved binding IDs to parameter paths in the destination project.
    // Missing mappings leave content intact and unassigned. Empty trackId creates a track.
    ofJson exportClip(const std::string& trackId, const std::string& clipId) const;
    ofJson exportClip(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId) const;
    bool saveClipFile(const std::string& trackId, const std::string& clipId,
                      const std::string& path, std::string* error = nullptr) const;
    bool saveClipFile(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                      const std::string& clipId, const std::string& path, std::string* error = nullptr) const;
    static ofJson readClipFile(const std::string& path, std::string* error = nullptr);
    std::pair<std::string, std::string> importClip(const ofJson& document,
        const std::string& trackId, double startBeat,
        const std::map<std::string, std::string>& targetPaths = {}, std::string* error = nullptr);
    std::pair<std::string, std::string> importClip(ofxOceanodeTimelineSequence& sequence, const ofJson& document,
        const std::string& trackId, double startBeat,
        const std::map<std::string, std::string>& targetPaths = {}, std::string* error = nullptr);
    bool savePreset(const std::string& presetFolderPath) const;
    bool loadPreset(const std::string& presetFolderPath);

    // Public because the controller UI displays a binding's blend mode
    // (e.g. next to the parameter name) and needs to turn it into a label.
    static std::string modeToString(ofxOceanodeTimelineAutomationMode mode);
    static ofxOceanodeTimelineAutomationMode modeFromString(const std::string& mode);

private:
    // 16: the loop is each timeline's own (the top-level "loop", the global
    // transport's until then, is read into the root canvas's timelines
    // linked to it).
    static constexpr int kPresetVersion = 17;
    // The global transport's settings for the global history: typed copies
    // of what the JSON would reload lossily, and the JSON a step compares.
    struct TimelineState {
        ofJson data;
        std::vector<ofxOceanodeTimelineMarker> markers;
        std::vector<ofxOceanodeTimelineCurvePoint> tempoPoints;
        std::vector<ofxOceanodeTimelineCurveTension> tempoTensions;
        size_t bytes = 0;
    };
    struct TimelineEdit {
        TimelineState before, after;
        float beforeBpm = 0.0f, afterBpm = 0.0f;
        bool manualTempo = false;
        size_t bytes = 0;
        uint64_t gesture = 0; // the gesture that recorded it (see openGesture)
    };
    std::unique_ptr<TimelineEdit> pendingTimelineEdit;
    // One timeline's state for its history: typed copies (waveform caches
    // kept) and the content JSON they were taken from (what a step compares).
    struct SequenceSnapshot {
        ofJson data;
        std::vector<ofxOceanodeTimelineTrack> tracks;
        std::vector<ofxOceanodeTimelineClipGroup> groups;
        std::map<int, std::vector<ofxOceanodeTimelineClipGroup>> patternGroups;
        int pattern = 0;
        ofxOceanodeTimelinePlaySettings play;
        ofxOceanodeTimelineHarmony harmony;
        ofxOceanodeTimelineTurns turns;   // (its Turns regions and its Density)
        uint64_t nextTrack = 1, nextBinding = 1, nextClip = 1, nextLane = 1, nextGroup = 1;
        size_t bytes = 0;
        uint64_t gesture = 0; // on an entry's snapshots: the gesture that recorded it
        // On an entry's first snapshot: the patch part of a channel action,
        // undone and redone with it. The canvas edits numbered canvasFrom+1
        // to canvasTo, and the mixer strips it added (present: there after
        // the action) or took out, in the order it did.
        uint64_t canvasFrom = 0, canvasTo = 0;
        using StripOp = StripOpRecord;
        std::vector<StripOp> stripOps;
        // Macro controls renamed: their macro's canvas, the old name, the new.
        std::vector<std::array<std::string, 3>> routerRenames;
    };
    SequenceSnapshot captureSequence(const ofxOceanodeTimelineSequence& sequence) const;
    void restoreSequence(ofxOceanodeTimelineSequence& sequence, const SequenceSnapshot& snapshot);
    // Macro canvases: each macro's timelines, where they live and who shares them.
    struct MacroSequenceEntry {
        std::weak_ptr<ofxOceanodeContainer> container; // expires with the macro
        const ofxOceanodeContainer* address = nullptr;
        std::shared_ptr<ofxOceanodeTimelineCanvas> timelines;
        std::string libraryFolder; // a library macro's definition: shared by every copy
    };
    mutable std::vector<MacroSequenceEntry> macroSequences;
    // Macro timelines as the main timeline plays them: a copy of each one
    // its macro tracks reach, with absolute paths and canvases (from the
    // root container), so indexes, apply and the scheduler handle its
    // bindings like the main timeline's. Rebuilt with the evaluation indexes.
    struct PlayedMacro {
        const ofxOceanodeContainer* macroContainer = nullptr;
        std::string canvas; // absolute canvas id ("" the root)
        std::string timeline; // its id within the canvas ("" the default)
        std::unique_ptr<ofxOceanodeTimelineSequence> sequence;
        float outerLatencyMs = 0.0f; // the macro tracks' around it, added up
        // The copy reversed macro clips play: the timeline mirrored over
        // mirrorLength (one pass of it).
        bool reversed = false;
        double mirrorLength = 0.0;
        // A timeline no track places, of a macro placed from outside: the
        // macro is placed as a whole, so the clips placing this other
        // timeline of it (its id) carry it too. Empty: placed by its own tracks.
        std::string inheritsFrom;
        // A timeline of a live source of a Macro Morphing Track: the source's
        // id in the track's engine, and the timeline holding the track (its
        // timeSourceId). The track's clips of that source place it.
        std::string morphSource;
        std::string morphHost;
        // A pattern of the timeline that clips placing it ask for
        // (ofxOceanodeTimelineClip::placedPattern), as a copy of its own; -1:
        // the timeline as it is (the pattern it is on).
        int pattern = -1;
    };
    std::vector<PlayedMacro> playedMacros;
    // A macro timeline the main timeline reaches: through the macro track
    // `trackIndex` of `parent` (-1: the main timeline, else a source index).
    struct MacroSource {
        const ofxOceanodeContainer* macroContainer = nullptr;
        std::string canvas;
        std::string timeline;
        const ofxOceanodeTimelineSequence* sequence = nullptr;
        int parent = -1;
        size_t trackIndex = 0;
        std::string inheritsFrom; // as PlayedMacro has it
        std::string morphSource;  // as PlayedMacro has them
        std::string morphHost;
    };
    std::vector<MacroSource> collectMacroSources() const;
    // The timeline of a macro that encapsulation moves tracks into: its
    // first one, made (named after the macro) when it has none.
    ofxOceanodeTimelineSequence* encapsulationTarget(ofxOceanodeContainer& macroContainer, bool& made);
    // Moves source's tracks driving only what is inside the macro at
    // `relativeCanvas` into target (only `onlyIds` when given) and adds the
    // macro track playing them (id `macroTrackId` when free). Record for undo.
    ofJson moveTracksIntoMacro(ofxOceanodeTimelineSequence& source, ofxOceanodeTimelineSequence& target,
                               ofxOceanodeContainer& macroContainer, const std::string& relativeCanvas,
                               const std::set<std::string>* onlyIds, const std::string& macroTrackId);
    // A parameter of the macro node owning this container ("Active",
    // "Snapshot"); nullptr when no macro owns it.
    ofxOceanodeAbstractParameter* macroNodeParameter(const ofxOceanodeContainer& macroContainer,
                                                     const std::string& name) const;
    // Whether this is the Active of a macro a macro track gates.
    bool isGatedMacroActive(const ofxOceanodeAbstractParameter& parameter);
    // Gated macros' Active and each macro clip's snapshot, once per frame.
    void updateMacroGating(const ofxOceanodeTransportState& transport);
    // Macros gating switched off (switched back on when no longer gated).
    std::set<const ofxOceanodeContainer*> gatedOffMacros;
    // The clip whose snapshot each macro last recalled (track/clip ids).
    std::map<const ofxOceanodeContainer*, std::string> recalledMacroClip;
    // Inside played macro timelines: what each gate, toggle and step binding
    // writes when no clip plays it (its rest), so a macro clip's end, a muted
    // macro track or a skipped clip leave nothing open.
    std::unordered_map<const ofxOceanodeTimelineParameterBinding*, std::string> restWhenInactiveCache;
    void rebuildPlayedMacros();
    // pattern >= 0: that pattern's copy, else (none made: the timeline is on
    // that pattern) the timeline's own.
    const PlayedMacro* playedMacroAt(const std::string& canvas, const std::string& timeline, bool reversed = false,
                                     int pattern = -1) const;
    const PlayedMacro* playedMacroAt(const ofxOceanodeTimelineTrack& track, bool reversed = false, int pattern = -1) const;
    const PlayedMacro* playedMacroOf(const ofxOceanodeTimelineSequence& sequence) const;
    // A sequence as reversed macro clips play it: clips mirrored over length.
    void mirrorSequence(ofxOceanodeTimelineSequence& sequence, double length) const;
    // The played copies, then the main timeline: what evaluation walks.
    std::vector<ofxOceanodeTimelineSequence*> evaluatedSequences() const;
    // The sequence a track belongs to (the played copy, a placed copy, or
    // a timeline as kept here).
    const ofxOceanodeTimelineSequence& sequenceOf(const ofxOceanodeTimelineTrack& track) const;
    // Drops entries of deleted macros and keeps each shared list's base on
    // a live copy's container.
    void pruneMacroSequences() const;
    // A Global Track keyframe's values: every control (globalControlOf)
    // of `base` and the macros in it that a snapshot can hold, skipping
    // those in `bound`. Paths are relative to `base`.
    void captureGlobalValues(ofxOceanodeContainer& base,
                              const std::unordered_set<ofxOceanodeAbstractParameter*>& bound,
                              std::map<std::string, std::string>& values) const;
    // What a Global Track does with a parameter, by the rules a MacroMixer
    // morph follows (the core's ofxOceanodeMorph). control: a value the
    // user sets; false for what something else produces (Portals, a Macro's
    // pins, routers fed through their Macro's pin, cabled or read-only
    // parameters) and for node configuration, which no keyframe stores and
    // no track writes.
    struct GlobalControl { bool control = true; bool discrete = false; bool logarithmic = false; };
    GlobalControl globalControlOf(ofxOceanodeAbstractParameter& parameter) const;
    // A numeric control's value between two keyframes (t in 0..1), by the
    // MacroMixer's interpolation: lists of different lengths are resampled
    // into each other, integers round, a logarithmic control glides
    // geometrically while all its values are positive.
    static std::vector<float> blendGlobalNumbers(const std::vector<float>& from, const std::vector<float>& to,
                                                  float t, bool integers, bool logarithmic);
    struct SequenceHistory {
        std::unique_ptr<SequenceSnapshot> pending;
        std::deque<std::pair<SequenceSnapshot, SequenceSnapshot>> undo, redo; // (before, after)
    };
    mutable std::map<const ofxOceanodeTimelineSequence*, SequenceHistory> sequenceHistories;
    ofxOceanodeContainer* pendingMacroScope = nullptr;
    std::deque<TimelineEdit> timelineUndo, timelineRedo;
    // One gesture spans every history begun while it is open (the global
    // one, each timeline's): its entries carry its number, so the id-only
    // undo and redo step the latest gesture, in every history it changed.
    uint64_t gestureSerial = 0, currentGesture = 0;
    uint64_t openGesture();

    // ---- Players ----
    // Every existing timeline plays through an engine: a manager of its own
    // that evaluates, schedules and applies an absolute-path copy of it on
    // the player's transport. The primary manager plays nothing itself: it
    // keeps the timelines, the global transport's settings and the players.
    // A player runs on the root transport itself when its timeline is linked
    // to the global transport, on a transport of its own when free, and on a
    // preview transport of its own when dependent (run only while that
    // previews). Engines run inner canvases first each frame, so on a path
    // two timelines drive the outer timeline's value lands last.
    struct Player {
        TimelineRef ref;
        ClockSource source = ClockSource::Global;
        std::shared_ptr<ofxOceanodeTransport> transport;
        std::unique_ptr<ofxOceanodeTimelineManager> engine;
        std::weak_ptr<ofxOceanodeContainer> canvas; // a macro's container (empty at the root)
        uint64_t sourceSignature = 0;
        const ofxOceanodeTimelineSequence* sourceSequence = nullptr;
        bool overridesCanvas = false;
        // A dependent timeline's preview ran last frame (one more pass after
        // it stops releases what it held).
        bool ranLastFrame = false;
        // Its timeline was replaced by a load: the engine still holds the
        // previous content, and writes nothing until it has the new one
        // (syncPlayer).
        bool awaitingSync = false;
        // Play on load: armed by a preset load, it starts once its macro is active.
        bool startArmed = false;
        int wasActive = -1; // -1: not watched (not set to play on load)
        // The macros around its canvas (outermost first), each with the canvas
        // holding it (the root's, or a macro's) and that canvas's node revision
        // when found: an unchanged revision keeps the macro pointer valid.
        struct MacroLink {
            const ofxOceanodeNodeMacro* macro;
            std::weak_ptr<ofxOceanodeContainer> holder;
            bool heldByRoot;
            uint64_t revision;
        };
        std::vector<MacroLink> macros;
    };
    std::set<TimelineRef> playOnLoadPending; // loaded since their players last ran
    // Whether its macro and every macro around it are active (the root's: always).
    bool macrosActive(Player& player) const;
    // Arms, starts and stops the free timelines set to play on load.
    void updatePlayOnLoad();
    std::vector<TimelineWindow> timelineWindows; // saved
    struct ClipTransport {
        std::shared_ptr<ofxOceanodeTransport> transport;
        std::weak_ptr<ofxOceanodeContainer> canvas;
        const ofxOceanodeContainer* address = nullptr;
        std::string placement;  // the placement it follows (track, clip, repeat)
        uint64_t rootGeneration = 0;
    };
    std::map<std::string, ClipTransport> clipTransports;
    // Moves each macro's clip-following transport to the clip playing it.
    void updateClipTransports(const ofxOceanodeTransportState& rootState);
    void releaseClipTransport(ClipTransport& entry);
    TimelineRef pendingTimelineScope;
    bool timelineScopeRequested = false;
    NewTimelineRequest pendingNewTimeline;
    bool newTimelineRequested = false;
    ClipboardPasteRequest pendingClipboardPaste;
    bool clipboardPasteRequested = false;
    TrackClipboard copied;
    // The copied Global Track keyframes, in beat order (copyGlobalKeyframes).
    std::vector<ofxOceanodeTimelineGlobalKeyframe> copiedGlobalKeys;
    // A copied track or clip as the timeline pasted into keeps it: paths
    // rebased from the copied canvas onto `canvas`, targets looked up.
    void rebaseCopiedTrack(ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineSequence& sequence,
                           const std::string& canvas) const;
    // Whether a copied track can be in `sequence` (of `ref`).
    bool copiedTrackFits(const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineSequence& sequence,
                         const TimelineRef& ref);
    ParameterClipRequest pendingParameterClip;
    bool parameterClipRequested = false;
    std::vector<std::unique_ptr<Player>> players;
    std::set<std::string> registeredTimeSources;
    uint64_t timeSourcesFrame = 0;
    size_t timeSourcesShape = static_cast<size_t>(-1);
    // Creates, refreshes and runs the engines of the free timelines.
    void updatePlayers();
    void updateTimeSources();
    std::set<std::string> publishedLoopViews;
    void destroyPlayer(Player& player);
    Player* playerFor(const TimelineRef& ref) const;
    // The engine copy: paths and macro canvases made absolute from canvas.
    static void makeAbsolute(ofxOceanodeTimelineSequence& sequence, const std::string& canvas);
    // Outside targets (see ofxOceanodeTimelineOutside). A canvas that has
    // just loaded ("" the root; the macros in it loaded before it) gives the
    // macro timelines below it the ones it keeps, in place of any they had
    // from it. A saved macro leaves all of its own out (levels 0: every one;
    // else only those that many canvases up).
    void restoreOutsideTargets(const std::string& canvas, const ofxOceanodeTimelineCanvas& keeper);
    bool adoptOutsideTargets(const MacroSequenceEntry& entry, const ofxOceanodeTimelineCanvas& keeper,
                             size_t depth, const std::string& macro);
    static bool stripOutsideTargets(ofxOceanodeTimelineSequence& sequence, size_t levels = 0);
    static ofJson bindingToJson(const ofxOceanodeTimelineParameterBinding& binding);
    static void bindingFromJson(const ofJson& json, ofxOceanodeTimelineParameterBinding& binding);
    static std::string absolutePathIn(const std::string& canvas, const std::string& path);
    // Content signature of one sequence (what a rebuild of its copy follows).
    uint64_t sequenceSignature(const ofxOceanodeTimelineSequence& sequence) const;
    // The same, hashed once per update on the primary: from its evaluation
    // until its last applyAutomation (the nodes' updates in between, an LFO
    // Track's sync, reuse it). Any other time, or on an edit through the
    // setters (invalidateEvaluationIndexes), it is hashed again.
    uint64_t sourceSequenceSignature(const ofxOceanodeTimelineSequence& sequence) const;
    mutable std::unordered_map<const ofxOceanodeTimelineSequence*, uint64_t> sourceSignatures;
    bool sourceSignaturesOpen = false;
    void closeSourceSignatures() { sourceSignaturesOpen = false; sourceSignatures.clear(); }
    // Engine state: the manager owning its sequences, and its transport.
    ofxOceanodeTimelineManager* primary = nullptr;
    std::shared_ptr<ofxOceanodeTransport> engineTransport;
    // The engine plays on the root transport itself (a timeline linked to
    // the global transport): it reads the transport's tempo and loop, and
    // never sets them.
    bool engineSharesRoot = false;
    // The engine playing a timeline (nullptr until its player runs), and the
    // one playing a sequence as kept here (an engine: itself, for its copy).
    ofxOceanodeTimelineManager* engineFor(const TimelineRef& ref) const;
    ofxOceanodeTimelineManager* enginePlaying(const ofxOceanodeTimelineSequence& sequence) const;
    // The players as they should be, one per timeline, made and dropped
    // without running any; an engine's copy brought up to date with its
    // source (rebuilt when the content changed) and the settings it plays
    // with. updatePlayers does both each pass; the primary also does them
    // on demand, to answer a playback question or pass a live change on.
    void syncPlayerList();
    void syncPlayer(Player& player);
    // Mute Tracks (ofxOceanodeTimelineMuteTracks.inl). A target's strip gate:
    // its path as `sequence` keeps paths, and where its glide goes.
    struct MuteTarget { std::string path; ofxOceanodeNodeModel* mixer = nullptr; int kind = 0, index = -1; };
    std::vector<MuteTarget> muteTargetsOf(const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTrack& mute) const;
    // Their strips only (no path, nothing made): what the hash and the editor read.
    std::vector<MuteTarget> muteStripsOf(const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTrack& mute) const;
    // syncPlayer's part: a hash of every Mute Track's targets now (0: none),
    // so the copy follows strips found again; then the copy given bindings
    // to them. The strips take the glides, and a gate no Mute Track drives
    // any more stays bound, resting open (it would hold its last value).
    // The strips a Turns region with Mixer solo silences: one per listed
    // channel track (track id, its strip; no path, nothing made).
    std::vector<std::pair<std::string, MuteTarget>> turnSoloStripsOf(const ofxOceanodeTimelineSequence& sequence,
                                                                     const ofxOceanodeTimelineTurn& turn) const;
    uint64_t muteTracksSignature(const ofxOceanodeTimelineSequence& sequence) const;
    void bindMuteTracks(ofxOceanodeTimelineSequence& copy, const ofxOceanodeTimelineSequence& source);
    // Every gate path each timeline's Mute Tracks have driven (as it keeps paths).
    std::map<const ofxOceanodeTimelineSequence*, std::set<std::string>> muteGatesDriven;
    // FX Tracks (ofxOceanodeTimelineFxTracks.inl), as Mute Tracks: a hash of
    // what their played copies bind (strips, nodes, routes; 0: none), and the
    // copy given them: a track of strip gates, the glide early, and a track
    // of the effects' values. The routes and the strips' roles are set here.
    uint64_t fxTracksSignature(const ofxOceanodeTimelineSequence& sequence) const;
    void bindFxTracks(ofxOceanodeTimelineSequence& copy, const ofxOceanodeTimelineSequence& source);
    // The values a played copy's FX track holds at `beat` (collectActiveValues).
    std::vector<std::pair<const ofxOceanodeTimelineParameterBinding*, std::string>> fxTrackValues(
        const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelinePlayContext& context, double beat, bool isPlaying) const;
    // A ramping value's steps (collectChangeBeats), in the sequence's beats.
    void fxRampBeats(const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelinePlayContext& context,
                     double fromBeat, double toBeat, std::vector<double>& beats) const;
    // The FX routes each timeline set ((mixer, slot) pairs), to clear when gone.
    std::map<const ofxOceanodeTimelineSequence*, std::set<std::pair<ofxOceanodeNodeModel*, int>>> fxRoutesSet;
    // `mixer` is still in the patch (a pointer kept in fxRoutesSet may be gone).
    bool fxMixerInPatch(const ofxOceanodeNodeModel* mixer) const;
    // The routes of a timeline that is gone (deleted, or replaced by a load),
    // or that has no FX track left: back to the master (serviceFxTracks).
    void releaseStaleFxRoutes();
    struct FxRequest { TimelineRef ref; std::string trackId, model, name, effectId; bool remove = false; };
    std::vector<FxRequest> pendingFxRequests;
    std::set<std::string> fxMadeOnce;   // returns / effects made (again) since the last load (by key)
    std::map<std::string, uint64_t> fxFailedAt;   // ...or not: the canvas serial it failed at
    // The engine playing a timeline, current with it (its player made if
    // the timeline has none yet); nullptr on an engine, or for no timeline.
    ofxOceanodeTimelineManager* syncedEngine(const TimelineRef& ref);
    ofxOceanodeTimelineManager* syncedEnginePlaying(const ofxOceanodeTimelineSequence& sequence);
    // pianoRepeatNotes rolled here, from a sequence as kept here.
    bool pianoRepeatNotesIn(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                            const std::string& laneId, int64_t repeat, std::vector<ofxOceanodeTimelinePianoNote>& out,
                            const ofxOceanodeTimelinePlayContext* context = nullptr) const;
    bool pianoRepeatPlaysIn(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                            const std::string& laneId, int64_t repeat, std::vector<ofxOceanodeTimelinePianoNote>& notes,
                            std::vector<uint8_t>& sounding, const ofxOceanodeTimelinePlayContext* context = nullptr,
                            std::vector<uint8_t>* swells = nullptr, std::vector<std::pair<int, std::string>>* why = nullptr) const;
    // Whether a timeline, as kept here, follows the global transport (its
    // position, tempo and meter; its loop is its own): not free, and not
    // placed in another timeline.
    bool followsGlobalTransport(const ofxOceanodeTimelineSequence& sequence) const;
    // Explicit live overrides (piano key previews...) by timeline, kept here
    // so an engine gets them back when its copy is rebuilt. The engine
    // notes them as they are set and cleared on it.
    std::map<TimelineRef, std::map<std::pair<std::string, std::string>, std::string>> liveOverrides;
    void noteLiveOverride(const TimelineRef& ref, const std::string& trackId, const std::string& bindingId, const std::string& value);
    void forgetLiveOverride(const TimelineRef& ref, const std::string& trackId, const std::string& bindingId);
    // After an engine's copy was rebuilt: the explicit overrides again; the
    // id-keyed state of the old copy (state-capture override keys, driven
    // solos) dropped, path-keyed state kept.
    void reapplyTransients(Player& player);
    // An engine's state-capture bookkeeping, told by the primary's edits.
    void dropStateCaptureOverride(const std::string& trackId, const std::string& bindingId);
    void noteStateCaptured(const std::string& absolutePath, const std::string& value);
    // A path as a sequence keeps it (relative to its canvas), from the root.
    std::string absolutePathOf(const ofxOceanodeTimelineSequence& sequence, const std::string& path) const;
    // Which engine's value lands last on each path this frame: it schedules
    // the path; the others leave it to the frame path.
    std::unordered_map<std::string, const ofxOceanodeTimelineManager*> lastDriverForPath;
    // The timelines placed by timeline tracks, each with the first timeline
    // placing it (its host), refreshed each update pass and after edits.
    mutable std::map<TimelineRef, TimelineRef> placedTimelines;
    mutable bool placedTimelinesValid = false;
    // A macro placed from outside is placed as a whole: its timelines no
    // track places follow the clips placing one of its timelines. Each with
    // that placed timeline (they are in placedTimelines too, with its host).
    mutable std::map<TimelineRef, TimelineRef> inheritedPlacements;
    void refreshPlacedTimelines() const;
    // Every manager playing placements now (this one, then each player's
    // engine), with the state it plays at.
    template<typename Fn> void forEachPlayingManager(Fn&& fn);
    // Which timeline the metronome follows.
    TimelineRef metronomeRef;
    // Older files: which timelines played free and whose clips a macro's
    // nodes followed, by reference, applied as their macros load.
    std::set<TimelineRef> legacyFreeTimelines;
    std::set<TimelineRef> legacyClipFollowTimelines;
    // Paths an outer timeline drives: an engine leaves them to it.
    std::function<bool(const std::string&)> pathDrivenElsewhere;
    bool isEngine() const { return primary != nullptr; }
    // The timeline an engine plays (for cycles: it never places itself).
    TimelineRef engineRef;
    // An engine's tempo when no tempo lane plays.
    float engineBpm = 120.0f;
    bool engineFollowsClockTempo = false;
    float engineTempoRatio = 1.0f;
    // An engine's Wave voices are keyed apart from the main timeline's
    // (and other engines') by this prefix on the track id.
    std::string waveKeyPrefix;
    // The Wave voices of placed timelines reported last frame, as (track
    // key, voice clip id): one not reported again (its clip, track or placed
    // timeline is gone) is released. And where each placed timeline's
    // placement window started last frame (a change restarts its voices).
    std::set<std::pair<std::string, std::string>> placedWaveVoices;
    std::map<const ofxOceanodeTimelineSequence*, double> placedWaveWindows;
    // Releases the Wave voices of the clips in `previous` that `next` no
    // longer has (all of them when next is null).
    void releaseWaveClips(const ofxOceanodeTimelineSequence& previous, const ofxOceanodeTimelineSequence* next);
    // Scheduling stops here (a timestamped stop); 0: no limit.
    uint64_t scheduleHorizonUs = 0;
    // The transport this manager plays (its engine transport, else the root's).
    std::shared_ptr<ofxOceanodeTransport> playTransport() const;
    // Its state as played: the root's wrapped into this manager's loop
    // (loopedState); a derived transport's as it is (it loops itself).
    ofxOceanodeTransportState playState() const;
    // A live loop edit keeps this timeline's current position while the
    // shared global transport continues on its own unwrapped clock.
    void preserveLoopPlayhead();
    bool hasAdoptedPlaySettings = false;
    struct LoopPositionAnchor {
        bool valid = false;
        double clockBeat = 0.0, localBeat = 0.0;
        uint64_t pass = 0, generation = 0;
    };
    mutable LoopPositionAnchor loopPositionAnchor;
    mutable ofxOceanodeTransportState previousLoopClock;
    mutable bool hasPreviousLoopClock = false;
    // Copies a timeline's play settings into this engine's tempo, loop and meter.
    void adoptPlaySettings(const ofxOceanodeTimelinePlaySettings& settings);
    // The macro sequences entries (an engine reads its primary's).
    std::vector<MacroSequenceEntry>& sequenceEntries() const { return primary != nullptr ? primary->macroSequences : macroSequences; }
    bool replayingTimelineEdit = false;
    ofJson timelineEditData() const;
    // toJson's project settings (tempo lane, markers, meter, grid,
    // scheduling): no timeline, window or view.
    ofJson globalSettingsToJson() const;
    TimelineState captureTimelineEdit() const;
    void restoreTimelineState(const TimelineState& state);
    bool stepTimelineHistory(bool backwards);
    void trimTimelineHistory();
    std::unique_ptr<ofxOceanodeTimelineMetronome> metronome;
    static std::string laneTypeToString(ofxOceanodeTimelineLaneType laneType);
    static ofxOceanodeTimelineLaneType laneTypeFromString(const std::string& laneType);
    // The codec of one sequence's content (tracks, clip groups, play
    // settings): timeline.json, sequence.json, undo snapshots and clip files
    // all go through it. A sequence keeps its id, canvas and further
    // timelines across a read.
    // currentPattern: the pattern of track.clips (its other patterns' clips are saved too).
    ofJson trackToJson(const ofxOceanodeTimelineTrack& track, int currentPattern = 0) const;
    ofJson sequenceContentToJson(const ofxOceanodeTimelineSequence& sequence) const;
    void sequenceContentFromJson(ofxOceanodeTimelineSequence& sequence, const ofJson& json);
    // A canvas's timelines ("timelines", "nextTimelineNumber"), and back
    // (the list's base is kept; timelines absent from the document go).
    ofJson canvasToJson(const ofxOceanodeTimelineCanvas& canvas) const;
    void canvasFromJson(ofxOceanodeTimelineCanvas& canvas, const ofJson& json);
    // A document written before version 15 (a timeline at its top level,
    // the canvas's others in "timelines") in today's shape: the top-level
    // timeline, when it existed, becomes "tl_1", and empty references to a
    // canvas's then-default timeline name it.
    static ofJson upgradeTimelineDocument(ofJson json, bool macroFile);
    std::string insertTrackCopy(ofxOceanodeTimelineTrack copy, const std::string& name, size_t index);
    std::string insertTrackCopy(ofxOceanodeTimelineSequence& sequence, ofxOceanodeTimelineTrack copy, const std::string& name, size_t index);
    // How many beats of a timeline the `seconds` ending at `beat` take, at
    // its tempo there: its own when it plays free, else the global
    // transport's (through the tempo lane when one plays).
    double beatsInSecondsBefore(const ofxOceanodeTimelineSequence& sequence, double beat, double seconds) const;
    // Engine state keyed by ids (wave voices, state-capture overrides,
    // driven solos) exists for the sequence an engine plays: its copy, in
    // playedSequence. The primary keeps the timelines there and plays none.
    bool isPlayedSequence(const ofxOceanodeTimelineSequence& sequence) const { return &sequence == &playedSequence; }
    // Keeps clipGroups' invariants (every member clip still exists, every
    // group has at least two members) after a clip is removed -- called
    // from removeClip/removeTrack rather than left to every caller.
    void removeClipFromGroups(const std::string& trackId, const std::string& clipId);
    void removeClipFromGroups(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId);
    void clearTimelineFlag(const ofxOceanodeTimelineTrack& track);
    void refreshTimelineFlag(const std::string& parameterPath);
    // The same for a path as `sequence` keeps it (a macro's timeline: from
    // its macro's canvas, "../" in front for a parameter outside it).
    void refreshTimelineFlag(const ofxOceanodeTimelineSequence& sequence, const std::string& parameterPath);
    void releaseWaveClipIfNeeded(const std::string& trackId, const std::string& clipId);

    using ActiveValueMap = std::unordered_map<std::string,
        std::vector<std::pair<ofxOceanodeTimelineAutomationMode, std::string>>>;
    // Pure evaluation of every binding at one beat. evaluateAutomation() uses
    // it for the current playhead; the scheduler uses it for beats that have
    // not been reached yet, which is what makes lookahead possible without a
    // second implementation of the lane semantics. Curves whose end beat the
    // playhead rests on, or crossed since a finite previousBeat, contribute
    // one terminal sample (their exact end value).
    // chaseGaps (playback starting, a seek, a loop wrap): a curve binding no
    // clip covers at `beat` takes the value its timeline implies there -- the
    // last value of its previous clip, or else the first of its next one.
    void collectActiveValues(const ofxOceanodeTimelinePlayContext& context,
                             double beat, bool isPlaying, bool applyPianoRanges,
                             ActiveValueMap& activeValues,
                             ofxOceanodeTimelineTargetInspection* inspection = nullptr,
                             const std::set<std::string>* onlyPaths = nullptr,
                             double previousBeat = std::numeric_limits<double>::quiet_NaN(),
                             bool chaseGaps = false) const;
    bool computeParameterValue(const std::vector<ofxOceanodeTimelineParameterBinding*>& bindings,
                               const ActiveValueMap& activeValues,
                               ofxOceanodeAbstractParameter* parameter,
                               std::string& outValue) const;
    // computeParameterValue's blend of activeAutomationValues per path, kept
    // until that map changes (activeValuesRevision): the scheduler and both
    // applyAutomation passes of a frame blend each path once. The broadcast
    // and clamp after it read the parameter, and still run every time.
    struct CombinedValue { uint64_t revision = 0; std::string valueType, value; };
    mutable std::unordered_map<std::string, CombinedValue> combinedValues;
    uint64_t activeValuesRevision = 1;
    // Rebuilt once before each automation evaluation and reused by the
    // frame pass, the scheduler and the post-node re-apply. Keeping these
    // indexes here avoids repeatedly grouping the same bindings and doing
    // linear id lookups for every lane/change beat.
    void rebuildEvaluationIndexes();
    void invalidateEvaluationIndexes();
    // Each piano track's clips take its notes node's play offset (a Timeline
    // Piano Roll's Step Offset): read every frame, before the evaluation; a
    // change rebuilds the indexes and corrects the schedule.
    void refreshPlayOffsets();
    void refreshPlaybackEnablement();
    // Beats in (fromBeat, toBeat] at which any discrete lane can change value:
    // clip edges, repeat cycles, step grid cells, step/region/note boundaries.
    // Only lanes driving one of `paths` (default: the scheduled ones).
    void collectChangeBeats(const ofxOceanodeTimelinePlayContext& context,
                            double fromBeat, double toBeat, bool inclusiveStart,
                            std::vector<double>& outBeats,
                            const std::unordered_set<std::string>* paths = nullptr) const;
    // Frame-stepped playback: when inside this frame each discrete path took
    // the value it is set to (frameStepBackdates; applyAutomation sets it in
    // an ofxOceanodeScheduling::ScopedFrameBackdate). previousBeat: last
    // frame's beat on continuous playback, NaN after a start, seek or wrap.
    void computeFrameStepBackdates(const ofxOceanodeTransportState& transport, double previousBeat);
    // A sequence as it sounds on the main timeline: where (its time map) and
    // which copy (the instance key its rolls mix in).
    struct PlayedSequence {
        const ofxOceanodeTimelineSequence* sequence = nullptr;
        ofxOceanodeTimelineTimeMap map;
        uint64_t instanceKey = 0;
        ofxOceanodeTimelineResolver resolver; // where its paths point
        // Main-timeline beats it plays in: the stretch of one macro clip
        // repeat (split where its content offset wraps). The main timeline
        // plays everywhere.
        double windowFrom = -std::numeric_limits<double>::infinity();
        double windowTo = std::numeric_limits<double>::infinity();
        // Mixed into the pass: each macro clip repeat rolls anew (0: main).
        uint64_t passMix = 0;
        // The macro track and clip that placed it (nullptr: the main timeline).
        const ofxOceanodeTimelineTrack* placedBy = nullptr;
        const ofxOceanodeTimelineClip* placedClip = nullptr;
        // The context its lanes roll with.
        ofxOceanodeTimelinePlayContext contextFrom(const ofxOceanodeTimelinePlayContext& context) const {
            auto copy = context;
            copy.instanceKey = instanceKey;
            copy.pass ^= passMix;
            return copy;
        }
    };
    // The sequences heard between two main-timeline beats: the main timeline,
    // then the macro timelines its macro tracks' clips place there (and
    // theirs), each through its map. Asked for one beat, only the placements
    // playing at that beat, one per macro track.
    std::vector<PlayedSequence> playedSequences(const ofxOceanodeTimelinePlayContext& context,
                                                double fromBeat, double toBeat) const;
    // The context a transport position plays with; passOffset 1 is the
    // next loop pass, which the scheduler reaches before the wrap.
    ofxOceanodeTimelinePlayContext playContextFor(const ofxOceanodeTransportState& transport,
                                                  uint64_t passOffset = 0) const;
    double beatAfterSeconds(double startBeat, double seconds, float fallbackBpm) const;
    const std::vector<std::string>& orderedAutomationPaths() const;
    uint64_t pianoInputLeadUs(const std::string& path) const;
    // Rebuilds the evaluation indexes when evaluationSignature() changed.
    void ensureEvaluationIndexes();
    uint64_t evaluationSignature() const;
    void runScheduler(const ofxOceanodeTransportState& transport, bool loopWrappedThisFrame);
    // Paths whose discrete changes are handed to a timestamping backend.
    std::vector<std::string> selectSchedulablePaths() const;
    // Retrigger gap of a lane's back-to-back events, in timeline beats.
    double laneRetriggerGapBeats(const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineLane& lane) const;
    void sendScheduleCorrections(const ofxOceanodeTransportState& transport, uint64_t nowUs,
                                 const std::set<std::string>* onlyPaths = nullptr);
    // Beat the playhead will have reached offsetSeconds after transport's
    // instant, following the tempo map and wrapping at the loop end.
    double beatAtOffset(const ofxOceanodeTransportState& transport, double offsetSeconds) const;
    // Value path will hold at dueUs, for a correction stamped then.
    // A path's track latency (its folders' and outer macro tracks' added), in
    // microseconds, as the scheduler shifts its events: a value sent at a due
    // time is the one due at that time minus this (a Mute or FX Track's gate
    // goes out its glide early).
    int64_t pathLatencyOffsetUs(const std::string& path) const;
    bool scheduledValueAt(const ofxOceanodeTransportState& transport, uint64_t nowUs, uint64_t dueUs,
                          const std::string& path, ofxOceanodeAbstractParameter* parameter,
                          std::string& outValue) const;

    struct ScheduledPathState {
        bool initialized = false;
        // Value the backend is playing right now (the last event whose due
        // time has passed).
        std::string valueInEffect;
        // The value before it, and when it was replaced: a playhead slightly
        // behind the backend still reports it.
        std::string previousValueInEffect;
        uint64_t valueInEffectSinceUs = 0;
        // After a repair, values still queued before it are known to be
        // stale; they are not compared against the playhead until then.
        uint64_t repairQuietUntilUs = 0;
        // Value of the last event handed to the backend, with its due time.
        std::string lastScheduledValue;
        uint64_t lastScheduledDueUs = 0;
        std::deque<std::pair<uint64_t, std::string>> pending;
    };

    ofxOceanodeContainer* container = nullptr;
    // The root canvas's timelines (the primary's; a macro's are in
    // macroSequences). Tempo, markers, loop, time signature and view
    // settings are the global transport's on the primary.
    ofxOceanodeTimelineCanvas rootTimelines;
    // An engine: the copy of the timeline it plays, with its own tempo, loop
    // and meter adopted into the fields above. On the primary: the scratch
    // the id-only overloads edit while no edit target is set.
    ofxOceanodeTimelineSequence playedSequence;
    TimelineRef editTarget;
    std::vector<ofxOceanodeTimelineMarker> markers; // sorted by beat
    ofxOceanodeTimelineViewState viewState;
    ofxOceanodeTimelineTimebase timebase = ofxOceanodeTimelineTimebase::Beats;
    std::vector<ParameterLaneRequest> pendingParameterLanes;
    std::string pendingTrackRenameId;
    TimelineRef pendingTrackRenameRef;
    bool pendingTrackRenameIsNew = false;
    TimelineRef pendingNoteGroupSetupRef;
    struct ChannelRequest { TimelineRef ref; std::string model, name; ofColor color; double clipStart = 0.0; };
    std::vector<ChannelRequest> pendingChannels;
    std::vector<std::pair<TimelineRef, std::string>> pendingWaveChannels;
    std::deque<CreatedChannel> createdChannels;
    struct StripLook { std::string canvas, source, name; ofColor color; };
    std::vector<StripLook> pendingStripLooks;
    int pendingChannelWidth = 0;   // 0: none asked
    // (model: the effect's model to insert; for a move, the node it goes after)
    struct EffectEdit { std::string canvas, node, model; bool remove = false, move = false, replace = false; std::string label; };
    std::vector<EffectEdit> pendingEffectEdits;
    // (path: the parameter's, or the control's pin's; text: a new name, or
    // the name to save as)
    struct MacroControlEdit {
        enum class Kind { Add, Rename, Remove, Save, Wrap, Chance } kind = Kind::Add;
        TimelineRef ref;
        std::string trackId, path, text;
        bool overwrite = false;
    };
    std::vector<MacroControlEdit> pendingMacroControlEdits;
    void serviceMacroControlEdits();
    // Each update: every channel track's chance controls (routers named
    // Chance, Level Chance, Relation in its macro: pins on it) into
    // ofxOceanodeTimelineChanceControls. The pins' paths are found again when
    // the patch or the tracks change.
    void serviceChanceControls();
    uint64_t chanceControlsGeneration = 0, chanceControlsSignature = 0;
    // Every channel track with a macro is given its chance controls, once the patch has
    // been still for a while (not in the middle of a preset load): the graph generation
    // seen at the last look, and the tracks already asked for (so a refusal is not repeated).
    uint64_t chanceAutoGeneration = 0;
    std::set<std::string> chanceAutoAsked;
    struct ChanceControlPaths { std::string key, trackId; const ofxOceanodeTimelineSequence* sequence = nullptr; std::string chance, level, relation, clip; };
    std::vector<ChanceControlPaths> chanceControlPaths;
    // A timeline's live Density: the value of the router named "Density" in the timeline's own canvas, found
    // with the chance controls and read at every update into ofxOceanodeTimelineDensity::live.
    std::vector<std::pair<const ofxOceanodeTimelineSequence*, std::string>> densityRouterPaths;
    std::vector<std::pair<const ofxOceanodeTimelineSequence*, std::string>> silenceRouterPaths;
    // Dialogue knobs asked for from the panel (a timeline, "Density" or "Silence"): made at the next update.
    std::vector<std::pair<TimelineRef, std::string>> pendingDialogueKnobs;
    // A loose track graph wrapped into a macro of its own (core's
    // encapsulation, which retargets the timeline's paths); nullptr with `error`.
    ofxOceanodeNodeMacro* wrapTrackGraph(const ofxOceanodeTimelineTrack& track, std::string& error);
    // The paths the last encapsulation moved (old -> new), as core told them.
    std::map<std::string, std::string> lastEncapsulatedPaths;
    std::map<std::string, std::string> harmonySent;   // follower -> the scale it was last given
    // Live input (serviceLiveInput). Tracks by key: canvas, timeline, id.
    std::shared_ptr<ofxOceanodeTimelineLiveQueue> liveQueue = std::make_shared<ofxOceanodeTimelineLiveQueue>();
    bool liveListening = false;
    TimelineRef liveRef;
    std::string liveTrackId;
    std::set<std::string> armedTracks;
    bool recording = false;
    struct LiveTrack {
        TimelineRef ref;
        std::string trackId;
        std::vector<int> slots;        // the note each voice plays (-1: free)
        std::vector<uint64_t> ages;    // when each voice was taken (the oldest is stolen)
        std::set<int> sustained;       // released while the pedal is down
        // The inputs each voice was written to (gate, pitch, velocity), kept
        // over the timeline's writes until released: cleared from these
        // even when the track is gone or its bindings changed since.
        std::vector<std::array<const void*, 3>> written;
    };
    std::map<std::string, LiveTrack> liveTracks;
    std::map<int, std::vector<std::string>> liveHeld;   // a held note -> the tracks it sounds on
    bool liveSustain = false;
    uint64_t liveClock = 0;
    struct Take {
        TimelineRef ref;
        std::string trackId;
        double startBeat = 0.0;
        double lastBeat = 0.0;                           // the playhead at its last event (while playing)
        std::map<int, std::pair<double, float>> open;   // pitch -> its start beat, velocity
        std::vector<ofxOceanodeTimelinePianoNote> notes; // timeline beats
    };
    std::map<std::string, Take> takes;
    struct AuditionOff { std::string key; int pitch; float at; };
    std::vector<AuditionOff> auditionOffs;
    static std::string liveKey(const TimelineRef& ref, const std::string& trackId) { return ref.canvas + "\x1f" + ref.timeline + "\x1f" + trackId; }
    void liveNoteOn(LiveTrack& target, int pitch, float velocity);
    void liveNoteOff(LiveTrack& target, int pitch);
    void captureLive(const TimelineRef& ref, const std::string& trackId, int pitch, float velocity, bool on);
    void commitTake(Take& take);
    bool timelinePlaying(const TimelineRef& ref) const;
    // While retargetAllParameterPaths runs: the paths are nodes that moved.
    bool followChannelNodes = false;
    // `oldToNew` in every timeline whose automation uses one of them, each in
    // its own timeline edit (closed and recorded by the editor).
    void retargetEditedPaths(const std::map<std::string, std::string>& oldToNew);
    // Combined undo: a channel action's canvas edits (those recorded since
    // `canvasBefore`, core's numbering) and strip operations tied to the step
    // it opened in `sequence` (opened here when it didn't), so one undo or
    // redo of that step does both.
    void linkChannelAction(ofxOceanodeTimelineSequence& sequence, uint64_t canvasBefore,
                           const std::vector<SequenceSnapshot::StripOp>& strips = {});
    // The same for every timeline with a channel track playing from `host`.
    void linkChannelActionFor(const ofxOceanodeContainer* host, uint64_t canvasBefore);
    // An entry's patch part, stepped (undo: backwards) around the canvas
    // history; false when the canvas has moved on (other edits since):
    // then only the timeline steps.
    bool stepLinkedPatch(const SequenceSnapshot& entry, bool undo);
    uint64_t canvasSerial() const;
    ofxOceanodeNodeModel* nodeAt(const std::string& canvas, const std::string& name) const;
    struct TrackRequest { TimelineRef ref; std::string trackId; bool duplicate = false; };
    std::vector<TrackRequest> pendingTrackRequests;
    struct MixerTrackRequest { TimelineRef ref; std::string role, folderId; bool group = true; };
    std::vector<MixerTrackRequest> pendingMixerTracks;
    void serviceMixerTracks();
    // Channel tracks' outputs follow their group folders; mixer tracks' names,
    // colours, mute and solo reach their strips. A few times a second.
    void syncMixerTracks();
    uint64_t mixerSyncFrame = 0;   // updates until the next sync
    std::string mixerSyncSignature;
    std::map<const ofxOceanodeNodeModel*, int> highlightedStrips;
    std::map<std::string, std::string> mixerLooksSent;   // what each strip was last given
    // The Song macro's controls (the provider's songControls), each update:
    // its BPM is the tempo of the timeline whose channel tracks it holds,
    // both ways (a change on either side reaches the other); its Track
    // Switch silences channel tracks (switchedOffTracks), as their M does,
    // without touching what is saved; its Pattern is the pattern of that
    // timeline, both ways. Never a timeline edit.
    void serviceSongControls();
    struct SongTempoSeen { float control = 0.0f, tempo = 0.0f; };
    std::map<std::string, SongTempoSeen> songTempoSeen;   // by canvas
    // Its Pattern (from 1), as BPM: the control and the timeline's pattern last seen.
    struct SongPatternSeen { int control = 0, pattern = 0; };
    std::map<std::string, SongPatternSeen> songPatternSeen; // by canvas
    std::set<std::string> switchedOffTracks;               // channelKey of each channel track off
    static std::string channelKey(const ofxOceanodeTimelineTrack& track) { return track.channelCanvas + "|" + track.channelSource; }
    bool isTrackSwitchedOff(const ofxOceanodeTimelineTrack& track) const {
        return !switchedOffTracks.empty() && track.isChannelTrack() && switchedOffTracks.count(channelKey(track)) > 0;
    }
    void serviceTrackRequests();
    std::deque<std::string> channelErrors;
    mutable std::string failedLoadPath; // timeline.json that could not be read
    // Per-update cache of parameter lookups by path (see update()).
    ofxOceanodeAbstractParameter* findParameterCached(const std::string& path) const;
    // The target of an automated path for applyAutomation. One not found is
    // not looked up again for a while (a miss scans its whole canvas: a node
    // left out of a Macro Morphing source, or deleted, would be searched for
    // three times a frame), unless nodes are made or deleted meanwhile.
    ofxOceanodeAbstractParameter* findAutomatedTarget(const std::string& path);
    struct MissingTarget { uint64_t retryFrame = 0, generation = 0; };
    // Moves whenever a node is made or deleted anywhere (the core's
    // ofxOceanodeNode::graphGeneration), or a canvas id changes: a target
    // missing before may be there now, one found may be gone.
    static uint64_t nodeGraphGeneration();
    std::unordered_map<std::string, MissingTarget> missingTargets;
    // Kept across passes (an engine uses its primary's): an entry holds while
    // the node graph's generation stays and its parameter lives (alive); one
    // whose lifetime cannot be told (untracked) only for the pass that found
    // it. A miss is looked up again after a while, or once the graph moves.
    // A tracked entry also holds where it sat in its node's group: one taken
    // out (and kept alive by the node) or moved is looked up again.
    struct CachedParameter {
        ofxOceanodeAbstractParameter* parameter = nullptr;
        std::weak_ptr<void> alive;
        ofxOceanodeNodeModel* model = nullptr; // alive while the generation holds
        size_t index = 0;
        std::string name;   // a rename in place keeps identity and index: the path no longer names it
        bool tracked = false;
        uint64_t pass = 0, retryFrame = 0;
    };
    static bool stillInGroup(const CachedParameter& cached);
    mutable std::unordered_map<std::string, CachedParameter> parameterCache;
    mutable uint64_t parameterCacheGeneration = 0;
    uint64_t parameterCachePass = 0;
    bool parameterCacheActive = false;
    std::unordered_map<std::string, std::vector<ofxOceanodeTimelineParameterBinding*>> bindingsByPathCache;
    std::unordered_map<std::string, ofxOceanodeTimelineTrack*> trackByIdCache;
    struct SharedPianoPlayback {
        const ofxOceanodeTimelineLane* first = nullptr;
        ofxOceanodeTimelineLane lane;
        std::vector<const ofxOceanodeTimelineLane*> noteLanes;
        std::vector<size_t> noteIndex; // each note's index in its own lane
        ofxOceanodeTimelinePianoVoicing voicing;
    };
    struct TrackEvaluationIndex {
        std::unordered_map<std::string, ofxOceanodeTimelineParameterBinding*> bindingById;
        std::unordered_map<const ofxOceanodeTimelineClip*, size_t> clipOrder;
        std::unordered_map<const ofxOceanodeTimelineLane*, ofxOceanodeTimelinePianoVoicing> pianoVoicing;
        std::unordered_map<const ofxOceanodeTimelineLane*, std::shared_ptr<SharedPianoPlayback>> sharedPiano;
        // Drum Grid lanes: the voice count of the instrument they drive (0: none).
        std::unordered_map<const ofxOceanodeTimelineLane*, int> drumOutputWidth;
    };
    // The voice count and kit mode a piano lane plays with: the lane's mono
    // switch, its note group's override, else the instrument it drives.
    // instrumentVoices: the instrument's own count (0: not an instrument).
    // pathsCanvas: the canvas the track's binding paths are relative to
    // (a macro timeline as it is kept), "" when they are absolute.
    void pianoLaneVoicesAndKit(const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineLane& lane,
                               int& voices, bool& kit, int* instrumentVoices = nullptr,
                               const std::string& pathsCanvas = std::string()) const;
    void computeLaneVoicing(const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineClip& clip,
                            const ofxOceanodeTimelineLane& lane, ofxOceanodeTimelinePianoVoicing& out,
                            const std::vector<uint8_t>* sounding = nullptr) const;
    // Per voice slot, the source beat (of clip) where a note of an earlier
    // clip on the track, playing the same gate, ends when it still sounds at
    // clip's start (-inf: none): adjacent clips then share the voices as one
    // clip does, a chord taking the free voices instead of the sounding ones.
    // From the indexed voicings of those clips (built in start order).
    std::vector<double> pianoSlotsHeldAtStart(const ofxOceanodeTimelineTrack& track,
                                              const ofxOceanodeTimelineClip& clip,
                                              const ofxOceanodeTimelineLane& lane) const;
    // One repeat of a lane with chance or mutating notes: its notes (when
    // mutated: same order, changed pitch / start / length) and its voicing,
    // in which only the notes sounding in that repeat take a voice.
    struct PianoRepeatPlayback {
        bool mutated = false;
        ofxOceanodeTimelineLane lane; // the repeat's notes, when mutated
        ofxOceanodeTimelinePianoVoicing voicing;
    };
    // Cached per lane for a few repeats of the current clip start.
    const PianoRepeatPlayback& repeatPlayback(const ofxOceanodeTimelinePlayContext& context,
                                              const ofxOceanodeTimelineTrack& track,
                                              const ofxOceanodeTimelineClip& clip,
                                              const ofxOceanodeTimelineLane& lane,
                                              const SharedPianoPlayback* shared,
                                              int64_t repeat,
                                              const ofxOceanodeTimelineSequence* sequence = nullptr) const;
    // The notes a lane plays in one repeat of the current start, mutated
    // (and, with drift, from the repeat played before).
    // harmony/clip: where pitch mutation in harmony steps (pitchUnit) finds
    // the notes' chords; without them it falls back to semitones.
    // What a Piano Roll lane's Relation (ofxOceanodeTimelineLane::relationTrackId)
    // leaves of the chance of a note starting at `sourceBeat` of `repeat` of
    // its clip: 1 without one. A pure function of the sequence and the play
    // context, so the frame path and the scheduler roll alike.
    // acts: which of the track's Relations (ofxOceanodeTimelineTrack::Relation::acts):
    // 0 those on each note, with what the clip's own (1) leave of the whole
    // clip; 1 those on the whole clip, read where it starts; 2 those on the
    // swell. ask: the Relations being worked out that led here (see RelationAsk).
    struct RelationAsk;
    float pianoRelationScale(const ofxOceanodeTimelinePlayContext& context, const ofxOceanodeTimelineSequence* sequence,
                             const ofxOceanodeTimelineClip& clip, const ofxOceanodeTimelineLane& lane,
                             int64_t repeat, double sourceBeat, float amountScale = 1.0f,
                             const ofxOceanodeTimelineTrack* owner = nullptr, int depth = 0, int acts = 0,
                             const RelationAsk* ask = nullptr, std::string* blame = nullptr) const;
    // Whether a track's Relations on the whole clip (acts 1) keep this clip
    // from playing in this pass: one reading where it starts, one roll.
    bool pianoClipHeldBack(const ofxOceanodeTimelinePlayContext& context, const ofxOceanodeTimelineSequence& sequence,
                           const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineClip& clip, double beat,
                           int depth = 0, const RelationAsk* ask = nullptr) const;
    // Drum Grid tracks in the chance dialogue. drumTrackInDialogue: whether more than a hit's own probability
    // decides the track's hits (Relations, Turns, phrases, Density on notes, its Chance control); without any,
    // the lane plays through its own rolls exactly as before. drumHitSounds: one hit's decision, in place of
    // ofxOceanodeTimelineDrumGrid::probabilityPasses (reading: asked by pianoLevelAt for another track's
    // Relation, with its depth and askers; byDensity: Density alone held it back).
    // (drumPassHits for a given pass, not kept.)
    void drumHitsIn(const ofxOceanodeTimelinePlayContext& context, const ofxOceanodeTimelineSequence& sequence,
                    const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineClip& clip, const ofxOceanodeTimelineLane& lane,
                    int64_t repeat, std::vector<DrumPassHit>& out) const;
    bool drumHitSounds(const ofxOceanodeTimelinePlayContext& context, const ofxOceanodeTimelineSequence& sequence,
                       const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineClip& clip, const ofxOceanodeTimelineLane& lane,
                       const ofxOceanodeTimelineDrumRow& row, const ofxOceanodeTimelineDrumStep& step, int64_t repeat, int64_t cycle,
                       double startBeat, int depth = 0, const RelationAsk* ask = nullptr, bool reading = false, bool* byDensity = nullptr,
                       bool* bySilence = nullptr) const;
    // Whether a Wave track's clip is left out of a pass: the one decision playback and the pass on show share.
    bool waveClipHeldBack(const ofxOceanodeTimelinePlayContext& context, const ofxOceanodeTimelineSequence& sequence,
                          const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineClip& clip, bool* byDensity = nullptr,
                          bool* bySilence = nullptr) const;
    // Whether the timeline's Density, below 1, holds back the phrase of a track that cuts its own at a beat
    // (the draw pianoClipHeldBack makes: for the display's "why").
    bool pianoPhraseThinned(const ofxOceanodeTimelinePlayContext& context, const ofxOceanodeTimelineSequence& sequence,
                            const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineClip& clip, double beat) const;
    // The phrase of a track that holds a beat (ofxOceanodeTimelineTrack::
    // phraseMax): the clip there, or the track's own cut of the timeline in
    // this pass. index: which phrase of the pass (own phrases).
    struct PianoPhrase { double start = 0.0, end = 0.0; int64_t index = 0; };
    PianoPhrase pianoPhraseAt(const ofxOceanodeTimelinePlayContext& context, const ofxOceanodeTimelineTrack& track,
                              const ofxOceanodeTimelineClip& clip, double beat) const;
    // The loudest velocity sounding on a track's Piano Rolls at a beat of its sequence.
    // (depth: how many Relations deep this reading is. The track's own
    // Relations count too, so a track that yields to a third is read as it
    // really plays; past kRelationDepth they are left out. held: the notes'
    // velocity while they are held, not their level shape's level.)
    float pianoLevelAt(const ofxOceanodeTimelinePlayContext& context, const ofxOceanodeTimelineSequence& sequence,
                       const ofxOceanodeTimelineTrack& track, double beat, int depth = 0, bool held = false,
                       const RelationAsk* ask = nullptr) const;
    // Two tracks may hold Relations with each other (a melody that does not
    // start under a chord, chords that do not swell under the melody). Each
    // then hears what the other started EARLIER, so a reading only ever goes
    // back in time. Where both start on the same beat, the track higher in
    // the list is decided first: it is read by its own chance alone, and the
    // lower one reads it. RelationAsk: who is asking, at which beat.
    struct RelationAsk { const ofxOceanodeTimelineTrack* track = nullptr; double beat = 0.0; const RelationAsk* parent = nullptr; };
    static constexpr int kRelationDepth = 32;
    std::vector<ofxOceanodeTimelinePianoNote> repeatNotes(const ofxOceanodeTimelinePlayContext& context,
                                                          const ofxOceanodeTimelineLane& lane, int64_t repeat,
                                                          double sourceLength,
                                                          const ofxOceanodeTimelineHarmony* harmony = nullptr,
                                                          const ofxOceanodeTimelineClip* clip = nullptr,
                                                          bool repitch = false) const;
    // Drift: per lane, the last few repeats played (epoch, repeat) in order.
    using PianoDriftStep = std::pair<std::pair<uint64_t, int64_t>, std::vector<ofxOceanodeTimelinePianoNote>>;
    // Where content plays: the copy (PlayContext::instanceKey) and the id of
    // a track, clip or lane in it. Ids, not pointers, so one shared content
    // can be followed separately in each copy.
    using PlayKey = std::pair<uint64_t, std::string>;
    struct PlayKeyHash {
        size_t operator()(const PlayKey& key) const {
            return std::hash<std::string>{}(key.second) ^ (key.first * 0x9e3779b97f4a7c15ULL);
        }
    };
    // Everything playback remembers between evaluations, kept off the data.
    struct PlaybackState {
        // A few repeats of each piano lane (or shared piano pool) around the
        // playhead, by (epoch, repeat).
        std::unordered_map<PlayKey, std::map<std::pair<uint64_t, int64_t>, PianoRepeatPlayback>, PlayKeyHash> repeatVoicing;
        std::unordered_map<PlayKey, std::vector<PianoDriftStep>, PlayKeyHash> pianoDrift;
        // The last few repeats of a lane a Relation reads, as they play.
        std::unordered_map<PlayKey, std::vector<PianoDriftStep>, PlayKeyHash> relationNotes;
        // Solo set by a track's Toggle lanes. Never saved; held after the
        // block until a lane or the user sets it again.
        std::unordered_map<PlayKey, bool, PlayKeyHash> drivenSolo;
        // The chance controls' serial these rolls were made under
        // (ofxOceanodeTimelineChanceControls::serial): another, and they go.
        uint64_t chanceSerial = 0;
        // Whether a clip's own Relations hold it back (pianoClipHeldBack),
        // by clip, for one epoch. relationTies: counts the same-beat ties
        // settled by track order (an answer that met one is not kept: it
        // depends on who asked).
        std::unordered_map<PlayKey, std::pair<uint64_t, bool>, PlayKeyHash> clipHeldBack;
        uint64_t relationTies = 0;
        // What a track's Relations of one kind leave at one beat of one clip
        // (pianoRelationScale), for one epoch: a chord's notes ask the same
        // thing, and a reading back in time asks it again at every step.
        std::unordered_map<uint64_t, float> relationScales;
        uint64_t relationScalesEpoch = 0;
        // The answers that met a tie, by who asked as well (the chain of askers): the same question from the
        // same askers is not worked out twice.
        std::unordered_map<uint64_t, float> relationScalesAsked;
        std::unordered_map<uint64_t, std::pair<uint64_t, bool>> clipHeldBackAsked;
        // A track's own phrases in one pass: where each ends (pianoPhraseAt).
        std::unordered_map<PlayKey, std::pair<uint64_t, std::vector<double>>, PlayKeyHash> phraseEnds;
        // pianoPassNotes, by lane and repeat, with the pass and chance controls they were laid out for.
        // turnWinnersIn, by region and step, with the epoch they were drawn for.
        std::unordered_map<PlayKey, std::pair<uint64_t, std::vector<std::string>>, PlayKeyHash> turnWinners;
        struct PassNotes { uint64_t stamp = 0; std::vector<PianoPassNote> notes; };
        std::unordered_map<PlayKey, PassNotes, PlayKeyHash> passNotes;
        // drumPassHits, the same way.
        struct PassHits { uint64_t stamp = 0; std::vector<DrumPassHit> hits; };
        std::unordered_map<PlayKey, PassHits, PlayKeyHash> passHits;
        void clearRolls() { passHits.clear(); repeatVoicing.clear(); pianoDrift.clear(); relationNotes.clear(); clipHeldBack.clear(); relationScales.clear(); relationScalesAsked.clear(); clipHeldBackAsked.clear(); phraseEnds.clear(); passNotes.clear(); turnWinners.clear(); }
    };
    mutable PlaybackState playback;
    uint64_t rollRevision = 0;   // counts invalidateEvaluationIndexes (rollStamp)
    // The pass the frame plays (set from the transport each update).
    ofxOceanodeTimelinePlayContext playContext;
    // Sets each track's driven solo from its Toggle lanes bound to it at this
    // beat. True when some track's solo changed.
    bool applyLaneTrackSolos(double beat);
    // Per-session salt so a fresh launch does not replay the same rolls.
    uint64_t clipChanceSalt = 0;
    struct PianoPitchRangeIndex {
        std::string valueType;
        int low = 127;
        int high = 0;
    };
    mutable std::unordered_map<const ofxOceanodeTimelineTrack*, TrackEvaluationIndex> trackEvaluationIndexes;
    std::unordered_map<std::string, PianoPitchRangeIndex> pianoPitchRangesCache;
    std::unordered_map<std::string, int> pianoInputPriorityCache;
    // Parameter paths routed as Pitch/Velocity/Gate of one piano lane. The
    // scheduler takes such a group whole or not at all.
    std::vector<std::vector<std::string>> pianoRoleGroupsCache;
    std::vector<std::string> automationPathOrderCache;
    std::unordered_set<const ofxOceanodeTimelineParameterBinding*> zeroWhenInactiveBindingsCache;
    std::unordered_set<std::string> continuouslyEvaluatedPathsCache;
    // State-capture curves let a stopped transport be auditioned from the node
    // GUI: an external parameter edit becomes a temporary live override until
    // the next capture commits it as a point (or playback resumes).
    std::unordered_map<std::string, std::string> stateCaptureLastAppliedValues;
    // Global Tracks (an engine's): one channel per parameter whose value
    // differs between the keyframes of a global clip, rebuilt with the
    // evaluation indexes. Numeric channels interpolate; the others hold the
    // keyframe before the playhead. A path that is not a control
    // (globalControlOf; older keyframes stored some) is never written.
    struct GlobalChannel {
        std::string path;                        // absolute
        int kind = 0;                            // 0: not resolved yet, 1: interpolated, 2: held, 3: not a control
        bool logarithmic = false;                // interpolated: geometric glide
        std::vector<std::vector<float>> numbers; // per keyframe (interpolated; empty where absent)
        std::vector<const std::string*> texts;   // per keyframe (into the keyframes' maps; null where absent)
        // A path not found (its node left out of a Macro Morphing source, or
        // deleted) is looked up again from this frame on, or as soon as the
        // node graph changes from this generation (ofxOceanodeNode::
        // graphGeneration), not on every pass: a miss scans its whole canvas.
        uint64_t retryFrame = 0;
        uint64_t retryGeneration = 0;
        // The parameter it last found (compared, never dereferenced): another
        // one (its node made anew) is written even if the value has not moved.
        const ofxOceanodeAbstractParameter* foundParameter = nullptr;
    };
    struct GlobalClipChannels {
        // The played timeline's copy, or the copy of a timeline its clips
        // place (a PlayedMacro's): that one plays where a clip places it.
        const ofxOceanodeTimelineSequence* sequence = nullptr;
        const ofxOceanodeTimelineTrack* track = nullptr;
        const ofxOceanodeTimelineClip* clip = nullptr;
        std::vector<double> beats;
        std::vector<ofxOceanodeTimelineCurveTension> eases; // per keyframe: to the next one
        std::vector<GlobalChannel> channels;
    };
    // The played timeline's clips first, then the placed timelines', outer
    // ones first: an outer Global Track moving a parameter keeps it.
    std::vector<GlobalClipChannels> globalChannelsCache;
    bool globalChannelsValid = false;
    // Which placement (macro clip and repeat) last played each placed
    // timeline's Global Track, by timeSourceId: when another one starts, the
    // track writes its values again (whatever happened in between).
    std::unordered_map<std::string, uint64_t> globalPlacementSeen;
    // What a Global Track last computed for a path. A value is written only
    // when it differs from this, never because the parameter does: a
    // parameter stays editable by hand wherever the track's value holds
    // still (stopped, or between two equal keyframes).
    // blended: the last write went through the parameter's automation filter
    // (a MacroMixer morph blending the track in), so it was not the track's
    // own value and the next write is due whatever the track computes.
    struct GlobalApplied { std::vector<float> numbers; std::string text; bool blended = false; };
    std::unordered_map<std::string, GlobalApplied> globalLastApplied;
    uint64_t globalLoadCountSeen = 0;
    // A Global Track writes a value only when it differs from what it last
    // wrote, so a repeat of a pass (the host applies again after the morph
    // engines and after the nodes ran) with the same inputs writes nothing:
    // it is skipped. Its inputs: the evaluation it follows, the playhead, the
    // node graph, the automation filters, the channels and the preset loads.
    struct GlobalPassKey {
        uint64_t evaluation = 0;
        double beat = 0.0;
        uint64_t nodes = 0, filters = 0, channels = 0, loads = 0;
        bool operator==(const GlobalPassKey& other) const {
            return evaluation == other.evaluation && beat == other.beat && nodes == other.nodes &&
                   filters == other.filters && channels == other.channels && loads == other.loads;
        }
    };
    GlobalPassKey globalPassKey;
    bool globalPassDone = false;
    // A channel reached in the last full pass had an automation filter (a
    // morph blending it in): what it writes moves, so repeats run.
    bool globalPassFiltered = false;
    uint64_t evaluationCount = 0;     // goes up with every evaluateAutomation
    uint64_t globalChannelsBuild = 0; // goes up with every rebuildGlobalChannels
    // The parameters a Global Track is moving right now (the playhead is
    // between two keyframes that differ for them), with their track's
    // colour: the node GUI marks them like a track's own parameters. Kept by
    // the primary, noted by its engines on every pass.
    std::unordered_map<std::string, ofColor> globalMovingColors;
    uint64_t globalMovingFrame = std::numeric_limits<uint64_t>::max();
    void noteGlobalMoving(const std::string& path, const ofColor& color);
    void rebuildGlobalChannels();
    void applyGlobalTracks();
    // Paths bound by curve lanes of state-capture clips (the only readers of the map above).
    std::unordered_set<std::string> stateCapturePathsCache;
    uint64_t evaluationIndexesSignature = 0;
    std::unordered_set<std::string> stateCaptureManualOverrideKeys;
    bool evaluationIndexesValid = false;
    // Within one update pass (beginParameterCache to endParameterCache) only
    // this manager edits its model, and it invalidates the indexes when it
    // does: the model is hashed once per pass, not once per call.
    bool evaluationHashedThisPass = false;
    // Instrument roles are adopted when the model changed, else now and then.
    uint64_t adoptedInstrumentsSignature = 0;
    uint64_t adoptedInstrumentsFrame = 0;
    // Whether any track of a sequence is soloed, cached for the pass (solos
    // change through the GUI between passes, or through applyLaneTrackSolos,
    // which clears it).
    mutable std::unordered_map<const ofxOceanodeTimelineSequence*, bool> anySoloCache;
    bool anySoloCacheActive = false;
    // The node GUI asks this for every visible parameter. Cache path -> color
    // once per frame instead of scanning every track/binding for every row.
    void rebuildParameterTrackColorCache() const;
    mutable std::unordered_map<std::string, ofColor> parameterTrackColorCache;
    mutable uint64_t parameterTrackColorCacheFrame = std::numeric_limits<uint64_t>::max();
    // beatToSeconds(): seconds at each tempo point (see there).
    mutable std::vector<double> tempoSecondsAtPoint;
    mutable uint64_t tempoSecondsCacheSignature = 0;
    mutable bool tempoSecondsCacheValid = false;
    // True when a tempo map applies; refreshes tempoSecondsAtPoint if it changed.
    bool refreshTempoCache() const;
    // Seconds from tempo point i - 1 to `fraction` of the segment ending at point i.
    double tempoSegmentSeconds(size_t i, double fraction) const;
    // A piano roll narrows its pitch parameter's range to the keys it shows;
    // the original range is kept here and restored when no piano roll drives
    // that parameter any more.
    struct SavedParameterRange {
        std::string valueType;
        float floatMin = 0.0f, floatMax = 0.0f;
        int intMin = 0, intMax = 0;
        std::vector<float> floatVectorMin, floatVectorMax;
        std::vector<int> intVectorMin, intVectorMax;
    };
    mutable std::map<std::string, SavedParameterRange> savedPianoRanges;
    ofxOceanodeAbstractParameter* pendingNoteGroupSetupParameter = nullptr;
    // Drops dangling roles, removes empty groups and keeps each group's
    // members adjacent (in pitch, gate, velocity order) in the binding list.
    void normalizeNoteGroups(ofxOceanodeTimelineTrack& track);
    // The two halves of a clip cut at a timeline beat (see splitClip).
    bool computeClipSplit(const ofxOceanodeTimelineClip& original, double timelineBeat,
                          ofxOceanodeTimelineClip& left, ofxOceanodeTimelineClip& right) const;
    // The content of both parts of a cut at source beat `cut`: left keeps
    // [0, cut) (one-shots only), right gets [cut, end) then, when repeating,
    // [0, cut) -- the content rotated to start at the cut.
    void cutClipContent(const ofxOceanodeTimelineClip& original, double cut, bool repeating,
                        ofxOceanodeTimelineClip& left, ofxOceanodeTimelineClip& right) const;
    // Rewrites the lanes so the content starts where it plays from, and
    // clears contentOffsetBeats: before edits that cut or re-lay content.
    void bakeContentOffset(ofxOceanodeTimelineClip& clip) const;
    // The first sourceBeats of a one-shot clip's content leave its lanes
    // for hiddenStart (the clip's content and length shrink by as much; its
    // start is the caller's), and come back: joinHiddenStart is the exact
    // inverse while the content at the seam has not been edited, and keeps
    // both sides when it has.
    void hideClipStart(ofxOceanodeTimelineClip& clip, double sourceBeats) const;
    void joinHiddenStart(ofxOceanodeTimelineClip& clip) const;
    // Rewrites a clip's lanes as their time-mirror, so the clip plays what it
    // played backwards (same start, length, repeat and tempo).
    void mirrorClipContent(ofxOceanodeTimelineClip& clip) const;
    // The content offset at which a clip played backwards over mirrored
    // content plays exactly what it played forwards at `offset`.
    double reversedContentOffset(const ofxOceanodeTimelineClip& clip, double offset) const;
    // The root transport's state as this manager plays it: its position
    // wrapped into this manager's loop (the loop's pass as loopCount), the
    // loop in the state. The root transport itself never loops, so every
    // timeline linked to it loops on its own while it runs on. Identity
    // while the loop is off or the position is before it.
    ofxOceanodeTransportState loopedState(ofxOceanodeTransportState state) const;
    // This manager's loop and kept playhead, as loopedState applies them.
    ofxOceanodeTransport::LoopView loopView() const;
    static bool& loopsSuspendedFlag() { static bool flag = false; return flag; }
    // Points every piano-roll lane that uses any of affectedBindingIds at the group's roles.
    void syncNoteGroupLanes(ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineNoteGroup& group,
                            const std::vector<std::string>& affectedBindingIds);
    void updatePianoGateOwnership(bool isPlaying);
    // Toggle, Multi Gate, Multi Value and Step lanes whose clip is under the
    // playhead but stops being heard (its track muted or left out by a solo,
    // the clip or lane muted) write their rest once, as a clip its chance
    // leaves out does; otherwise a gate left at 1 stays at 1.
    void releaseSilencedRests(const ofxOceanodeTransportState& transport);
    // Gives note groups that never had a Duration / Filter role their
    // instrument's input (see ofxOceanodeTimelineNoteGroup::durationDecided).
    // Not an undoable edit: history snapshots get the same role.
    void adoptInstrumentDurations();
    // which: 0 Duration, 1 Filter, 2 Stutter.
    bool setNoteGroupKitRole(const std::string& trackId, const std::string& groupId,
                             const std::string& bindingId, int which);
    bool setNoteGroupKitRole(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& groupId,
                             const std::string& bindingId, int which);
    std::unordered_set<std::string> playingPianoGatePaths;
    // Gates closed by the last updatePianoGateOwnership().
    std::vector<std::string> releasedPianoGatePaths;
    // Gates closed once since playback stopped (or the engine was made or
    // reloaded): a gate a preset left open is shut while stopped, so the first
    // note on play is a fresh rising edge. Live input owns them afterwards.
    std::unordered_set<std::string> restedGatePaths;
    // Rest values of the gate-type lanes heard last frame, by parameter path.
    std::unordered_map<std::string, std::string> soundingRestPaths;
    ActiveValueMap activeAutomationValues;
    bool bpmAutomationEnabled = false;
    bool bpmLaneCollapsed = true;
    bool bpmLaneVisible = false; // hidden by default; toggled from the ruler
    float bpmMinimum = 20.0f;
    float bpmMaximum = 300.0f;
    std::vector<ofxOceanodeTimelineCurvePoint> bpmAutomationPoints;
    std::vector<ofxOceanodeTimelineCurveTension> bpmCurveTensions;
    std::string bpmInterpolation = "Linear";
    ofxOceanodeTimelineTempoWander bpmWander;   // the global tempo lane's Wander settings (as a timeline's play.bpmWander)
    ofxOceanodeTimelineTempoLive bpmLive;       // and its LFOs (as play.bpmLive)
    // The tempo curve this manager gave its transport (the root's, or a free
    // engine's own), made again when the lane, the LFOs or the loop change:
    // with LFOs, or on the root with points to repeat in the timeline's loop.
    // updateTempoCurve: once per pass, before anything reads the transport.
    std::shared_ptr<const ofxOceanodeTempoCurve> liveTempoCurve;
    std::weak_ptr<ofxOceanodeTransport> liveTempoTransport;   // the one it was given to
    void updateTempoCurve();
    void dropTempoCurve();
    float liveBpmSent = 0.0f;   // what the nodes were last told (container->setBpm)
    bool loopEnabled = false;
    bool playOnPresetLoad = false;
    int projectChannels = 2;
    struct AdoptRequest { TimelineRef ref; std::string canvas, node; bool route = false; };
    std::vector<AdoptRequest> pendingAdoptions;
    struct ChannelMemo {
        uint64_t frame = ~uint64_t(0), revision = 0;
        std::unordered_map<std::string, ofxOceanodeNodeModel*> nodes;
        std::unordered_map<const ofxOceanodeNodeModel*, std::pair<ofxOceanodeNodeModel*, int>> links;
    };
    mutable ChannelMemo channelMemo;
    bool settleAfterLoad = false;   // a timeline was loaded: the next update settles what follows from it
    std::unordered_map<const ofxOceanodeTimelineSequence*, uint64_t> reharmonizeGates;   // reharmonize: what it last found in step
    void freshChannelMemo() const;
    const std::pair<ofxOceanodeNodeModel*, int>& channelLink(ofxOceanodeNodeModel& node) const;
    std::map<std::string, int> mixerIndexMoves;   // mixer tracks' buses and returns found elsewhere (trackId|saved index)
    double loopStartBeat = 0.0;
    double loopEndBeat = 4.0;
    bool loopWrappedThisFrame = false;
    // Loop wrapping is an edge-triggered transport operation. Remembering
    // the previous evaluated beat prevents a wrapped transport from being
    // wrapped again (or from being interpreted as an ordinary forward jump)
    // while the audio provider is being resynchronised.
    bool hasEvaluatedTransportBeat = false;
    double lastEvaluatedTransportBeat = 0.0;
    // Whether the last evaluated frame was playing: the first playing frame
    // after it chases curve values into the gaps between clips.
    bool playingAtLastEvaluation = false;
    // Back-to-back repeated notes/steps/gate blocks (one ends exactly where
    // the next, equal one starts) get a short gate-off at the join so they
    // retrigger instead of merging into one long gate (overlapping ones do
    // merge). In timeline beats; long enough (>= 1.2 frames, >= 10 ms) that
    // the per-frame path always sees it, and the scheduler uses the same value.
    double retriggerGapBeats = 1.0 / 48.0;
    // The gap of lanes whose targets are all scheduled (a few milliseconds).
    double scheduledRetriggerGapBeats = 1.0 / 160.0;
    int timeSignatureNumerator = 4;
    int timeSignatureDenominator = 4;
    bool schedulingEnabled = true;
    double masterGridBeats = 0.25;
    // The longest window; the scheduler uses less while frames are short.
    double schedulingLookaheadMs = 120.0;
    bool schedulingLookaheadAdaptive = true;
    // Longest recent frame interval, decaying over a few seconds.
    double frameIntervalPeakSeconds = 1.0 / 60.0;
    // Selected before the frame's evaluation; the scheduled lanes' paths.
    std::vector<std::string> schedulablePathsThisFrame;
    std::unordered_set<std::string> fastRetriggerPaths;
    // Seconds before this frame's instant that each discrete path took its
    // value, while frame-stepped (offline renders); empty otherwise.
    std::unordered_map<std::string, double> frameStepBackdates;
    bool hasScheduleCursor = false;
    // invalidateSchedule() was called: the next runScheduler() corrects what
    // was queued, once the transport position it must correct towards is known.
    bool scheduleInvalidationPending = false;
    double scheduleCursorBeat = 0.0;
    // Loop pass the cursor belongs to (it can already be in the next pass,
    // when events past the loop end were scheduled before the wrap).
    uint64_t scheduleCursorPass = 0;
    uint64_t lastSeenLoopCount = 0;
    bool hasSeenLoopCount = false;
    bool scheduleUsesTempoMap = true; // false while an external clock sets the tempo
    uint64_t lastSeenTransportGeneration = 0;
    bool hasSeenTransportGeneration = false;
    std::map<std::string, ScheduledPathState> scheduledPaths;
    // Paths whose backend is driven by the scheduler: their ordinary
    // frame-rate send is suppressed (the value still reaches the parameter,
    // the GUI and the node graph as usual).
    std::set<std::string> scheduledBackendPaths;
    // The registered backends (not owned -- see addWaveAudioProvider above).
    ofxOceanodeTimelineWaveAudioFanout waveAudioFanout;
    // What the Wave tracks are reported to: this manager's fan-out while it
    // has a backend (an engine's points at its primary's), else nullptr.
    ofxOceanodeTimelineWaveAudioProvider* waveAudioProvider = nullptr;
    void syncWaveAudioProvider();

    // ---- Macro Morphing Track engines (ofxOceanodeTimelineMorph.cpp) ----
    // The primary's: an engine (a manager playing a copy) has none and asks
    // its primary. One per timeline that has a Macro Morphing Track.
    struct MorphEngine;
    // A live graph of a timeline's morph engine: the source it plays and
    // the canvas of the Macro holding it (where its timelines live).
    struct MorphGraph {
        std::string source;
        const ofxOceanodeContainer* canvas = nullptr;
        std::string canvasId;
    };
    std::vector<MorphGraph> morphGraphsOf(const TimelineRef& ref) const;
    // The timelines of those graphs' canvases, each with the timeline
    // holding the morph track: they play where its clips place them.
    std::vector<std::pair<TimelineRef, TimelineRef>> morphPlacedTimelines() const;
    MorphEngine* findMorphEngine(const ofxOceanodeTimelineSequence& sequence) const;
    // The engine of the timeline `ref`, whose morph track this is, made
    // when it has none. follow: an engine whose track's state was replaced
    // behind it (an undo, a redo, a load) is restored from it; its playing
    // sources go, so only the frame pass asks for that.
    MorphEngine* ensureMorphEngine(const TimelineRef& ref, const ofxOceanodeTimelineTrack& track, bool follow);
    // Once per frame, before the players run: the engines there should be,
    // each told the scene at its timeline's playhead. After them: each
    // engine's update and its outputs.
    void presentMorphScenes();
    void updateMorphEngines();
    // One engine's update and outputs, once per frame.
    // (False: it had updated this frame already, or has no runtime.)
    bool updateMorphEngineNow(MorphEngine& engine);
    // Releases the engines (rootOnly: those of the root canvas's timelines).
    void releaseMorphEngines(bool rootOnly);
    void releaseMorphEngine(const TimelineRef& ref);
    // The engine's live graphs changed: indexes, placements and schedules follow.
    void noteMorphGraphs(MorphEngine& engine);
    // Writes the engine's state into its track when it differs.
    void storeMorphState(ofxOceanodeTimelineSequence& sequence, MorphEngine& engine);
    // The answers of the blocked-node dialog, and the sources waiting on them.
    void applyMorphAnswers(const TimelineRef& ref, MorphEngine& engine);
    // The scene a morph track holds now, for its engine (see presentMorphScenes).
    void presentMorphScene(const TimelineRef& ref, const ofxOceanodeTimelineSequence& sequence,
                           const ofxOceanodeTimelineTrack& track, MorphEngine& engine);
    // Where a morph track's scene is read: the timeline's playhead; a
    // dependent timeline's where a clip places it or its preview plays
    // (false: nowhere, nothing plays).
    bool morphPlayheadBeat(const TimelineRef& ref, double& beat);
    // One pass of the first timeline saved in a source folder, in beats (0: none).
    double morphSourceLength(const std::string& folder);
    // The tempo of a timeline holding a morph track, at a beat: its host's
    // when clips place it, its own when it plays free, else the global
    // transport's (through the tempo lane when one plays).
    float morphHostTempoAt(const ofxOceanodeTimelineSequence& host, double beat);
    // A morph clip at a stretch, as matchMorphClipSourceTempo describes;
    // and every clip `stretchOf` gives one (0: left as it is), the later
    // clips laid out again. False, or 0: nothing changed.
    bool stretchMorphClip(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                          const std::string& clipId, double stretch);
    int stretchMorphClips(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                          const std::function<double(const ofxOceanodeTimelineClip&)>& stretchOf);
    // Whether a Macro still owns this canvas (a macro's container).
    bool macroCanvasAlive(const ofxOceanodeContainer& canvas) const;
    // A source's timelines, by its folder (one spelling per folder).
    struct MorphDocument {
        std::shared_ptr<ofxOceanodeTimelineCanvas> timelines;
        std::string folder;
        bool macroFile = false;          // read from sequence.json (else the preset's timeline.json)
        uint64_t savedSignature = 0;     // as last read from or written to the folder
        uint64_t seenSignature = 0;      // as last looked at (seenAt)
        float seenAt = -1.0f;
        float transportBpm = -1.0f;      // its folder's transport.json (0: none; < 0: not read yet)
    };
    mutable std::map<std::string, MorphDocument> morphDocuments;
    // Writes a document's timelines into its folder's own file.
    bool writeMorphDocument(MorphDocument& document, std::string& error) const;
    // The source's patch, saved from the graph playing it alone (Morph.cpp).
    bool saveMorphSourcePatch(const ofxOceanodeTimelineSequence& host, const std::string& sourceId, std::string& error);
    std::map<std::string, std::string> morphDocumentKeys;   // a folder as spelled -> its key
    MorphDocument* morphDocumentOf(const std::string& folder);
    // The same, read from the folder when no graph of the source has loaded yet.
    MorphDocument* ensureMorphDocument(const std::string& folder);
    uint64_t morphDocumentSignature(const MorphDocument& document) const;
    void dropMorphDocument(const std::string& folder);
    // The documents that differ from their folders (looked at a few times a second).
    std::vector<MorphDocument*> dirtyMorphDocuments();
    // A project load starts from the folders again: a source has one
    // version, its folder's. Edits not written there with Save Source are
    // kept for the session only, never in the project.
    void clearMorphDocuments();
    bool isMorphDocument(const ofxOceanodeTimelineCanvas* timelines) const;
    // The folders of every engine's sources, as the engines spell them.
    std::vector<std::string> morphSourceFolders() const;
    std::string morphSourceFolder(const ofxOceanodeTimelineSequence& host, const std::string& sourceId) const;
    uint64_t morphFrame = 0;
    std::string morphError;
    float morphErrorAt = 0.0f;
    // The frame a Timeline node last published each timeline's routers.
    std::map<TimelineRef, uint64_t> morphPublishers;
    // Last: released first, while everything their graphs call back into is there.
    std::map<TimelineRef, std::shared_ptr<MorphEngine>> morphEngines;
};

class ofxOceanode;
class ofxOceanodeContainer;
namespace ofxOceanodeTimeline {
// Attach after oceanode.setup(), before loading presets or updating nodes.
void setup(ofxOceanode& oceanode);
// Headless attachment: no editor/controller or node registration.
ofxOceanodeTimelineManager& attach(ofxOceanodeContainer& container);
}

#endif
