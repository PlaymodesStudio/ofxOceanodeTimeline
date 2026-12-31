# Oceanode as a Reaper-style DAW: plan

Status: phases 1 to 3 built, with parts of 4 and 5 (see the "As built" notes); left: automation and audio recording, count-in/quantise, the DAW workspace, the "All parameters" popover and a shared core knob. Written 2026-12-18.

The goal: work in Oceanode as in a classic linear DAW (Reaper, Logic). Add an
instrument track, put effects after it, mix it, record into it, export the
song, all without looking at the canvas. The patch builds itself. When the
song is done, all of its nodes are in a macro, where they can be patched as
usual: linked to graphics, modulated, re-routed.

## Names

- **Channel Tracks** is the feature: a track that owns a whole channel, from
  its instrument through its effects to its Mixer Pro strip. In a sentence it
  is written "a channel track", as in the app's menus. Where this plan says
  "a channel", it means a channel track.
- **Auto-patching** is what a channel track does to the patch: it creates
  its nodes, lays them out and cables them to the mixer, and keeps the strip
  in step with the track afterwards.

## Principles

1. **Built on top, replaces nothing.** Today's tracks, bindings, macro tracks,
   morphing, folders and canvas work stay as they are. A project that never
   makes a channel track behaves exactly as today.
2. **One patch, two ways in.**
   - Canvas first: today's right-click "Add to Timeline as Instrument...",
     unchanged.
   - Timeline first: new. "+ Track → Instrument", which makes a channel
     track and auto-patches it: it creates the nodes and their routing.
   - Both end at the same kind of piano-roll track.
3. **The patch is the only record.** A channel track keeps no list of its
   nodes. It remembers its instrument node and reads the rest from the patch:
   it follows the instrument's audio output downstream to a MixerPro input.
   Every node passed on the way is its effect chain, in that order. Effects
   patched by hand show up immediately.
4. **Hand edits win.** The timeline never rewires over a hand edit. A path
   that isn't a plain line (a split, a merge, a feedback loop) is shown as
   "patched by hand": you can still replace or bypass a single node there,
   but reordering stays on the canvas.
5. **Everything lives in one Song macro.** Auto-patching creates a channel
   track's nodes inside it, laid out automatically, so the rest of the patch
   is never touched.
   Opening the macro shows an ordinary patch.
6. **The timeline doesn't depend on SuperCollider.** The timeline header says
   it includes nothing SC-specific "and never will". Wave audio already
   follows this rule with a provider interface. Channel tracks follow it too: an
   interface on the timeline/core side, implemented by a bridge in
   ofxOceanodeSuperCollider.

## Reaper mapping

| Reaper | Oceanode |
|---|---|
| Track | Channel track: instrument node → effect nodes → one MixerPro strip |
| FX chain (track's FX button) | The audio path from the instrument to its strip, read from the patch |
| FX bypass | The node's On switch: an effect that is Off already passes its first input through (`scNode::addOnToggle(passInputWhenOff)`) |
| Folder track | Timeline folder ↔ MixerPro submaster (bus) |
| Sends / receives | MixerPro aux sends and returns |
| Mixer view | MixerPro window, with its strips kept in step with the tracks |
| Track mute / solo | MixerPro strip mute / solo (one state, shown in both places) |
| Media item (audio) | Wave track clip; a wave track gets a strip too |
| MIDI item | Piano-roll clip (exists) |
| Record arm, input monitoring | Missing (phase 4) |
| Render | Timeline Render Audio (exists in ofxOceanodeSuperCollider); stems missing |
| FX window | Device panel below the timeline: the chain as pads from left to right (closer to Ableton/Bitwig than to Reaper's FX list) |
| Screensets | A "DAW" workspace layout: timeline, mixer and device panel docked, canvas hidden |

There's no clip launcher; that's the Ableton model.

## What exists already

- **Instruments:** `getTimelineInstrument` on `scSynthdef`, `scVST` and most
  box synths. Piano roll, drum grid and chord tracks are built on it.
- **Keyboard play:** "Bind MIDI Keyboard (Pitch / Gate)" on a node
  (`getMidiKeyboardInstrument`, ofxOceanodeContainerMidiOsc.cpp).
- **Building the patch from code:**
  - `createNodeFromName`, `createConnection` and `getAllConnections`
  - copy and paste of nodes with their connections
  - `encapsulateSelectedNodes(..., moveTimelineIntoMacro)`
  - `beginCanvasEdit` / `endCanvasEdit` for undo
- **Macro routing:** every registered type gets a macro router, `ScBus`
  included.
- **Track structure:** timeline bindings name their canvas, so tracks can
  automate nodes inside the Song macro. `duplicateTrack(sequence, id)`
  exists.
- **Mixer:** MixerPro has strips with name, colour, mute and solo, plus
  inserts, sends, buses, sidechain and the master chain.
- **Export:** Timeline Render Audio, through `ofxOceanodeTimelineRender`.
- **Classifying nodes:** synthdefs register as `SC <name>*` under categories
  such as `Source/...` and `Effect/...`, and their metadata declares their
  controls and audio ports. Together these classify them (see "The
  audio-graph provider"). Box synths don't follow the categories: `scEchoBox`
  and `scSpectralFilterBox` are effects registered under `boxSynths`, so box
  synths declare their role in code.

## What's missing

- **MixerPro strip API.** It has no public API for strips. It can only add a
  strip at the end (`addTrack`) or remove the last one (`removeLastTrack`).
  Deleting or reordering a middle channel needs insert, remove and move at an
  index.
- **Instrument picker.** No way to choose an instrument or effect from the
  timeline: "+ Track" lists node-backed tracks greyed out.
- **Channel model.** No channel concept on tracks.
- **Recording.** No record path into the timeline: neither notes nor
  automation. Audio recording (`scMultiTrackRecorder`) doesn't land as wave
  clips.
- **Shared undo.** The canvas and the timeline keep separate undo histories.
  The controller already interleaves timeline histories (`undoOrder`), which
  is where a combined channel step can hook in.

## Architecture

### The channel on a track

Add to `ofxOceanodeTimelineTrack`, saved with the timeline:

```
std::string channelSource;   // escaped name of the instrument node (empty: not a channel)
std::string channelCanvas;   // its canvas id, relative like macroCanvas
```

Nothing else is stored. The chain, the mixer and the strip are read from the
patch on demand, and the result is cached against `getNodesRevision()` and a
connections revision.

The existing note-group bindings stay as they are: a channel track is an
ordinary piano-roll track plus `channelSource`. Without `channelSource` it is
today's instrument track.

### The audio-graph provider

A new interface beside the wave audio provider. It is implemented in
ofxOceanodeSuperCollider and registered at setup. With no provider, the
channel menus are hidden.

```
struct ofxOceanodeTimelineAudioGraphProvider {
    // Picker
    std::vector<ModelInfo> instrumentModels();   // name, category, display name
    std::vector<ModelInfo> effectModels();
    // Patch
    ChainInfo readChain(ofxOceanodeContainer&, const std::string& sourceNode);
        // nodes in order, the mixer node, its strip, and whether the path is plain
    bool insertEffect(...), removeEffect(...), moveEffect(...), replaceNode(...);
    bool setBypassed(node, bool);
    // Mixer
    StripRef ensureStrip(ofxOceanodeContainer&, const std::string& sourceNode);
        // finds or creates the Song mixer and its scOutput
    void setStripName / setStripColor / setStripMute / setStripSolo(...);
    void removeStrip(StripRef), moveStrip(StripRef, int index);
    void assignStripToBus(StripRef, int bus);   // folders ↔ submasters
};
```

The provider decides which models are instruments and which are effects,
without creating throwaway SuperCollider nodes to ask them.

- **Box synths** (C++ nodes) declare their role with a static trait.
- **Synthdefs** are classified from what their `.txarcmeta` already
  declares, at registration time. The rule was checked against OceanAudio's
  collection, 472 synthdefs:

  "Voice mark" below means the synthdef has a control with units `voice`
  (`OceanodeVoice.mark` in its source), which makes it an `scSynthdefVoices`
  node.

  | Role | Rule | Count |
  |---|---|---|
  | Pitched instrument | category `Source/...`, a `pitch`/`note`/`midinote` control, and either a `gate` or a voice mark | 91 |
  | Unpitched instrument (drum, one-shot) | category `Source/...`, a voice mark or a `gate`, no MIDI pitch control (Hihat, Snare, the 808s, KickDrum, SimpleSine...) | 49 |
  | Effect | category `Effect/...`, `Effects/...` or `Spatial/...`, and an audio input (a spec with units `input`) | 228 |
  | Not offered | `Modulation`, `Routing`, `Mixing`, `Utilities`; sources with neither a gate nor a voice mark (Feedback, DynKlang, CrossLooper...) | the rest (14 sources) |

  - The category picks the family and the ports decide whether the
    synthdef can be used in that family. So GrainFreeze (an `Effect` with
    gate and pitch) is an effect, and the physical models that have an
    excitation input are still instruments.
  - **Raw oscillators are instruments.** 48 of them (Analog, SuperSaw,
    CheapSaw...) are voice synthdefs marked `envelope: true`. A channel
    creates every voice synthdef with Voice Mode on. The node then has its
    own Gate and Attack / Decay / Sustain / Release, and each note is a voice
    whose gate level is its velocity. The piano roll already plays these
    today; nothing new is needed.
  - **Not `levels` as a pseudo-gate.** With no envelope every note would
    click, there would be no release, and each channel slot could play only
    one note at a time. A source that should be playable and has no voice
    mark gets one in its source instead (one line in its `.scd`).
  - Unpitched instruments include synthdefs whose pitch control has another
    name (`hz`, `freq`, `sawpitch`, `pitch1`). They play the same sound on
    every key. A later addition: let the voice mark name the pitch control.
  - The metadata's `type` field can't be used: it says `source` on every
    synthdef.
  - Exceptions use an optional `role` key in the metadata (`instrument`,
    `drum`, `effect`, `none`) that overrides the rule. No synthdef needs one
    today.
  - Every unpitched instrument in this collection is a voice synthdef, so
    the timeline already sees them as instruments. An unpitched channel gets
    a one-row hit track; grouping several into one drum grid can come later.
  - Four synthdefs use `Effects/` instead of `Effect/`. The rule accepts
    both, but they should be renamed.
  - Other apps' collections weren't surveyed: run the classification over
    each one before relying on it.

To read the chain, the provider follows the instrument's first `ScBus`
output. At a node with several audio inputs or outputs, the first `ScBus`
input and output are "the chain". Anything else (another output used, or a
second source feeding in) makes the path "not plain".

### Combined undo

Every channel action runs inside one `beginCanvasEdit` / `beginTimelineEdit`
pair, and is recorded in the controller's `undoOrder` as a single linked step.
One Cmd+Z undoes both the patch change and the track change.

### Things to keep in mind

- The controller never calls `setEditTarget`, so id-only manager lookups find
  nothing. New UI code has to use the `(sequence, id)` overloads.
- Each timeline has its own players and clock (multi-timeline). Channel
  tracks belong to whichever timeline the Song macro's editor shows.

## Phases

Each phase ends usable. Sizes are relative, not dated.

### Phase 1: an instrument from the timeline, routed (medium)

- Add the provider interface and the SC bridge, with the picker lists
  (instruments only).
- Add a public MixerPro strip API: append a strip, name, colour, mute and
  solo. Index operations come in phase 2.
- **Song macro:** the first channel creates a "Song" macro on the timeline's
  canvas, with one MixerPro and one `scOutput` inside it. Confirm here that
  audio leaves the macro through an `ScBus` router. If it doesn't, the
  output stays inside the macro.
- **"+ Track → Instrument...":**
  1. pick a model;
  2. create the node in the Song macro, auto-placed;
  3. connect it to a new strip;
  4. run today's note-group setup (`requestNoteGroupSetup`);
  5. set `channelSource`.
- Strip name and colour follow the track (rename and colour changes).
- Undo the whole action as one step.

**Done when** you can open an empty project, add three instruments from the
timeline, draw notes and hear all three through MixerPro, without opening the
canvas. Undo removes an instrument cleanly.

**As built (branch `daw-channels` in ofxOceanodeTimeline and
ofxOceanodeSuperCollider; ofxOceanode untouched):**

- **Timeline side:**
  - `ofxOceanodeTimelineAudioGraph.h` holds the provider interface and a
    static slot for it.
  - Tracks have `channelSource` / `channelCanvas`, saved only when set.
    Copies (duplicate, paste, split) are plain instrument tracks.
  - `createInstrumentTrack` builds the track the instrument dialog would,
    without the dialog. The dialog itself is unchanged.
  - Requests run in the root update (`serviceChannelRequests`, from
    `beginParameterCache`).
  - "+ Track > Instrument" lists the instruments by category, with a search
    field.
  - Strip name and colour follow the track's renames and colour changes,
    queued to the update.
- **SuperCollider side:**
  - `integration/scTimelineChannels.h` is header only, included from
    `ofxOceanodeSuperCollider.cpp` behind `OFXOCEANODESC_HAS_TIMELINE`.
  - Synthdefs are classified as they register. The box synths are a named
    list.
  - The Song macro holds one Mixer Pro and one Output (the output sits inside
    the macro). Voice synthdefs are made with Voice Mode on.
  - Mixer Pro has `claimStrip`, `stripInput`, `stripOfInput` and
    `setStripLook`, built on its existing internals.
- **Undo (combined since 2026-12-19).** A channel action is one step of the
  timeline's history that also steps its patch part:
  - Core numbers canvas edits across the root and its macros
    (`getCanvasHistorySerial`, `nextCanvasUndoSerial`,
    `nextCanvasRedoSerial`). The step opened by an action keeps the range of
    edits it made (`SequenceSnapshot::canvasFrom/canvasTo`), and Mixer Pro
    strips it added or took out, with their settings (`stripOps`).
  - Undo restores the timeline, then puts back a strip the canvas edits
    cable into, undoes those canvas edits, and takes out a strip they leave
    unused. Redo does the opposite, before checking the timeline (its paths
    may be the ones the canvas edits make: nodes moved into a macro).
  - When other canvas edits came after (the patch moved on), only the
    timeline steps.
  - Linked: making a channel (and a wave channel), insert / move / remove /
    replace an effect, macro controls (add, with its wrap; remove; rename,
    whose router names the step keeps, as it is no canvas edit), Delete
    track and Duplicate track.
  - Cmd+Z on the canvas still steps the canvas alone (core's history knows
    nothing of the timeline).
  - A router made in a macro the same action wrapped has no canvas edit of
    its own: undoing the wrap deletes the macro with its history, and redo
    makes it again from its snapshot, router included.
- **Delete track** on a channel track deletes its graph (its track macro, or
  its loose synth and effects, and the Piano Roll node feeding it) and takes
  its Mixer Pro strip out (`scMixerPro::removeStrip`, the window's Delete: the
  strips after it move up with their sources). Undo puts the strip back in
  its place with its settings (`insertStrip`), then the nodes and cables.
- **Duplicate track** on a channel track copies its graph and notes' node
  (copy and paste with their cables, through the canvas clipboard) onto a new
  strip with the old one's settings; the copy's bindings point at the new
  nodes. Other tracks keep today's copy. Duplicate folder still makes plain
  copies of channel tracks.
- **Test:** `tests/channel_tracks_regression.py`, with a fake provider on
  the real core.
- **After the first try (2026-12-19):**
  - **Silent synthdefs.** Analog was silent because its `Levels` starts at
    0. A new channel now raises a zero `Levels`/`Level`/`Amp` to 0.5.
  - **Voice Mode defaults.** In `scSynthdefVoices`, Pan now starts at 0.5
    and Panner PanX starts on, so a voice synth is centred however it is
    made.
  - **Project channel count.** A new toolbar field beside the meter, saved
    with the global settings. A new Song mixer is made that wide, and new
    voice synthdefs get it as their N Chan.
  - **Track graph (first called the instrument panel), a first version of the device panel.** It is a
    strip inside the timeline window, under its scrollbar, shown while one
    instrument track is selected, with a header that folds it. (A first
    try as a separate window was easy to lose.) It shows the selected instrument track's chain as compact pads
    (2 rows of knobs, toggles and lists), then a mixer pad.
    - Box synths get an "Open editor" button.
    - Each control keeps the parameter's right-click menu. A control driven
      by a cable or the timeline follows its value and can't be turned.
    - Shift-drag for fine changes, double-click to reset, Cmd-click to type
      a value.
    - Each pad has a title bar washed in the track's colour. Right-click it
      for Replace instrument/effect, Show in canvas, Open editor, Bypass
      (or Off) and Remove. Effects drag by their name to reorder.
  - **Replace.** "Replace instrument" (pad title bar, track header menu)
    or "Replace effect" (pad title bar) puts another model in the node's
    place (`requestReplaceNode` → provider `replaceNode`). Cables move by
    role, and settings with the same name are copied. Automation of the old
    node's parameters is retargeted to the new one (`retargetParameterPaths`)
    in the timelines it touches, as one undo step. A track still named after
    the old node takes the new name, and its strip follows.
  - **Track meter.** Instrument tracks have a small VU meter left of M. It
    reads their Mixer Pro strip (`stripLevel`, which keeps the strip's
    meters read while asked).
  - **Track macros (decided 2026-12-19).** A track's graph is a macro from
    its creation (the provider builds it in one). Tracks made before that,
    whose synth and effects sit loose in the Song beside the mixer, are
    wrapped into a macro the first time they need one (a macro control, or
    saving the graph): core's `encapsulateNodes`, which retargets the
    timeline's paths. The routers it makes for the notes' cables then take
    the range of what they feed (a Pitch router would clamp to 0..1) and a
    gate is kept out of the macro's snapshots. Channel tracks now follow their node through any
    such move (`retargetAllParameterPaths`, and its canvas undo/redo).
  - **Macro controls.** Right-click a knob on a pad > "Add to macro
    controls": a router of its type (`Router Dropdown` for a list) in the
    track's macro, named after the parameter (with its node's type in front
    when the name is taken or means notes, channels or audio), with its range
    and value, cabled to it. Automation of the parameter moves to the new
    pin. The **Macro pad**, first in the Track graph, shows the macro's
    controls as knobs; right-click one for Rename (automation follows) and
    Remove (what it drove keeps its value and takes its automation back).
    A control is read from the saved patch: a router inside the macro that a
    hand sets (a number, switch or list, not fed from inside, not named as
    notes, N Chan or audio). A control whose node was removed or replaced
    stays, driving nothing, until it is removed.
  - **Save track graph as macro** (the Macro pad's title menu, or the
    Track graph's empty space): a name prompt, then core's
    `saveGlobalDefinitionAs` into `Macros/AUDIO/<name>`. The routers become
    the saved macro's pins, so + Track > Instrument > Macros lists it (when it
    has Pitch and Gate pins: a kit's graph is saved, but not listed). The
    track's macro then uses that library macro, as any macro saved with Save
    As does: editing one copy and saving updates the others.
  - Test: `tests/macro_controls_regression.py`.

- **Live input (phase 4's first part, 2026-12-19).** A MIDI keyboard plays
  and records instrument tracks:
  - With MIDI in the app, every input port of the root canvas feeds the
    timeline's queue (`ofxOceanodeTimelineLiveInput.h`, a listener added with
    core's `addNewMidiMessageListener`). Notes on and off, the sustain pedal
    (CC 64) and all notes off (CC 120 / 123).
  - Who plays: the armed tracks (the round button on an instrument track's
    header, under M), else the selected channel track of the timeline window
    last focused. A preset's plain instrument tracks play only when armed,
    so nothing changes for projects that don't use channels. Notes go to the track's note inputs (its first note
    group's pitch, gate and velocity), each on a free voice from the top (the
    timeline's notes take them from the bottom), the oldest stolen when all
    are held. While a timeline plays, its piano lanes rewrite those vectors
    each frame; the held voices are kept in those writes
    (`ofxOceanodeTimelineLiveOverlay`).
  - Record (the toolbar's round button, beside play): while it is on and
    their timeline plays, armed tracks capture what is played. A take ends
    when Record goes off or the timeline stops, and goes into the piano roll
    clip under where it began, or a new clip from that bar: one undo step.
    Notes are placed in the clip's content as the roll shows it (a looping
    clip: its first pass).
  - A released voice is the timeline's again (gate, pitch and velocity);
    the held ones are kept in the scheduler's timestamped events too.
  - Arm state is not saved. No count-in, quantise, overdub/replace choice or
    loop takes yet.
  - Test: `tests/live_input_regression.py`.

- **Mixer tracks (phase 3, 2026-12-19).** The Song's Mixer Pro strips
  beyond the channels, as tracks (`mixerRole` on a track: "return",
  "group", "master", with the mixer's canvas and node and the strip's index;
  saved only when set, copies are plain):
  - **Return** ("+ Track > Return (shared reverb)"): a Mixer Pro aux return
    (4 at most), its reverb insert on and fully wet. Every channel track's
    mixer pad in the Track graph has a send knob to each return, named after
    the return's track. The return track's own pad: level, pan, reverb on,
    mix, decay, size, predelay.
  - **Group** (a folder's menu, "Group (its own mixer bus)"): a Mixer Pro bus
    named after the folder; the channel tracks inside it (at any depth, the
    nearest group wins) play into it, into the master again when they leave
    or it stops being a group. Its pad: level and pan.
  - **Master** ("+ Track > Master", one per timeline): the master strip's
    meter and level.
  - Mixer tracks have a meter on their header; their name, colour, mute and
    solo reach their strip. Every strip control on a pad is automatable from
    its right-click menu (the Mixer Pro's timeline handle for it).
  - Channel tracks' mixer pads now show level, pan and the sends (no longer
    a note pointing at the window; "Open" still opens it).
  - Undo: making a return or a group, ungrouping and deleting a return track
    are one step with the strip they add or take out (`StripOpRecord::kind`).
    Only the last bus or return can go (sends and outputs point at them by
    place); deleting another return track leaves its return in the mixer.
  - The timeline sends a strip's output, mute and solo only when its own
    state changes: routing or mutes set by hand in the Mixer Pro stay.
  - Limits: bus and return indices go stale if buses or returns are added or
    removed in the Mixer Pro window; "Delete folder" on a group leaves its
    bus (its tracks go back to the master).
  - Track graph strips aren't automated by default; the Mixer Pro still
    owns the strips and its window shows everything else (EQ, inserts,
    sidechain).
  - Test: `tests/mixer_tracks_regression.py`.

- **Bounce (phase 5's stems, 2026-12-19).** Built on ofxOceanodeSuperCollider's
  Timeline Render Audio (offline NRT, master plus stems, one stem per input of
  the chosen mixer):
  - Stems into a Mixer Pro strip are named after the strip (the timeline's
    track name), not the node at the head of the chain.
  - The timeline's actions menu has "Bounce song and stems...": the Render
    window, set up with the master and every Song Mixer Pro's "(all)" stems.
  - A timeline with no loop range renders the whole song (the top to its
    last clip's end); with one, its loop range as before.
  - Stems are taken at the mixer's inputs: before the strip's fader, inserts
    and sends, so they don't sum to the master.
  - Not run here: it needs scsynth. Check it in the app.

- **Arp part 2: dropped (2026-12-19).** An arp computed by the Timeline
  Piano Roll node was built and then removed at Santi's request: the roll's
  own arp (the clip's piano tool) is the one. Its per-note controls (Length,
  Len random, Velocity, Vel random, Note chance, Polyphony, Interval, Strum,
  Octave jump, Jump range, Accent, Humanize, Bass velocity) are automated in
  the clip: right-click one, "Automate in this clip", and its curve shows
  over the roll's PROB strip. The right-click works on greyed-out controls
  too; the controls that lay out the whole pattern (Rate, Pulses, Step
  chance, Swing, Order, Octaves, Cycle, bass Every and Octave) say they
  can't follow a curve.

- **Custom GUIs and header volume (2026-12-19).**
  - A macro with a custom GUI (the custom GUI addon's panels inside it) gets
    a "GUI" button beside its name in the Track graph: on the Macro pad (the
    track macro, e.g. a library macro loaded as a track) and on any pad that
    is a macro (a library macro as synth or effect). One panel toggles;
    several open a list. Their menus have "Show Custom GUI" too, as on the
    canvas.
  - Tracks with a mixer strip (channels, returns, groups, the master) have a
    small volume knob left of their meter, on the strip's Level: drag, Shift
    for fine, double-click for 0 dB, right-click to automate it.

- **Library macros as instruments (2026-12-19).** "+ Track > Instrument >
  Macros" lists a library macro with an audio out (a `Router ScBus` fed from
  inside) and a pitch input (Pitch, Note, Midinote... of float or float
  vector), and either a gate input or, now, a level input (Level, Levels,
  Amp, Gain, Volume): a drone such as SUPERSAW_BASS, whose level the notes
  open as its gate, one note at a time. In OceanAudio's AUDIO library that
  is 43 macros instead of 21. An integer pitch input counts too (the
  roll's float Pitch cables into it: FANTASY_KEY, SPACE_DRONE...). Still
  left out: those with no pitch input or no audio out router (sequencers,
  pitch tools, macros ending in their own Output).

- **Phase 2, first part (2026-12-20).**
  - Track order: the Mixer Pro window shows the channel strips in the
    timeline's track order (a display order, `scMixerPro::setDisplayOrder`;
    no strip moves, so cables and canvas undo stay as they are).
  - A channel track's mute and solo drive its strip, sent when the track's
    change (a mute set in the mixer by hand stays until then). Track changes
    reach the mixer at once (a cheap signature), the rest every 15 updates.
  - Only tracks that make sound (instrument and wave channels, mixer
    tracks) have a meter and a volume knob: automation tracks never.
  - Pads: a pad's title menu folds it to its name (an Unfold button
    brings it back) and "Choose controls" picks which of its controls it
    shows (all, until some are chosen). Saved with the track
    (`foldedPads`, `padControls`).
  - Promote / release: an instrument track's menu "Make it a channel track"
    (its instrument's sound must reach a Mixer Pro strip) or "Make it a
    plain instrument track" (its nodes stay).
  - "Add to Timeline as Channel" on an instrument node's canvas menu,
    beside "as Instrument...": a channel track playing it, when its sound
    reaches a Mixer Pro strip (else greyed out, saying so). It doesn't offer
    to route an unpatched node to the Song mixer yet.
  - Selection both ways: the selected channel track's strip is outlined in
    the Mixer Pro window (a highlight of its own, not the strip's EQ panel),
    and clicking a track strip there selects its track.
  - A channel whose path splits or merges on the way gets a "Patched by
    hand" pad (with Show in canvas) between its chain and its mixer pad.
  - Harmony: a track's menu has "Follow harmony" (Off / Show / Snap) for
    all its piano rolls (and shows the Harmony track); a new clip on a
    following track follows too.

- **Finishing pieces (2026-12-20).**
  - **Add as Channel, routed.** A node patched by hand whose sound reaches
    no strip: the menu reads "Add to Timeline as Channel (route to a Mixer
    Pro)". The end of what it plays through by hand (synth, then each effect
    whose first audio input takes the only cable from the one before) goes
    to a new strip of the Mixer Pro in its canvas; one is made, with its SC
    Output, beside that end when there is none. Cables from that end
    straight into an SC Output go. Then the channel track, in the same undo
    step, at the next update (provider `routeToMixer`,
    `requestAdoptChannel`).
  - **Remove track, keep its nodes.** A channel track's menu has "Remove
    track and its nodes" (as before) and "Remove track, keep its nodes": only
    the track goes; synth, effects and strip stay as plain patch.
  - **Channel presets.** "Save track graph as macro" also writes the strip's
    settings (`timeline_channel.json` in the saved macro's folder; core's
    save leaves it, it removes only node files). A track made from that
    macro (+ Track > Instrument > Macros) gives its new strip those
    settings: level, pan, EQ, dynamics and effects, not its output,
    channel adapter, sidechain, mute, solo, name or colour. Overwriting a
    saved macro from a track with no strip removes an old file there.
  - **Effects on the track header.** A channel track tall enough for a
    second row shows its effects there in short, a chip each (dim and struck
    through when bypassed). A click bypasses one or brings it back. The
    chain is followed again when its canvas's nodes change, or every second.
  - **Buses and returns found by name.** A group or return track whose bus
    or return moved (others added or removed in the Mixer Pro window) finds
    it again by its name, when only one has it, and its channels play into
    it there (`mixerStripByName`, `mixerIndexOf`). Where it is found is kept
    beside the saved index, not written into it, so the undo of earlier
    steps still works. A track renamed keeps its strip, which takes the name.
  - Tests: `tests/mixer_tracks_regression.py` (routing on adopt, buses and
    returns found again, undo of an earlier step after that). Not tested: the keep-nodes removal, presets and
    the header chips (UI, and a real macro save).

### Phase 2: a track behaves like a Reaper track (medium)

- **Device panel** (below the timeline, Ableton/Bitwig style): the selected
  track's chain read from the patch, as pads from left to right.
  - Order: the instrument, then each effect in signal order, then the mixer
    strip at the right end (fader, pan, sends, MixerPro's inserts; a click
    opens the MixerPro window).
  - A **"+"** between pads inserts an effect there. Drag a pad to reorder.
    Right-click a pad to replace or remove it.
  - **Compact, like Ableton's devices.** The panel has one fixed, low height
    (about 150 px); pads only grow sideways, and the row scrolls sideways.
    - The pad's face uses small widgets, not the canvas's labelled sliders:
      - a float or int is a small knob with a short label and its value
        under it;
      - a bool is a small toggle button;
      - a dropdown is a compact combo;
      - a vector is a tiny bar strip.
    - A face holds up to about 8 controls, in a grid of 2 rows × 4.
    - Each face control keeps the parameter's right-click menu (timeline,
      MIDI, modulation) through the existing `drawParameterMenu` hooks.
    - A driven parameter shows as driven. Its knob follows the value and
      can't be turned.
    - Fine adjustment: Shift-drag; double-click resets to the default. A
      value can be typed by clicking it.
  - **The face is a choice of controls, not all of them.**
    - Main controls: a synthdef can name them in its metadata; otherwise
      the first 8 that aren't audio ports or voice settings.
    - The user can swap them from the pad's menu ("Choose controls"),
      saved with the node.
  - **Everything else is one click away, never on the face:**
    - "All parameters" opens a popover beside the pad with the full list in
      the canvas widgets. It closes when you click elsewhere.
    - Nodes with a window of their own (box synths, VST, MixerPro) get a
      button that opens or docks that window instead.
    - Need to check: `ofxOceanodeNodeGui::constructGui` assumes the canvas
      (zoom, position), so the popover may need a panel mode of it.
  - **Shared knob widget.** MixerPro, PolyMixer and the timeline each have
    a private knob (`scMixerPro::drawKnob`, `scPolyMixer::drawPanKnob`,
    the timeline's gain and chance knobs). Make one compact knob in core
    and use it in the pads. The others can move to it later.
  - A branched part of the path is a "patched by hand" pad, with a button
    that shows it on the canvas.
  - A pad can be folded to just its name and bypass switch, to fit long
    chains.
- **Track header:** the same chain in short (effect names and bypass), for
  when the device panel is closed.
  - Replace carries over parameters with matching names, and re-points the
    timeline automation bound to them. Automation it can't re-point is
    reported, not silently dropped.
- **Mute / solo:** timeline mute and solo drive the strip, as one state.
- **Delete track:** asks whether to delete its nodes and strip too, or keep
  them as plain patch. This needs MixerPro to remove a strip at any index.
- **Track order:** reordering tracks reorders strips (MixerPro moves a strip).
- **Duplicate track:** creates an identical graph. It copies the instrument
  and every node of its chain as new nodes with the same settings, connected
  the same way, into a new MixerPro strip with the same strip settings. The
  clips and automation are copied and re-pointed at the new nodes.
  - Built on copy and paste with connections, inside one combined undo step.
  - A path that isn't plain copies the nodes the channel can see. Anything
    branching off is reported.
  - A plain instrument track keeps today's duplicate, which copies only the
    track.
- **"Add to Timeline as Channel"** beside today's "as Instrument...". It
  adopts a node patched by hand. If its audio already reaches a MixerPro, it
  reads that chain; if it goes nowhere, it offers to route it to the Song
  mixer.
- **Promote / release:** turns a plain instrument track into a channel track,
  or a channel track back into a plain instrument track.

**Done when** a song with several tracks can be built, re-ordered,
duplicated, effected and cleaned up from the timeline alone. A hand edit on
the canvas shows up in the track's chain.

### Phase 3: mixer structure (small to medium)

- **Folders ↔ submasters:** putting a channel in a folder routes its strip
  to that folder's bus.
- **Sends:** a send from the track header to a return, plus "New return
  with effect".
- **Wave tracks:** a wave track gets a strip. This needs the wave audio
  provider's output to land on a MixerPro input instead of going straight
  out.
- **Selection:** selecting a track selects its strip in the MixerPro window,
  and the other way round.

### Phase 4: live input and recording (large)

- **Input follows the track:** one MIDI keyboard plays the selected track (or
  the armed one). This builds on the existing keyboard binding: re-bind it
  when the selection changes.
- **Record arm, count-in, loop and overdub:** record notes into a new
  piano-roll clip, with quantise afterwards.
- **Automation recording:** moving a bound parameter while playing in
  "Write" or "Touch" mode writes curve points.
- **Audio recording:** record a strip's input (or an external input) into a
  new wave clip, using the multitrack recorder.

### Phase 5: finishing (small to medium)

- **Export stems:** one file per channel or bus, built on Timeline Render
  Audio.
- **DAW workspace:** timeline, device panel and mixer docked together,
  toggled with one key.
- **Channel presets:** save and load a channel (instrument + chain + strip
  settings) as a file.

## Open decisions

1. **Delete track default:** delete the nodes, or keep them as a plain patch?
2. **One Song macro per timeline, or one per project?** One per timeline
   keeps separate songs separate; one per project shares a single mixer.
3. **Do mute and solo always follow?** Or only while the strip isn't
   automated or published elsewhere?
4. **Channel width:** use the instrument's `N Chan` and let the MixerPro
   adapter convert, or force the mixer's width?

## Review pass (2026-12-20)

Three independent reviews (logic, CPU, harmony) of the branch; what was fixed:

- **Undo.** A change an edit implies, found an update later (Follow notes
  re-voiced, the Arp re-rendered from the harmony), folds into that edit's
  step (`foldTimelineEdit`) instead of a step of its own that undo could
  never get past. Edits the manager begins on a timeline the editor doesn't
  show (a take, a bake) are closed with the next gesture. Redo steps its
  patch part back when the timeline check fails. Undoing a bus or return
  removes it only while it is still the last one.
- **Live input.** A voice remembers the inputs it was written to, so its
  release clears them even when the track or its bindings changed; panic
  clears every held voice. A take starts at its earliest note (a loop's
  wrap), and its held notes end where the playhead was last seen playing.
- **Mixer tracks.** Moves found by name are kept per mixer (track ids repeat
  across timelines). Ungrouping a folder whose bus is not the last says so.
- **CPU.** A channel's node, mixer and strip are found once a frame
  (`channelNode`, `channelMixerOf`, `channelStripOf`), not several times per
  track; forgotten when the canvas history moves or the timeline changes
  strips. The meter reads the cached strip. Follow (`reharmonize`) and the
  piano tools skip a timeline when nothing they read changed (a hash; tools
  have a cheap `stale` check before a lane is copied). The automated-
  parameter set of the Track graph is rebuilt four times a second; the
  mixer sync's signature is a hash (and now has the name and colour); the
  harmony row skips off-screen regions; header chips keep their On switch.
  A track whose macro canvas is gone no longer resolves to the root canvas.
- **Replace / new tracks** take the width of the mixer they play into.

Known and left: retargeting automation of a macro's own timeline on Replace
or macro-control edits (paths kept root-absolute there); a renamed macro
control's undo in a timeline with no channel track in that macro; per-
parameter string work in the Track graph's pads.
