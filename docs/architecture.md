# Timeline architecture

The timeline separates project data and playback, arrangement interaction, and
content editing. An automation clip can contain several lanes; lane types are
where Curve, Step Sequencer, Piano Roll and the other automation editors live.
An LFO is a lane type whose oscillator is shaped by control sublanes
(`ofxOceanodeTimelineLane::lfoControls`), addressed as `<lane id>#<control>`.

## Ownership

| Component | Owns |
| --- | --- |
| `Timeline/ofxOceanodeTimeline.*` | Serializable tracks, clips and lanes; editing operations; the per-frame engine (update, apply, overrides), tempo, markers and loop |
| `Timeline/ofxOceanodeTimelineSequence.cpp` | `ofxOceanodeTimelineSequence`: one timeline's tracks, clip groups and id counters, with lookups and new ids. Every canvas keeps its timelines in an `ofxOceanodeTimelineCanvas` (the root's `rootTimelines`, a macro's `macroSequences` entry); each editing operation takes the Sequence to edit (an id-only overload acts on an engine's copy, or on the edit target set with `setEditTarget`) |
| `Timeline/ofxOceanodeTimelineEvaluation.cpp` | Value at a beat (`collectActiveValues`), change beats, piano voicing and mutation, evaluation indexes, play context rolls. Both walks (and the Wave pass) run in an engine and visit `playedSequences()`, each sequence in its own beats through its `ofxOceanodeTimelineTimeMap`: the played timeline through the identity map, then each macro clip repeat's placement of a macro timeline (see Macro timelines below) |
| `Timeline/ofxOceanodeTimelineScheduler.cpp` | Sample-accurate scheduling ahead of the playhead, corrections and latency offsets |
| `Timeline/ofxOceanodeTimelinePlayers.cpp` | Timelines by reference (`TimelineRef`: canvas id and timeline id), every canvas's timelines (make, remove, duplicate, look up), timeline tracks (`createTimelineTrack`, `placedTimeline`, cycle checks), `collectMacroSources`, each timeline's clock source, player and engine, time-source registration, timeline windows (see Several timelines below) |
| `Timeline/ofxOceanodeTimelinePersistence.cpp` | `timeline.json`, `sequence.json`, clip files and presets, and the upgrade of documents written before version 15 |
| `Timeline/ofxOceanodeTimelineHistory.cpp` | Undo: one history per timeline, and the global transport's settings apart |
| `Timeline/ofxOceanodeTimelineInternal.h` | Helpers shared by those files (`ofxOceanodeTimelineDetail`); not part of the API |
| `Controls/ofxOceanodeTimelineController.*` | Window layout, arrangement gestures, clip editor shell, dialogs and deferred structural edits |
| `Editors/ofxOceanodeTimelineClipEditorState.h` | Shell focus, open clip IDs, folding and row layout |
| `Editors/ofxOceanodeTimelineLaneEditors.*` | Concrete lane editor instances and lane-type dispatch |
| `Editors/ofxOceanodeTimelineLaneEditor.h` | Properties/canvas/preview interface and frame-local contexts |
| `Editors/ofxOceanodeTimelineLfoEditor.*` | LFO lane properties, result canvas and preview, and its control sublane rows (drawn by the shell under the lane) with their point selection |
| `Editors/ofxOceanodeTimelineBpmEditor.*` | Tempo editor and its drag/popup state |
| `Editors/ofxOceanodeTimelineWaveVolumeEditor.*` | Track volume editor and its drag/popup state |
| `Editors/ofxOceanodeTimelineEditorView.*` | Tempo-aware beat/pixel conversion, snapping and grid policy |
| `Editors/ofxOceanodeTimelineEditorUi.h`, `Editors/ofxOceanodeTimelineLaneEditorUi.*` | Shared layout, grid controls, styling and point-list editing helpers |

All `Editors/` paths above are under `src/Controls/`.

### Files that are parts of another file

An app's Xcode project lists every `.cpp` of the addon by hand, so a long
`.cpp` is split into `.inl` parts that it includes, in order: nothing changes
in any project, and the regression fixture (which leaves
`ofxOceanodeTimelineMacroSequences.cpp` out and stubs it) stays as it is. A
part uses the includes and file-local helpers of the file that includes it,
and is never compiled on its own.

| File | Its parts |
| --- | --- |
| `Timeline/ofxOceanodeTimelineMacroSequences.cpp`: macro timelines and where they are saved, Morph source documents, encapsulation, timelines by reference, targets outside a macro | `Clipboard.inl` (copied nodes' automation, copied tracks and clips), `ChannelTracks.inl` (requests to the audio provider and their service, macro controls, combined undo, delete and duplicate, adopting hand-made tracks), `LiveInput.inl`, `MixerTracks.inl` (returns, groups, master; Song and chance controls), `HarmonyFollow.inl` (Global Pitch, piano tools, reharmonize, audition, fill), `MuteTracks.inl`, `FxTracks.inl` |
| `Controls/ofxOceanodeTimelineController.cpp`: helpers, `draw()` (bars, rows, the track loop), history gestures, scopes | `ControllerAudioFiles.inl` (dropped and browsed files, Wave clips from files, splits), `ControllerRowEdits.inl` (`handleTrackAreaGestures`, `serviceEditRequests`: what `draw()` does after the rows), `ControllerClipDrags.inl` (`serviceClipDrags`), `ControllerPaste.inl`, `ControllerRuler.inl` (jumps, markers, ruler), `ControllerClipEditors.inl` (piano roll and clip settings windows, inspector, Wave clip properties, lane editors), `ControllerClipDialogs.inl` |
| `Controls/ofxOceanodeTimelineControllerTimelines.cpp`: scope bar, timelines tree, New Timeline, "+ Track", player bar, windows | `ControllerChannelPanel.inl`, `ControllerHarmonyRow.inl`, `ControllerChordMap.inl` |

(Each name above is prefixed `ofxOceanodeTimeline`.) `draw()` is still one
function of about 7,000 lines; its track loop shares some thirty locals and
lambdas with the rows drawn around it, which have to become members before it
can move out.

## Per-type editors

Each automation lane type has a concrete editor class in its own header:

| Lane type | Editor | Implementation |
| --- | --- | --- |
| Step Sequencer | `ofxOceanodeTimelineStepEditor` | Step properties, probability painting and repeated-pattern preview |
| Curve | `ofxOceanodeTimelineCurveEditor` | Interpolation, scale/value snapping, point/tension editing and preview |
| Piano Roll | `ofxOceanodeTimelinePianoRollEditor` | Role controls, note selection/dragging, keyboard audition, velocity/probability strips and preview |
| Number | `ofxOceanodeTimelineNumberEditor` | Shared `HeldValueEditor` mechanics for held numeric entries |
| Dropdown | `ofxOceanodeTimelineDropdownEditor` | Shared `HeldValueEditor` mechanics with bound option names/indices |
| Multi Slider | `ofxOceanodeTimelineMultiSliderEditor` | Dense value grid controls, painting and preview |
| Multi Curve | `ofxOceanodeTimelineMultiCurveEditor` | Curve tabs, the other curves behind the edited one; edits through a Curve editor |
| Multi Value | `ofxOceanodeTimelineMultiValueEditor` | Shared `RegionEditor` mechanics with numeric region values |
| Multi Gate / Toggle | `ofxOceanodeTimelineMultiGateEditor` | Shared `RegionEditor` mechanics for on/off regions |
| Drum Grid | `ofxOceanodeTimelineDrumGridEditor` | Kit rows (headers with M/S/length left of the zone, where the piano keyboard sits), step toggling/painting, per-row velocity/pitch/probability/ratchet/nudge/duration strip with full-word tabs, Row properties tab (`extraTabLabel`/`drawExtraTab`), row and step menus, dot-grid preview |

The Number/Dropdown and Multi Value/Multi Gate pairs reuse algorithms through
small shared base classes, with a separate state instance per concrete type.
Toggle remains a single-row Multi Gate, matching the model.

The shell calls `drawTargets`, `drawProperties`, `drawCanvas` and `drawPreview` through
`ofxOceanodeTimelineLaneEditor`. Each editor owns its transient interaction
state. Piano note selection and keyboard audition live in the Piano Roll
editor; curve and held-value point indices live in their respective editors;
region drag state lives in the region editors. The controller no longer draws
these editors or their miniature clip contents through a per-type branch.

The shell owns the clip header, lane folding/resizing, lane focus, common clip
properties and the playhead overlay. It keeps the existing rule that only the
focused lane handles editing gestures. Editors receive a narrow context for
one call, never the controller. They borrow model objects without retaining
pointers into vectors between frames. Persistent content remains in the model,
using the existing JSON format and playback/evaluation code.

An editor can report a request to open its note-group dialog; the shell handles
that request. Add/remove lane and clip operations
stay at the controller's deferred mutation point so drawing cannot invalidate
track, clip or lane vectors mid-iteration. The controller forwards selection
cleanup and track removal to the editors without accessing their private state.

## Global Track

Saved tracks use `isGlobalTrack` and clips use `globalKeyframes`. To update
older presets, run `python3 scripts/migrate_global_tracks.py /path/to/Presets`
to preview the changes, then repeat with `--apply`. The script visits JSON
files recursively, renames the former fields and default labels, and keeps
a `.before-global-track` backup of each changed file. Custom names and
captured parameter values are preserved; the runtime reads the new schema.

A Global Track (`ofxOceanodeTimelineTrack::isGlobalTrack`, one per
timeline, made from the toolbar's + Track menu) has no bindings
and its clips no lanes: a clip holds keyframes of the whole patch
(`globalKeyframes`, in the clip's source beats, so clip timing applies to
them as to any content). `addGlobalKeyframe` stores the automation text of
every control a Node Snapshot can hold (`ofxOceanodeNode::canSnapshotParameter`)
in the sequence's canvas and the macros in it, by path, leaving out
parameters a track of any timeline drives. What a control is, is the core's
rule for a MacroMixer morph (`ofxOceanodeMorph::isControl`, through
`globalControlOf`): a value the user sets. Portal values, a Macro's pins
(the routers inside it are stored instead), routers fed through their
Macro's pin, parameters with an incoming connection, read-only ones, those
that take no cable and those a node marks `MorphHint::Skip` or `Structural`
are left out: something else produces them, or they are configuration. A
beat outside an unstretched clip grows the clip to it.

Playback is an engine's last apply step (`applyGlobalTracks`). Per global
clip it keeps one channel for each path whose value is not the same in every
keyframe (`rebuildGlobalChannels`, with the evaluation indexes); the others
are never written, and neither is a path that is not a control (keyframes
made before capture followed that rule hold some). Floats, ints and numeric
vectors interpolate between the keyframes around the playhead by the
MacroMixer's interpolation (`ofxOceanodeMorph::blend`, through
`blendGlobalNumbers`): vectors of different lengths are resampled into each
other, integers round, and a parameter its node marks `MorphHint::Log`
glides geometrically while its values are positive. Dropdowns, booleans,
strings, colours and parameters marked `MorphHint::Switch` hold the keyframe
before the playhead.
Each keyframe carries the easing of the transition to the next one (`ease`,
a sigmoid tension like a Curve segment's, neutral: linear), which shapes how
far along the way every interpolated parameter is. The clip draws the
keyframes alternately low and high so the line between two of them shows
that easing (the levels mean nothing else), with a handle per transition:
dragged sideways it moves the bend, up or down it changes the steepness,
double-clicked it goes back to linear (`setGlobalKeyframeEase`).
The controller keeps a selection of keyframes as indexes into one clip's
(`globalKeySelection`, with the scope, track and clip they are in), cleared
wherever that clip's keyframes are added, pasted or removed. The clip menu
copies them to the manager's clipboard (`copyGlobalKeyframes`, shared by
every Timeline window), pastes it at a beat (`pasteGlobalKeyframes`: the
values' maps are shared, the stamps new) and removes them
(`removeGlobalKeyframes`); dragging one of several selected moves them
together (`moveGlobalKeyframes`). `+ Key` is filled with the track's colour while a
keyframe plays at the playhead (`globalKeyAtBeat`).
A value is written only when it differs from what the track last computed
for that path (`globalLastApplied`), not when the parameter differs: where
the track's value holds still (stopped, or between equal keyframes) the
parameter stays editable by hand, which is how the next keyframe is set up.
A preset load sets parameters to their saved values while the engine may
live on (the next preset's timeline has the same id), so loading keyframes
from a file (`loadCount`) makes every Global Track forget what it last
wrote and write its values again.
A MacroMixer morph is told which parameters Global Tracks move
(`collectGlobalDrivenParameters`, the extension's
`collectStateDrivenParameters`): it leaves them out of its control morph, as
it does bound ones, and blends the destination's track in through the
parameter's automation filter. While a filter is set the track writes on
every pass, and once more after it is cleared, so the parameter lands on the
track's value when the morph ends.
A path with a binding, or driven by an outer timeline, is left to it.

The Global Track of a timeline placed by a macro clip plays where the clip
plays the timeline: `rebuildGlobalChannels` also makes the channels of every
played copy (`playedMacros`, forward and mirrored; their keyframe paths are
absolute, `makeAbsolute`), and `applyGlobalTracks` reads each copy at the
beat its placement maps the playhead to (`playedSequences` at the playhead,
one placement per timeline, the first found, as the value walk takes them),
so repeats, stretch, content offset and reverse apply. Outside the macro
clips nothing is written and the parameters stay where they are. When
another clip or repeat starts playing the timeline (`globalPlacementSeen`),
the track forgets what it last wrote and writes its values again. The cache
holds the played timeline's clips first, then the placed timelines' with the
outer ones first: where two Global Tracks move the same parameter at the
same beat (a host's keyframes hold the parameters of the macros in it too),
the outer one has it and the inner one leaves it alone.

A keyframe's values are a shared, never-edited map with a stamp that changes
with them, so engine copies and undo snapshots share the data and
`sequenceSignature` hashes beats and stamps only. The controller draws the
keyframes on the clip, serves "+ Key" (track header) and the clip menu's
keyframe actions at its deferred edit point, and drags a keyframe along its
clip there.

## Marker Track

A Marker Track is a track with `isMarkerTrack` (`createMarkerTrack`,
`markerTrackOf`; one per timeline). It has no bindings and no clips:
`createClip`, `addBinding`, `duplicateTrack` and the paste rules refuse it.
Its markers (`trackMarkers`, `ofxOceanodeTimelineTrackMarker`: uid, beat,
title, description, colour) are timeline beats, kept sorted by beat. A
marker's index is its number. Edits find a marker by its `uid`, which stays
put while its number changes. The markers are saved as the track's
`"markers"`. They are not the ruler's markers (`ofxOceanodeTimelineMarker`,
the global transport's). `sequenceSignature` hashes their beats only.

The controller draws the track as a single row, in the track loop's
single-row branch: section fills, then each marker's line and flag. It
handles click (seek), drag (`moveTrackMarker`), and double-click or
right-click (`openTrackMarkerPopup`). A new marker, from the pad's **+**, the
track menu or a double-click, is made at the deferred edit point
(`requestNewTrackMarker`). The popup (`drawTrackMarkerPopup`) is drawn with
the window's other popups and edits the marker in place.

The selected markers are the controller's `trackMarkerSelection`: uids of
the track `trackMarkerSelTrackId`. A click selects one, Shift or
Cmd/Ctrl-click toggles one, and the clip box selection takes the markers it
touches (`trackMarkerScreenRects`, filled as the row is drawn). Dragging one
of several selected calls `moveTrackMarkers`, which moves them by one delta
and keeps the earliest at or after beat 0. Delete and the popup's **Delete N
selected** fill `trackMarkerRemoveUids`, removed at the deferred edit point.
That point also drops uids whose marker is gone (undo, a preset) and clears
the selection on a click elsewhere.

The Timeline node (`Nodes/timelineTransport`) keeps a MARKERS separator and
a Go To Marker int while its timeline has a Marker Track (`updateMarkerPort`).
It saves `"markerPort"` and installs the port in `loadBeforeConnections`,
before the timeline loads, as it does the routers. A change of the value
seeks the timeline (`trackMarkerBeat`, `seekTimeline`).

## Mute Track

A Mute Track (`isMuteTrack`, `createMuteTrack`, "+ Track > Mute track"; any
number per timeline) silences other tracks' mixer strips while one of its
blocks is on. Each clip holds one Toggle lane (a one-row Multi Gate, made by
`createClip`). Its rule says what it targets, by track id: `muteAll` (every
channel track, those added later too, except the ones in `muteTracks`) or
only the tracks in `muteTracks`; returns and groups only when listed (their
tails ring through the gaps otherwise), the master never (it has no gate); a
plain folder listed stands for the channel tracks in it. `muteGlideMs` is the
fade each way. `muteTrackTargets` applies the rule, `setMuteTrackTarget`,
`setMuteTrackAll` (rewrites the list so the targets stay) and
`setMuteTrackGlide` edit it.

The saved track has no bindings (`addBinding` refuses it; a file's are
dropped on load). The engine's played copy gets them
(`ofxOceanodeTimelineMuteTracks.inl`, `bindMuteTracks` from `syncPlayer`, before
`makeAbsolute`): one binding per target strip's mute gate, the audio-graph
provider's `stripMuteGate` (Mixer Pro: a hidden, never saved parameter whose
strip synth glides `\mgate` by `\mglide`), in Max mode, so several Mute
Tracks on one strip add up as OR, and the lanes' `bindingIds` are those
bindings. From there it is ordinary automation: the gate parameter has a
scheduling target, so each block's edges go out timestamped with the notes,
and corrections, loop wraps and latency work as for any lane. The copy's
latency is the track's own minus the glide: a fade out ends on the block's
start (a hit there is already silent), a fade in ends on its end (the next
hit's attack is whole). Blocks back to back have no retrigger gap
(`laneRetriggerGapBeats`). Its bindings are in `zeroWhenInactiveBindingsCache`
whether the track is audible or not: the gates rest open outside its clips,
while stopped and while it is muted.

The copy follows the patch: `muteTracksSignature` (strips found from the
tracks, their gate paths and mixers) joins `sourceSequenceSignature` in
`syncPlayer`'s rebuild test, so a strip moved or a mixer loaded again rebinds
without any edit, and the rule's edits stay out of the saved bindings and
their undo. The strips take the longest glide among the Mute Tracks on them
(`setStripMuteGlide`). A gate a timeline's Mute Tracks drove and no longer
drive (untargeted, or the track deleted) stays bound in the copy to a track
with no clips (`~muteRest`, `muteGatesDriven`), resting open: dropped, the
scheduler's correction would land on the value in effect, closed mid-block.

The controller draws the rule as a button on the pad (`-> All`, `-> All but
1`...) with a popup of the targetable tracks and the glide, and every
targetable track's menu has "Mute tracks" with a tick per Mute Track
(`Controls/ofxOceanodeTimelineMuteTrackUi.h`). The track is single-row in the
Targets view; its clips are edited in the clip editor like any Toggle lane.
Mute Tracks in macro timelines placed by clips are not resolved (only a
timeline's own engine copy binds them). `tests/mute_track_regression.py`.

## Linked clip chance

`ofxOceanodeTimelineClip::chanceLink` (clip menu > Chance follows): a clip that follows
another rolls with that clip's id instead of its own, so on every start both play or both
rest (a Mute gap that only cuts when the hit it frames plays). `setClipChanceLink` gives it
the leader's chance and `setClipChance` on the leader passes it on; set by hand, the
follower unlinks. No chains. Saved when set. Test: tests/clip_chance_link_regression.py.

## Piano Relation

`ofxOceanodeTimelineLane::relationTrackId` (+ `relationMode`, `relationAmount`, `relationLow`, `relationHigh`; Lane tab >
Relation): another track's Piano Roll level, where a note starts, scales that note's chance. `pianoRelationScale` multiplies
into the chance curve's scale at the three places a piano note rolls (`repeatPlayback`'s two, the frame/scheduler walk's one),
so both paths agree; a lane with one is `voicing.chance`. `pianoLevelAt` reads the source track from the model and the play
context only: clip and lane chance, the notes of that repeat (`repeatNotes`, the last few kept in
`PlaybackState::relationNotes`, cleared with the other rolls), each note's own roll, slides. The source is read with its own Relations too (a track that yields to a third is heard as it plays), `kRelationDepth` deep.
A track's Relation has `reads` (0 the source's shaped level, 1 whether one of its clips plays there, 2 the velocity of the note
held there if its swell rolls) and `acts` (0 each note's chance, 1 the whole clip: `pianoClipHeldBack`, one reading at the clip's
start and one roll, kept per clip and epoch in `PlaybackState::clipHeldBack`, and folded into every acts-0 call so all note
rolls see it; 2 the level shape's chance, multiplied into `pianoShapeFactor`'s chance at the playback site and in `pianoLevelAt`).
Two tracks may hold Relations with each other: a reading only sees what the other started at or before the beat read, so it goes
back in time and ends. A tie (the track read is up the chain of askers, `RelationAsk`, at that same beat) is settled by track
order: the higher track counts by its own chance alone, the lower one is not there yet; an answer that met a tie is not kept
(`relationTies`). `pianoLevelAt` copies a repeat's own notes before reading on (reading on may move the kept ones).
A track may read another more than once (up to three readings; setters take `which`). A track that is not audible
(`isTrackAudible`) reads as silent. Phrases: `ofxOceanodeTimelineTrack::phraseMin/Max/Chance/Seed`; `pianoPhraseAt` gives the
phrase at a beat (the clip, or the track's own cut of the pass, kept in `PlaybackState::phraseEnds`); `pianoClipHeldBack` is the
phrase gate (phrase chance, then acts-1 Relations read at the phrase's start) and is folded into every acts-0 call.
`pianoRelationScale` results are kept per epoch (`relationScales`): always when asked from the top, and nested ones unless a tie
was met. The pass on show: `passContext` (a stopped transport's generation and loop count are the ones Play keeps),
`pianoPassNotes` (a lane's notes of a repeat with `sounds`/`swells`, kept in `PlaybackState::passNotes`), `clipPlaysInPass`,
`trackPhrasesInPass`; the clip previews and the roll draw from these. `refreshPianoTools` runs every 6th frame (asking each
generator lane whether it is stale read its settings whole, most of a frame's cost with many such lanes).
Relation mode 2 (Answer) reads the source `after` beats before and now. Turns: `ofxOceanodeTimelineSequence::turns` (regions
of weighted tracks); `turnWinnersIn` draws a region's step (weighted, without replacement, among the audible listed tracks; kept
in `PlaybackState::turnWinners`), `turnsHoldBack` makes every acts-0 `pianoRelationScale` 0 for a listed track without the floor,
so playback, readers and the pass on show all see it. `dialogueStatistics` measures shares and pairwise co-occurrence over passes
to come (it clears the remembered rolls after); `rollStamp` moves with edits and chance controls. UI:
ofxOceanodeTimelineControllerDialogue.inl (the Dialogue row and the matrix window).
Turns weights are rows per step (`weightAt`, `drawnAt` for Hold). `PianoPassNote::why/by` say what silenced a note
(`pianoRepeatPlaysIn`'s `why`, `pianoRelationScale`'s `blame`). Answers that met a tie are kept per chain of askers
(`relationScalesAsked`, `clipHeldBackAsked`): without that, rules on one grid re-asked the same questions without end.
`ofxOceanodeTimelineHarmonyKey::scale` is a key's scale for its notes (`keyScaleAt`, `followSteps`); `scaleTypes()` adds the
Pitchclass bank's scales (`ofxOceanodeChordNames::shared().scaleLibrary`) to the built-in ones. The Dialogue panel
(`drawDialoguePanel`) takes the track graph's place under the tracks while the Dialogue row is selected.
In the change hash; saved only when set. Tests: tests/piano_relation_regression.py, tests/chance_controls_regression.py.

Density: `ofxOceanodeTimelineTurns::density` (`ofxOceanodeTimelineDensity`: amount, curve points, acts, mode, relax, immune,
order; `live` is the "Density" router's value, not saved). `ofxOceanodeTimelineDensityFor(sequence, track, beat, kind)` is the
one resolver (amount x live x curve, acts, immune, the One by one rank; exactly 1 when neutral, and then nothing else runs). It
touches the tracks with a Piano Roll lane and the Wave tracks. Each item has one draw of its own (`ofxOceanodeTimelineDensityDraw`, by identity and
epoch): held back when draw >= d below 1, brought back when draw < d - 1 above 1, so the sets nest. Notes: `pianoNoteSounds`
wraps the one `pianoProbabilityPasses` roll at every site (repeatPlayback, pianoRepeatPlaysIn, pianoLevelAt, the frame walk);
filling re-tests the same roll with the note's own chance as 1 and the Relation scale kept. Clips:
`ofxOceanodeTimelineClipSilenced(sequence, track, clip, context)` wraps `ofxOceanodeTimelineClipChanceSilenced` where the
sequence and track are known (the frame walk, the readers, the pass on show); the clips of tracks without notes (macro, FX,
Wave) keep the bare call. Phrases of a track's own: inside `pianoClipHeldBack` (same stream for thinning and filling). Relax
scales the Avoid amounts in `pianoRelationScale` (part of its cache key). Why: `PianoPassNote::why` 5, `clipPlaysInPass`'s
`byDensity`. `setDensity` invalidates like `setTurn`; in the change hash (not `live`: `serviceChanceControls` reads the router,
clears the rolls and `syncPlayer` hands the value to the played copy; copies of macro timelines placed inside take it at their
next rebuild). Undo restores `turns` (regions and density) with the rest of the sequence. Saved under "turns" as "density", only
when it is not the default. UI: `drawDialogueDensity` and the band of `drawDialogueRow`.

Drum Grid tracks in the dialogue: `drumTrackInDialogue` (Relations, phrases, a Turn that lists it, Density or Silence on notes,
its Chance control); false and the lane plays through `ofxOceanodeTimelineDrumGrid::probabilityPasses` untouched. True and
`rowStateAt` / `rowHits` get a `HitGate` (asked once per hit in `patternHits`, before the ratchets) that calls `drumHitSounds`:
the hit's own roll scaled by the Chance control and `pianoRelationScale` (Turns, phrase gate, Relations; acts 2 counts as acts 0
on a Drum Grid lane), then Density with a draw of the hit's own (shared by a chance group). Both playback sites pass it (the
frame walk and the scheduler's change beats; the rows are copied first, since a decision may read another grid).
`pianoLevelAt` reads a Drum Grid lane as the loudest velocity of the hits whose span covers the beat, with the tie rule.
`drumPassHits` (kept in `PlaybackState::passHits`) is the pass on show for a lane's repeat, with `why`/`by`; `drumHitsIn` the
same for another pass (`dialogueStatistics`). `ofxOceanodeTimelineDensityTouches` counts Drum Grid lanes.

Silence: `ofxOceanodeTimelineTurns::silence` (`ofxOceanodeTimelineSilence`: chance, every, offset, length, immune, seed).
`holds(trackId, beat, epoch)`: the beat is in a window, the track is not immune and the window wins its draw (by the epoch, or
the seed). Checked first in `pianoNoteSounds`, `drumHitSounds` and `waveClipHeldBack`, so nothing fills it; why 6,
`clipPlaysInPass`'s `bySilence`, `silenceInPass` for the row's blocks. `setSilence` invalidates like `setDensity`; in the change
hash; saved under "turns" as "silence" unless default.

Wave tracks in the dialogue: `waveClipHeldBack(context, sequence, track, clip)` is the one decision for a Wave clip, read where
it starts: `ofxOceanodeTimelineClipSilenced` (its chance, Density), `turnsHoldBack`, then `pianoClipHeldBack` (a Wave track's
Relations all count as acts 1: `gatesPhrases`, `pianoRelationScale`). The frame's report to the audio backend (`reportWaveClips`
in `update`) and `clipPlaysInPass` both call it. Read by others: in `pianoRelationScale`'s `left`, a Wave source always takes
the whole-clip branch (1 while a clip of it plays in the pass, with the same tie rule), whatever `reads` says.

## Piano level shape

`ofxOceanodeTimelineLane::pianoShapeKind` (+ chance, low, attack, end, fall, and the oscillator's controls; Lane tab > Level
shape): `pianoShapeFactor` multiplies a sounding note's velocity where the gate value is made (the frame/scheduler walk's
`valueOf`, gate role), over the note from its start to its voicing end; the scheduler steps such a lane's notes every 32nd of
a beat, as it does a slide. Its rolls are by the note's start (a chord together), repeat and clip start. `pianoLevelAt` applies
the same factor, so a Relation reads the shaped level. Nothing is written into the notes. In the change hash; saved as
"pianoShape" only when set. Test: tests/piano_shape_regression.py (through `pianoTrackLevel`).

## Chance controls

`Timeline/ofxOceanodeTimelineChanceControls.h`: a channel track's Chance, Level Chance and Relation, routers by those names in
its macro (the Macro pad shows them; "Add chance controls" makes them: `requestChanceControls`, a `MacroControlEdit` of kind
Chance). `serviceChanceControls` (the primary, each update, after the Song's controls) reads the pins by path (found again
when `nodeGraphGeneration` or the channel tracks change) and publishes one process-wide snapshot: tracks by canvas and source,
lanes by id. Evaluation reads it: `ofxOceanodeTimelineLaneChanceSilenced` (Level Chance on lanes that are not notes), the
three piano note rolls (Chance, and Relation as `pianoRelationScale`'s amount scale), `pianoLevelAt` (a source's own Chance),
and `pianoShapeFactor` (Level Chance on a lane's Shape chance). A published
change moves the snapshot's serial: `PlaybackState::chanceSerial` differing drops the remembered rolls in any manager, engines
included. A track below Chance 1 or with a Relation goes through `repeatPlayback` whatever its voicing's `chance` flag says.
`ofxOceanodeTimelineTrack::relations` (one per other track: mode, amount, low, high; `setTrackRelation`, mode -1 removes):
the Relations of every Piano Roll lane of the track that has none of its own, their scales multiplied in `pianoRelationScale`. Tests: tests/chance_controls_regression.py, tests/piano_relation_regression.py.

## FX Track

`ofxOceanodeTimelineTrack::isFxTrack` (`ofxOceanodeTimelineFxTracks.inl`, UI in
`Controls/ofxOceanodeTimelineFxTrackUi.h`): effects played in blocks on the tracks
it targets, each block drawing which effect it plays. Nothing is patched by hand.

- **Sound path** (made by the audio provider: `createFxReturn`, `addFxEffect`,
  `removeFxEffect`, `setFxRoutes`, `setFxStripRole`). The strips the track targets
  (its rule: `fxAll` / `fxTracks`, as a Mute Track's; channel tracks playing to the
  master and group buses) write into the mixer's FX output `fxSlot` instead of the
  master. That output feeds the track's return node (`fxReturn`, a one-block
  bridge: SC FeedbackNode, so the effects can play back into the mixer that feeds
  it), which feeds a dry strip and every effect's node, each into a strip of its
  own. Parallel, not serial: the effects need no dry/wet control, and one plays at
  a time. Targets play one server block (64 samples) later than untargeted tracks.
- **Crossfades** are the strips' mute gates (the Mute Track's, timestamped): outside
  blocks the dry strip is open and the effects' closed; a block closes the dry strip
  and opens its effect's, gliding `fxGlideMs`, the fade ending on the edges.
- **Blocks** are a clip's one Toggle lane (made with the clip; `fillFxPattern`
  writes "the last N beats of every M bars"). Each block draws: `clip.fxChance` that
  it plays an effect, then one by `clip.fxWeights` (missing: 1). The draw hashes the
  track, clip, block start, repeat and play context (seed 0: salt, generation and
  pass; `fxSeed` > 0: the seed and the pass), so the frame path and the scheduler's
  probes of the next pass agree.
- **Values**: each effect lists parameters its blocks set (`block`, ramping to `end`
  when `ramp`) and that rest elsewhere (`rest`): a repeater's Go, a filter sweep.
  Ramps step every 1/64 beat, each step a change beat (`fxRampBeats`), so they are
  scheduled too.
  A value with `choices` draws one of them per block instead (evenly, from the block's
  key: a repeater's length), held for the whole block.
- **Played copy** (`bindFxTracks`, from `syncPlayer`, like `bindMuteTracks`): the
  copy of the track binds the strips' gates (latency: its own minus the glide); a
  second track (`~fxv:<id>`, `fxRole` 2) binds the values on the grid. Both are
  evaluated by `fxTrackValues` in `collectActiveValues`, not by their lanes (the
  lanes only give the scheduler the block edges). Stopped, muted or soloed out:
  dry, values at rest. Routes a track no longer sets go back to the master.
- **Nodes** are made in the root update (`serviceFxTracks`): a new track's return,
  an added effect (one undo step with the edit). A return or an effect whose node is
  missing (a file written by hand, a duplicated track) is made again from its
  `model`, once per session, outside history.
- Not here: deleting the track leaves its nodes and strips (unrouted, silent).

## Arrangement and scope presentation

Track folders are tracks with `isFolder` (no bindings or clips); a track's
`parentId` names the folder it is in, and the sequence keeps each folder
followed by its contents (`normalizeFolders`). Playback reads mute, solo and
latency through the folders (`isTrackMutedWithFolders`,
`isTrackSoloedWithFolders`, `trackLatencyWithFolders`). The controller draws a
folder as one row with a summary of its contents, hides what is inside a
folded folder, and applies header drags and the Arrange menu through
deferred `moveTrack` requests after the track loop.

Tracks are made from one menu, the toolbar's **+ Track**
(`drawAddTrackMenu`): wave, timeline, Macro Morphing, marker and global
tracks, and folders. `placeNewTrack` then moves the new track to after the
last selected one, among its siblings. Tracks that need a parameter or a
node (automation, piano roll, instrument, chords) are the exception: they
are made from the canvas menus in `ofxOceanodeTimelineAddon.cpp`, since the
editor has no parameter picker.

Macro timelines: every macro canvas can own any number of timelines
(`ofxOceanodeTimelineMacroSequences.cpp`), none of them special. The
macro's entry (an `ofxOceanodeTimelineCanvas`) is made empty on first use,
its timelines' binding paths are relative to the macro's container, and
they are saved as `sequence.json` in the macro's own folder (its preset
folder, or its library definition, through the core's
`loadMacroPreset`/`saveMacroPreset` hooks), without their targets outside
the macro (see Outside targets below). Copies of a library macro share
one list; entries follow the macro's container through a `weak_ptr`, so a
deleted macro's timelines go with it.

A macro track (`macroCanvas`, the macro's canvas relative to its sequence,
and `macroTimeline`, which of its timelines) has macro clips that place that
timeline: start, length, repeat, tempo (stretch) and content offset as on
any clip; the placed timeline depends on the host (see Several timelines
below). To play them, the engine's evaluation index rebuild copies every
macro timeline the played timeline reaches (`playedMacros`, also through
macros inside macros) and makes the copies' paths and canvases absolute, so
bindings, the apply pass, the scheduler and the inspector treat them like
the played timeline's bindings. `playedSequences()` gives each macro clip
repeat a placement: a time map, a window of the played timeline's beats
(split where the content offset wraps) and its own instance key, with the
repeat mixed into the pass so each repeat rolls anew. The value walk
evaluates one placement per macro timeline per beat, and combines the
copies' bindings before the played timeline's, so the host layers on top
with its bindings' modes. Mute, solo and latency are read within each
track's own sequence (`sequenceOf`); the macro tracks' latencies add up
around a copy, and a copy's offset wins on a path the host also drives.
Wave tracks play on any timeline: each engine keys its voices apart
(`waveKeyPrefix`, the timeline's time source id). A placed timeline's Wave
clips play too: after its own timeline, the Wave pass reports every Wave
clip of every timeline the engine places (`playedMacros`), under the placed
timeline's own track key (its time source id, `|`, the track id: the key the
node playing that track selects it by) and a clip id of the engine's (the
clip id, `@`, the engine's prefix), apart from the voices that timeline plays
with alone or placed by another one. They are reported every frame, as a
track's own clips are: active through the time map of the placement playing
at the playhead (the first found when several play one timeline at once),
inactive otherwise, so the backend has the voice and its file before the
playhead enters a placing clip and stops it as it stops any clip. A new
repeat of the placing clip forces the backend's position sync
(`placedWaveWindows`); a voice no longer reported (its clip, track or placed
timeline is gone) is released (`placedWaveVoices`). Clip chance rolls with
the placement's context. Not played: the mirrored copies of reversed placing
clips (they leave Wave clips as written) and a Macro Morphing Track's
sources. `tests/placed_wave_regression.py`.

Inside played macro timelines, gate, toggle and step bindings write their
rest value wherever no clip of theirs plays (`restWhenInactiveCache`, part
of the value at every beat, so the scheduler sends it too): a macro clip's
end, a muted macro track or a skipped clip leave nothing open. Once per
frame `updateMacroGating` switches each gated macro track's macro
(`macroGate`) through the macro node's Active: on from `macroPreRollMs`
(at least the macro's earliest negative latency) before a clip until
`macroTailMs` after it, with the window wrapped at the loop so a loop start
inside a clip keeps it on. Gating owns Active (a binding to it is refused).
The same pass sets the macro node's Snapshot to a clip's `macroSnapshot`
once when the clip comes up (within the pre-roll), again each time it
starts. Both go through the macro node's own parameters
(`macroNodeParameter`), not the core's internals.

Encapsulation: when the selected nodes are automated, the core's canvas
asks whether their tracks stay on the timeline or move into the new macro.
Either way every timeline's paths follow (`retargetAllParameterPaths`,
relative within macro timelines). Moving (`encapsulateParameters`) takes the
tracks driving only the encapsulated nodes out of every timeline of the
canvas, rewrites their paths relative to the new macro, puts them into the
macro's first timeline (`encapsulationTarget`: made for it, named after the
macro, when it has none), and leaves a macro track with one clip in each
source timeline's place. The core keeps the extension's record (one move
per source timeline) with the canvas undo step; `replayParameterMove`
brings the tracks back on undo (removing a timeline the move made, once
empty) and moves them again on redo (skipping tracks a restored macro
already has). Extraction is recorded the same way, paths only.

The controller edits one timeline at a time, the one shown (`shownRef`,
`shownSequence`; `{canvas, ""}` while the canvas shown has none): any
timeline of any canvas, opened from the macro node menu, the timelines
navigator or a canvas's New Timeline, shown on the scope bar with the macro
breadcrumb back (`scopes`, the macro canvases from the root down). Every
model call from the controller and lane editors passes the shown sequence
(`scope(timeline)`; editors get it in their context). The toolbar drives
the timeline shown: its transport (`transportFor`), loop, tempo and meter
(`shownLoop`, `shownBpmLaneTarget`), as its clock source says (below).
Markers are the global transport's, shown on a timeline following it; undo
steps the shown timeline's own history, or the global settings'. With no
timeline on the shown canvas, the window shows how to make one
(`drawEmptyState`); once the canvas has one, it is shown.

A new macro clip's content length is `macroPassLength`: the longest of the
timelines the track's clips play (`carriedTimelines`), not the length of the
one the track names; `fitMacroClipToPass` gives a clip that pass. Its
track is named by `macroTrackName` ("MT:" and the macro node's title), which
`syncMacroTrackNames` keeps current for tracks still named that way. The
controller, between gestures, fits every macro clip on screen whose content
is shorter than the pass, and (keeping the pass last seen in `macroPassSeen`)
the clips that lasted the old pass when it gets shorter.

An unfolded macro track (`macroUnfolded`, saved with the track) draws the
timelines its clips play (`carriedTimelines`: the one placed, then those
carried) as a header row each, with that timeline's tracks as rows under it
(`drawUnfoldedRows` in the controller). A timeline whose id is in the track's
`macroFoldedTimelines` (saved too) shows only its header, with a preview of
its tracks. The timeline's folders are rows as well, folded by the folder
track's own `collapsed`; a timeline's header and a folder's row draw their
preview with the same `drawSummary`. A track's row has no further view of
its own: its arrow (like a double-click on one of its clips) opens the clip
editor, which docks under the row (`dockInnerEditor`). The rows showing their
lanes are kept in `innerOpenRows` (sequence, group, track and the placement
they were opened in), so any number stay open; `editorRowScope` is only the
one holding the editor's focus, and `editorSequence()` never follows a row
that is merely being drawn. The targets a lane offers (`patchTargetPaths`)
are the parameters of the canvas its sequence belongs to
(`resolverFor(scope()).base`), one cached list per canvas, as root paths for
`bindClipTarget`. Tracks of unfolded timelines are selected in
`innerSelectedTracks` (sequence and id), apart from `selectedTracks`; their
menu applies edits to the inner sequence directly, or through
`innerTrackRequests` (duplicate, remove, remove a binding) and its own rename
dialog after the rows are drawn. **Save Macro** on a macro track calls
`saveGlobalMacro` (the macro node's `saveGlobalDefinition`) for a library
Macro, also after the rows. Lane ids repeat between timelines
(`timeline_lane_N` in each), so a docked row's lane editor is drawn inside
`PushID(rowId)`, and what `editorState` keeps per lane (folded lanes,
expanded LFO controls, heights) is kept per unfolded timeline: an
`InnerLaneState` swaps that timeline's `LaneViewState` in while its lanes are
drawn or edited, and sets `laneKeyTag` for the lane being resized. It is closed when no row docked it in a
frame, except in the frame `openInnerClipEditor` ran (`editorRowOpenedFrame`):
a gesture opens it after its row decided what to dock. Rows are resized from
their bottom edge by `rowResizeEdge` (`innerResize`): the track's
`unfoldedRowHeight` (saved; 0 the default). With the editor docked under a
row, `drawEditorSeparator` (a line `kEditorSeparatorHeight` high, in the
track's colour) is that handle, as for a track of the timeline shown. Every
level is tabbed in by `kIndentStep` (`kFolderIndent`, `kUnfoldedIndent`,
`kClipEditorIndent` plus `clipEditorExtraIndent` under an unfolded row), and
a row's indentation is drawn by `drawGutter`: one strip per level the row is
inside, in that level's header colour. The levels are passed down
`drawUnfoldedRows` (`outerLevels`) and, for the lanes of a docked clip editor
and an LFO lane's controls, set in `gutterLevels` by a `GutterScope`. The clip settings window follows `clipSettingsScope` for a clip
of an unfolded row. A new clip asked from one of these
rows keeps its placement in `pendingClipScope`: the New Timeline Clip dialog
(`drawClipPopup`) runs under that `rowScope`, so `createNewClip` writes to the
macro's sequence. Each
macro clip repeat and offset segment is a placement (`macroClipPlacements`,
shared with the macro clip's own preview): a time map from the macro
timeline's beats to the beats shown, composed through nested unfolded macro
tracks. Editing a row's clip, or drawing its clip editor, sets the
controller's `rowScope` to that placement: `scope()` returns the macro's
sequence and `editorView()` carries the map (`ofxOceanodeTimelineEditorView`
draws sequence beat b at `offset + b * ratio`), so the model calls and lane
editors are the ordinary ones. Requests the clip editor defers (lanes,
targets, rename) go to the edited clip's sequence. Unfolded sequences are
recorded in their own history, and undo steps the timeline edited last.
A Wave clip's waveform is drawn by `drawWaveform`, which takes the time map
too, for its own track and for `drawPlacedClip` alike.
A Global Track's keyframes are drawn and hit-tested by one set of routines
(`drawGlobalKeys`, `hitGlobalKeys`, `handleGlobalKeys`) taking the time map,
so its own track (the identity) and an unfolded row (the placement's map)
share them; the keyframe asked for or edited carries its placement
(`globalKeyScope`, `globalKeyEditScope`) to the deferred edit point, which
applies it under that `rowScope`. Each call of `drawUnfoldedRows` also knows
the placement the playhead is in (`outerAtPlayhead`, on screen or not): that
is where a row's **+ Key** stores its keyframe.

Clips and Targets are session-only projections of the same model, selected by
`targetsView` in the controller. Clips draws one arrangement rectangle per clip;
Targets projects clips onto binding rows. Neither projection changes clip
identity, routing, playback precedence or the preset format.

`Editors/ofxOceanodeTimelinePresentation.h` centralizes content summaries,
terminology, clip timing and the shared properties panel. The controller uses
it in automation/audio editors and arrangement menus.
Lane timing is never edited in lane properties. `drawTargets` on the editor
interface lets Piano Roll own its role-specific routing controls separately
from content settings (Drum Grid uses the same role bindings and draws its own
Gate/Pitch routing). Generic lane targets remain in the shell.

A clip's `contentOffsetBeats` rotates where its content starts playing; all
clip-time conversion (`ofxOceanodeTimelineClipTime`) applies it, so editors
and evaluation see the same rotation. Edits that cut or re-lay content
(split, trim, grow left, consolidate, a new content length) first bake the
offset into the lanes (`bakeContentOffset`), and arrangement previews draw
`clipAsPlayed()`, so nothing draws across the wrap. The Tempo field is the
same setting as Stretch, shown as a speed ratio.

`reverseClip` plays a clip backwards at the same speed, in place. Automation
clips get their content rewritten as its time-mirror (`mirrorClipContent`:
curves with sigmoid bends mirrored exactly and Log / Exp segments laid out
as fitted pieces, held values shifted to the segment they mirror, events
and gates mirrored, step, slider and drum patterns mirrored, or first
unrolled when the content holds a partial pattern) with the content offset
at which the mirror plays exactly what the clip played
(`reversedContentOffset`), so playback, scheduling and editors need nothing
new. A macro clip keeps its macro's shared timeline and sets `reversed`:
evaluation keeps a mirrored copy of each played macro timeline and the
placement reads it. Wave clips toggle Reverse. A Stretch drag of the right
edge back past the start reverses the clip from its drag-start state.

`mergeClips` joins two clips of one track into one plain clip (stretch 1, no
repeat or offset): each clip's lanes are laid out as they played (repeats
unrolled, stretch applied, pattern lanes as one pattern over the whole clip),
lanes on the same parameters with the same kind of lane become one lane, and
the later clip's data wins where the clips overlap. The list form merges any
number of clips by folding the pair merge in start order, after checking every
clip first so a refusal changes nothing.

`resizeClipEnd` is the canonical Repeat / Trim / Stretch operation for numeric
length edits and edge drags (`resizeClipStart` is its mirror for the start).
Trim on a clip that shows repeats (`ofxOceanodeTimelineClipTime::showsRepeats`:
more than one pass of its content, or content played from an offset) acts as
Repeat, so the clip keeps them; a clip set to repeat that shows one pass or
less is trimmed as a one-shot. Drag
snapshots restore the clip as it was before each application (its source
mapping and whether it repeats), including group edits, to avoid accumulating
rounding or stretch changes between frames.

The evaluation indexes are rebuilt when `evaluationSignature()` changes: a
hash of every played sequence (tracks, bindings, lanes, play settings), taken
once per update pass (`evaluationHashedThisPass`, reset by `beginParameterCache`
and `endParameterCache`); the GUI's playhead lookups read the last pass's
copies without hashing. Within a pass, whether a
sequence has any solo is cached (`anySoloCache`), the engines share the
primary's parameter cache, instrument roles are adopted only when the model
changed or every few frames, and macro gating queries the placements once per
loop range.

`inspectTarget` rebuilds derived evaluation indexes and calls
`collectActiveValues` with an optional contribution collector. It shares lane
evaluation, clip arbitration, voice allocation, blending and final clamping
with playback; the ordinary playback path does not allocate contribution rows.
Inspection does not apply piano parameter ranges, write target values, alter
source data or schedule events. Shared piano lanes are reported as one voice
pool contribution with their contributing source lane IDs.

## Several timelines and their clock sources

A timeline is named by a `TimelineRef`: its canvas (the canvas id the core
reports, "" for the root) and its id within that canvas (`tl_N`; an empty
id names no timeline). Each canvas keeps its timelines in an
`ofxOceanodeTimelineCanvas` (`timelines`, `nextTimelineNumber`, `base`): the
root's `rootTimelines`, a macro's `macroSequences` entry (shared by copies of
a library macro), saved as `"timelines"` in `timeline.json` and in the
macro's `sequence.json`. `canvasTimelines(canvas)` finds a canvas's list
(making a macro's entry on first use), `timelineFor(ref)` / `findTimeline`,
`refOf(sequence)` and `canvasContainer(canvas)` translate (`canvasContainer`
finds a canvas with timelines through the entries before walking the
graph). A timeline's id comes from the canvas's saved `nextTimelineNumber`,
so a removed timeline's id is never given to a new one: tracks, windows and
time sources that still name it stay unbound.

**There is no main or default timeline.** A canvas has any number of
timelines, none special, and a new project or macro has none
(`timelineExists` is a lookup). `addTimeline` makes one (named, or
"Timeline N"); `removeTimeline` removes it with its tracks (clips placing it
elsewhere then play nothing). Documents written before version 15 kept a
canvas's default timeline at their top level: `upgradeTimelineDocument`
makes it `tl_1` (when it was made on purpose, used, free or set up), names it
in the saved windows, players, clip-follow entries and macro tracks that
referred to it by an empty id, and `updateTimeSources` registers
`root#default` / `<canvas>#default` as hidden aliases of a canvas's `tl_1`,
so nodes saved before keep following it.

Timeline tracks generalize macro tracks: `macroCanvas` is the placed
timeline's canvas relative to the host's (`"."` for the host's own canvas) and
`macroTimeline` which of its timelines. `collectMacroSources` keys sources by
canvas and timeline, skips one that an ancestor (or the playing timeline
itself) already is, and `createTimelineTrack` refuses a timeline outside the
host's canvas or one that reaches the host (`timelineReaches`). Played copies
carry `PlayedMacro::timeline`; `playedMacroAt(track)` looks them up. A new
clip placing a timeline (`createMacroClip`) lasts one pass of it: the end of
its last clip, at least a bar of its own meter (`macroTimelineLength`,
`beatsPerBarOf`), and the placed timeline follows the host's tempo beat for
beat through the clip's stretch (there is no per-clip "own tempo").

Each timeline has `ofxOceanodeTimelinePlaySettings` (`play`): name, clock
source (`free`), tempo (fixed, ratio of the clock, or a BPM lane), loop,
meter, launch quantize, play on load, colour, and (a macro's) whether nodes
inside follow its clips (`nodesFollowClips`, one timeline of a canvas at
most: `setNodesFollowClips` clears the others). The whole struct is saved as
the timeline's `"play"` (`playSettingsToJson`); older files kept the free set
(`"players"`) and the clip-following macros (`"clipFollow"`) apart and are
read into the settings (`legacyFreeTimelines`, `legacyClipFollowTimelines`,
applied as each macro's timelines load).

**The global transport is owned by no timeline.** Its tempo, BPM lane,
meter and markers are the manager's own fields (the preset's, saved at
the top level of `timeline.json`). A timeline follows it unless it plays
free or is placed in another. It is never looped: the loop is each
timeline's own (`play.loopEnabled`, `loopStartBeat`, `loopEndBeat`, whatever
its clock source; files before version 16 kept the global one at the top
level, read into the root canvas's linked timelines).

**Clock sources** (`clockSourceOf`). A timeline placed as clips by any
timeline (`placedTimelines`, placed to first host, refreshed each update pass
and after edits through `invalidateEvaluationIndexes`) is **Dependent**,
whatever its setting. Otherwise it is **Free** (`play.free`) or **Global**
(the default). `followsGlobalTransport(sequence)` says which.

**The primary plays nothing itself.** Its `evaluatedSequences()`,
`playedSequences()` and `collectMacroSources()` return nothing; it keeps
the timelines, the global transport's settings, the players and the undo
histories. Every existing timeline has a **player** (`Player`,
`updatePlayers`): a transport and an **engine**, a second
`ofxOceanodeTimelineManager` with `primary` set that evaluates, schedules
and applies an absolute-path copy of the timeline (`playedSequence`,
`makeAbsolute`, rebuilt when `sequenceSignature` changes) on that
transport. Global: the transport is the root transport itself
(`engineSharesRoot`): the engine reads the global tempo, tempo lane and
meter (adopted from the manager each frame, so lookahead follows the
global map) and never sets them; the loop is the timeline's own, and the
root transport is never given one: the engine wraps the root's position
into its loop itself (`loopedState`, through `playState`: the pass as
`loopCount`, so wraps, lookahead past the loop end and the playhead shown
work as on a looping transport while the global transport runs on). Nodes
following the root see the same loop: each update the primary publishes
every Global timeline's loop and kept playhead on the root
(`publishLoopViews`, `ofxOceanodeTransport::LoopView`, by `timeSourceId`,
and a canvas's first Global timeline also as
`ofxOceanodeTransport::canvasLoopViewId(canvas)`, `""` for the root canvas,
and `canvas#default`); `ofxOceanodeNodeModel::getFrameTransportState`
wraps the root's states through the view of the timeline the node follows
(`applyTimelineLoop`: Auto = its canvas's, else the root canvas's; a chosen
Global timeline's own; Global transport and Clock: none), with the same
pure fold `loopedState` uses (`ofxOceanodeTransport::loopedThrough`). Render
Audio's suspension removes the views. Free: a transport derived from the root's
clock (`ofxOceanodeTransport::makeDerived`) with the timeline's own tempo,
loop and meter (`adoptPlaySettings`). Dependent: a derived transport too, at
its host's tempo now (`hostBpmFor`, through the host's transport) with its
own loop and meter; it is the timeline's **preview**, run only while it
plays or has a pending action (and once more after it stops), so an idle
dependent timeline costs nothing per frame (its transport still takes its
host's tempo). A preview is heard over the timelines placing it: the
primary's `applyAutomation` applies the previewing engines' values last.
Engines read their primary's macro entries (`sequenceEntries`) and run
inner canvases first, so the outer value lands last; on a path several
timelines drive, the engine whose value lands last schedules it and the
others leave it to the frame path (`lastDriverForPath`,
`pathDrivenElsewhere`). A macro canvas's timeline playing free sets its
container's transport override, so nodes inside follow it; it lets go when
it stops being free. Engines share the primary's chance-roll salt, so what
the arrangement shows as rolled out is what plays.

Runtime state keyed by track and binding ids lives in the engine: live
overrides and piano key previews (`setLiveOverride(sequence, ...)`,
`setPianoKeyPreview(sequence, ...)` reach the engine playing the timeline
through `syncedEnginePlaying`; the primary keeps the explicit overrides in
`liveOverrides` and `reapplyTransients` puts them back after a copy
rebuild), state capture (`dropStateCaptureOverride`, `noteStateCaptured`),
driven solos and Wave voices (`releaseWaveClipIfNeeded`, prefixed).

**The primary answers through its engines, on demand.** `updatePlayers`
is two steps the primary can also take between frames: `syncPlayerList`
(the players as they should be, made and dropped without running any) and
`syncPlayer` (an engine's copy rebuilt when its source's signature
changed, its play settings adopted). `syncedEngine(ref)` /
`syncedEnginePlaying(sequence)` give an engine current with its timeline,
making its player if it has none yet. So a playback question asked of the
primary is the engine's answer: `inspectTarget` (the edit target's engine,
else the engine driving the path; the sequence overload absolutizes the
path for the timeline's engine), `isTrackSoloed` (the engine's driven
solos), `isGatedMacroActive`; and a live change made through the primary
reaches the engine at once: `refreshPlaybackEnablement` syncs every copy
and refreshes every engine (a muted lane's gates close now), a lane set to
drive its track's solo applies on the engine, the id-only live override
and key preview overloads go to the edit target's engine, `setTrackSolo`
drops the engine's driven solo, and `invalidateSchedule` on the primary
reaches every engine's schedule (the copy rebuild itself leaves the
schedule alone: the scheduler repairs a direct content change as before).
The primary's `applyAutomation` applies every running engine again (the
host calls it after the nodes ran). The content signature covers what the
copy plays (mutes, hand solos, macro gate and snapshot, binding clamp,
live overrides set on the source...); a driven solo is not content.

`transportFor(ref)` is the root transport for a Global timeline (before its
player exists too), a player's own otherwise (nullptr until its player runs). `playTimeline`, `stopTimeline`
and `seekTimeline` act on it: a transport that is not derived (the global
one) at once, a derived one timestamped (`playAt`, `stopAt`): quantized to
the root's grid while it plays, else the clock's, and at least half the
lookahead ahead. While a start is pending within the window, the engine
schedules from that instant (`schedulingTransport` in `evaluateAutomation`),
so its first events are exact; a pending stop caps the window
(`scheduleHorizonUs`). An engine's Wave voices go to the same audio provider,
keyed apart by `waveKeyPrefix`; clips its copy loses are released
(`releaseWaveClips`).

**Playheads.** `timelinePlayheadBeat` gives a dependent timeline the position
the first playing timeline placing it maps it to (`placedPlayheadBeat`,
searched through the manager and every engine, `forEachPlayingManager`), as a
precomposition's playhead follows the composition playing it; otherwise its
transport's beat. Playing a dependent timeline previews it alone and never
plays its host.

Macros one of whose timelines has `nodesFollowClips` (`clipFollowTimeline`)
get a driven transport (`ofxOceanodeTransport::setDrivenState`) as their
canvas override: `updateClipTransports`, at the end of the primary's
`evaluateAutomation`, sets it to the first placement of that timeline's copy
at the playhead of a playing engine (beat, host tempo over the map's ratio,
restart when the placement changes).

`updateTimeSources` registers every timeline with the root transport as a
time source (`timeSourceId(ref)`: `canvas#timeline`, `root#tl_1` for the
root canvas's first): the root transport itself for a Global one, the
player's transport otherwise, all listed (a Global one is followed through
its loop view); a canvas's `tl_1` is registered a second time as
`canvas#default`, hidden, for nodes saved before version 15.

The **undo histories** are the primary's: one per timeline
(`sequenceHistories`, typed snapshots of its tracks, groups, settings and
counters: `captureSequence`, `restoreSequence`; the clock source is not
undone) and the global settings' (`TimelineState`: markers, tempo lane,
loop, meter, timebase, scheduling; `beginGlobalEdit`...). The controller
records which was edited last (`undoOrder`, `nullptr` for the global
settings). The id-only `beginTimelineEdit()` family covers the edit target
and the global settings in one gesture.

The **metronome** (`setMetronomeEnabled(on, ref)`) follows one timeline's
transport, whatever its clock source, in that timeline's meter
(`metronomeRef`); it moves with the timeline's transport when its clock
source changes and goes with the timeline.

The controller shows any timeline (`enterTimelineScope`, `showCanvas`;
`shownRef`). `drawScopeBar` (`ofxOceanodeTimelineControllerTimelines.cpp`)
draws the scope bar at the top of the window: a badge with the shown
timeline's name, tinting the bar (teal for the root canvas's timelines,
purple for a macro's, or the timeline's own colour), the macro breadcrumb
back, the timelines navigator (every timeline under its canvas with its
clock source, tempo, meter and where its tempo comes from) and the actions
menu, then the player: the **Free** checkbox (disabled, "Dependent on
<host>", while placed) and the settings popup (loop range, meter and
quantize for a timeline on its own transport; for a macro's timeline,
whether nodes inside follow its clips). The toolbar below drives the
timeline shown: transport buttons (the global transport's, or its own with
quantize and, when free, Play on load), the metronome, position, tempo (the
global BPM, its own BPM / clock ratio / lane, or its host's greyed out),
meter (the global one for a timeline linked to the global transport, else
its own), loop (always the timeline's own), and the **BPM Lane**
toggle (the global lane for a Global timeline, the timeline's own for a free
one, none for a dependent one), all edited through
`ofxOceanodeTimelineBpmEditor` on an `ofxOceanodeTimelineTempoLane` target.
BPM fields apply on Enter. There is no fixed Timeline window: every timeline
is shown in a window of its own (`getTimelineWindows`, saved as `"windows"`,
each with its view). The main controller (`windowId` 0) reports
`drawsOwnWindows()` to the core, so the core draws no window named after it
and the Window menu lists none; instead it creates and draws one editor per
window (`windowId` > 0) from `drawBeforeWindows`, swapping each window's
`ofxOceanodeTimelineViewState` in while it draws, so zoom and scroll are per
window and saved with it. The window's Edge tool (`rightEdgeTool`) is
kept the same way: copied into its editor's `endEditTool` before it draws and
back after, and saved in its `"windows"` entry. A new timeline (the New Timeline dialog, drawn from
`drawPopups`) opens in a new window, brought forward; a request naming a
timeline ("Add to Timeline", a track rename, a piano roll setup, "Edit
Timeline" on a macro node) goes to the window showing it (`requestTaker`,
`showTimelineInWindow`), opened when none does. Deleting a timeline closes
its windows; a preset saved without windows opens one on the root canvas's
first timeline; the Window menu's **Timelines** list (`drawWindowMenuItems`)
opens and closes the rest. A harness that draws the main controller as an
editor itself (`drawnAsEditor`) gets the requests on it.

Binding paths are relative to the timeline's canvas
(`resolverFor(sequence).pathOf` refuses a parameter outside it), the
parameter menu offers a parameter only to the timelines of its canvas and
the canvases around it, and the piano-roll setup dialog lists the shown
timeline's canvas only.

Outside targets: a macro's timeline may drive a parameter of a canvas above
its macro. Its binding path starts with one `"../"` per canvas up
(`ofxOceanodeTimelineOutside`: `relativePath` writes it,
`absolutePath` reads it; `ofxOceanodeTimelineResolver::outsidePathOf` and
`find` use them, and `addBinding` falls back to `outsidePathOf`). Nothing
else changes for playback: every engine plays a copy made absolute through
`absolutePathIn`, which resolves the `"../"`. In memory such a binding is an
ordinary binding of the macro's sequence; only saving treats it apart.
`saveMacroSequence` writes the macro's timelines from copies without them
(`stripOutsideTargets`), and each canvas writes an `"outsideTargets"` array
(`outsideTargetsJson`: the root's in `timeline.json`, a macro canvas's in
its `sequence.json`) with those whose parameter lives in it: the macro's
canvas id below this canvas, its definition (a library Macro's folder, by
its last two names), timeline, track, the binding (its path as this canvas
has it), the lanes that use it (with their note roles and chance) and
those that took it off their list (`hiddenIn`). A
canvas keeps the array as read (`ofxOceanodeTimelineCanvas::outsideTargets`).
The core loads the macros in a canvas before the canvas's own timelines, so
`loadMacroSequence` and `loadPreset` end with `restoreOutsideTargets` for
the canvas just read: the macro timelines below it first lose the outside
targets that reach this canvas (a library Macro's timelines can stay in
memory from one project to the next), then `adoptOutsideTargets` puts each
macro's entries (its canvas id and definition) back into its timelines.
Entries for a macro that holds another definition now are written again as
they are. A macro reloading on its own (another definition chosen for it)
first has the canvases above it take what is in memory
(`outsideTargetsJson` into their `outsideTargets`), then takes from them the
entries of the definition it loaded, so each definition keeps its own.
`retargetAllParameterPaths` and `removeBindingsOf` follow them by their path
from the root. The controller lists the canvases of
`targetCanvases(sequence)` in **Add target...** (`patchTargets`, whose
`groups` say where each canvas starts in the list). Every target picker
draws that list with `ofxOceanodeTimelineTargetList`
(`ofxOceanodeTimelineLaneEditor.h`): a folded branch per canvas, or the
matches of a search under a heading per canvas.

A lane's **Targets** list shows its track's bindings. Its **-**
(`removeTargetFromLaneList`) detaches the binding from that lane and records
it in the lane's `hiddenBindingIds` (saved as `"hiddenTargets"`), so only
that lane stops listing it; `addBindingToLane` takes it out of that record.
Once no lane of the track drives or lists the binding, and no note group
holds it, `removeBinding` takes it off the track.
`refreshTimelineFlag(sequence, path)` then clears the parameter's timelined
flag by the path the sequence keeps (a macro's is not a path from the root).

## Macro Morphing Track

The model is in `ofxOceanodeTimeline.{h,cpp}`: a track with `isMorphTrack`,
clips with `morphSource` (a source id of the track's engine) and `morphIn`
(the transition into the clip, `ofxOceanodeTimelineMorphTransition`), the
engine's state as an opaque JSON blob in `morphState`, and
`morphPreloadSeconds`. `fitMorphTiming` holds every clip timing to the overlap
rules; `morphOverlaps` and `morphSceneAt` read the transitions and what is
held at a beat. The model includes no mixer header.

A clip plays its source beat for beat at the host's tempo. `morphSourceTempo`
gives the tempo a source was made at (its first timeline's own BPM when free,
else its folder's `transport.json`, read once per source document) and
`morphSourceTempoStretch` the clip stretch that plays it at that tempo (the
host's tempo at the clip's start, `morphHostTempoAt`, over the source's).
`matchMorphClipSourceTempo` sets it on one clip through `setClipTiming`;
`matchMorphSourceTempos` sets it on every clip and lays the later ones out
again, keeping each overlap and gap within the overlap rules. Both write a
plain stretch: nothing follows a later tempo change. `restoreMorphClipLength`
and `restoreMorphClipLengths` are the same two at stretch 1; all four go
through `stretchMorphClip` and `stretchMorphClips`. (`restoreClipLength`, a
macro clip's, writes the length without the overlap rules: not for a morph
clip.)

The engine is in `ofxOceanodeTimelineMorph.cpp`. The primary manager keeps one
`MacroMixerRuntime` (core) per timeline that has the track, in `morphEngines`,
restored from and stored into `morphState` (`ensureMorphEngine`,
`storeMorphState`). A track state replaced behind the engine (undo, redo, a
load) is noticed by its stamp and the engine is restored from it.

Frame order, inside the host's `evaluateAutomation`:

1. `presentMorphScenes()` tells each engine its scene (`MacroMixerScene`):
   nothing, one source, or two with the overlap position as progress, the
   later clip's transition saying how. A source within the pre-load lead is
   presented as the target of a Mix held at 0. A Morph in place loads no
   second source: within its lead (the pre-load time, 2 s when that is 0)
   the scene names it as `upcoming` and the engine prepares it on the
   origin's graph, a few milliseconds a frame. Only while the playhead
   advances (15 frames without advance end it) and the origin's patch is not
   open; otherwise the morph is prepared when its overlap starts. A clip set
   to Morph, In place that starts with no overlap is named the same way, and
   so is the clip the loop's start plays, before a timeline's own loop wraps
   (`sequence.play`): the engine then starts the morph at its end in the
   call that names that source as origin and commits it in the next one,
   instead of building its graph.
2. `updatePlayers()` runs the timelines, the sources' included.
3. `updateMorphEngines()` updates the engines no Timeline node publishes, then
   clears the parameter cache: the sources' nodes updated in there and may
   have made or deleted nodes.

An engine a Timeline node publishes is updated by that node instead, on its
own update, right after it wrote its inputs (`updateMorphEngine`), so inputs
reach the sources in the same frame. Drawing is `drawMorphEngines()`, called
from the core's automation extension draw hook before the nodes draw.

The Timeline node (`Nodes/timelineTransport`) shows the routers through the
core's `MacroMixerPorts`, saves its port list with the node and restores it in
`loadBeforeConnections`, because node presets and cables load before the
timeline does.

Source timelines. Each live graph is a canvas of its own (`MacroMixer/<n> /
...`, made anew by every build). `morphPlacedTimelines()` places the timelines
of that canvas, and of the macro canvases nested under it, with the timeline
holding the track, so they are Dependent and the track's clips of that source
place them (`PlayedMacro::morphSource`, `morphHost`). During a morph in place
the one graph holds the destination's timelines, so `morphGraphsOf` reports
the destination as its source.

Source documents (`ofxOceanodeTimelineMacroSequences.cpp`). `morphDocuments`
keeps each source's timeline list by folder. `loadMacroSequence` gives every
graph built from that folder the same list instead of reading the folder
again, so edits outlive the graph. `prepareMacroSequence` (the core's
`prepareMacroPreset`, asked while a Morph in place is prepared ahead) makes a
source's document before its first load and reads a nested Macro's file once,
so the load at the overlap's start does not wait for the disk.
`morphSourceDirty` compares signatures,
`saveMorphSource` writes the folder's `sequence.json` or `timeline.json`, and
The project holds no copy of them: `fromJson` clears the documents, so a
source is always read from its folder and edits not written with Save Source
last for the session only. A document
no graph plays has a null `base`; `morphIdleSources` hands those to the editor
to draw read-only.

The editor's side is `ofxOceanodeTimelineControllerMorph.cpp` (windows,
overlap boxes, folder dialog) plus the morph branches in the track loop and in
the unfolded rows of `ofxOceanodeTimelineController.cpp`. The windows belong
to the timeline they were opened on (`morphWindowRef`), which may be an
unfolded row's.

## Coordinates

`EditorView` is constructed for the current draw call. Pixel offsets are
relative to beat zero; the caller supplies the screen origin, including
scrolling. All conversions use the model's tempo map, including the inverse
used for mouse input. The view borrows the live model rather than caching tempo
conversions while a BPM point is being edited.

Curve drawing and evaluation share `ofxOceanodeTimelineCurve`. Lane-specific
insertion, deletion, scales and gestures remain explicit in each editor.

## Extending the architecture

To add a lane editor, implement `drawProperties`, `drawCanvas` and `drawPreview`
in a new class, then add its instance and dispatch case to `LaneEditors`.
Model serialization, creation and evaluation still need to understand a new
lane type. The editor interface is not a dynamic registration system.

Arrangement gestures and instrument/rename dialogs can be extracted separately.
The clip editor shell can also become its own component without moving the
per-type editors again. Persistence, scheduling, evaluation and history
already live in their own translation units; they are still members of the
manager, so they can become separate model services independently of UI
changes.

## Verification

Run the core's `tests/integration_compile.py --timeline <addon path>` to check
all translation units. Run the addon's `tests/timeline_regression.py` for model
and shared coordinate/snap behavior. `tests/editor_regression.py` links the
production editor classes with headless ImGui and tests properties, canvases,
read-only previews, clip-stack balance, focus routing and mouse edits. The
runtime suites use ASan/UBSan with real OF parameter and JSON implementations.
They do not verify visual appearance or audio hardware; use a host application
for those checks.

Regenerate host projects with the openFrameworks project generator after
adding source files.

`tests/clarity_regression.py` checks inspector/playback agreement, overlap ties,
clamping, overrides, missing targets, timing tools, persistence and history.
`tests/controller_clarity_regression.py` draws the complete production controller
with native core and headless ImGui, exercising both projections, mixed lanes,
small windows, audio/LFO scope, mouse tools and deferred target assignment.
Set `OCEANODE_TIMELINE_CAPTURE_DIR` to capture CPU-rendered PPM screenshots of
that suite for visual inspection. It does not exercise GPU rendering or audio.
