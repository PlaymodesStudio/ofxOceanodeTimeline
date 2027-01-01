# The harmony track: design

Status: phases 1 to 4 built (2026-12-19/20, see the "as built" sections at the end; phase 2's Forms source and phase 3's Retrigger/Glide and degree mutation are not built). Written 2026-12-19.

The song's chords live in one place on the timeline, and everything that plays
pitches can follow them without being rewired: synths through Global Pitch,
piano rolls by showing, snapping to or following the chords, the Arp by taking
its chords from them, and patch nodes by reading them. Changing a chord in one
place changes the whole song.

The model to beat is the chord track of Cubase, Studio One and Logic: chords
as blocks above the arrangement, and tracks that follow them. What Oceanode
can add on top is the patch: the harmony is also a source any node can read,
and Global Pitch already carries a scale to every synth.

## What exists today, and what it gives

| Piece | What it is | Use for the harmony track |
|---|---|---|
| **HarmonyBox engine** (SC, `scHarmonyBoxEngine.h`) | Chord model (`root`, `bass`, intervals, quality), a symbol parser/printer ("Dm9", "F/C"), 9 modes, `chordScale(chord, key)`, voicing with minimal movement, a generator in 7 styles, tension | The theory library. No openFrameworks dependency and already tested. |
| **Timeline "Chords" lane** (HarmonyBox's MultiGate lane) | Row k gate on = play chord k of the node's bank | Too weak to build on: it stores no chords, only indices into one node. Keep it as is for HarmonyBox users. |
| **ChordBox** (SC) | A step sequencer of chords (functional, cypher, degree modes, voicings, Markov), deterministic per beat, with a `chordlink` provider | A generator: something to *bake into* the harmony track, not the track itself. |
| **`chordlink::Provider`** (SC, `scChordLink.h`) | "notes / root / chord start at beat b", which the ArpeggiatorBox reads | The right shape for "follow the chords at this beat". |
| **Global Pitch** (core) | One scale (root + degrees) and transpose per scope, applied to every follower by a nearest-degree snap, with glides in SuperCollider | The bus to every synth. The harmony track sets its Root and Scale. |
| **Roll scale overlay** (`pianoScaleMask`) | One static 12-bit mask per lane: shading, snap, mutation and random deviation stay on scale | The same predicates take a mask that changes over time. |
| **Forms v2 `Harmony`** | Sections, scale, degree steps, `HarmonyAt(beat)`, Follow modes (Chord / ScaleOnly / Pedal / Off), a "timeline" source reserved for "the Oceanode chord track later" | A design reference and a ready consumer. |
| **Pitchclass data** | chords.txt (139), scales.txt (76), functional harmony, chord_progressions.json, JazzStandards.json | Libraries for the palette and generator. |

## Principles

1. **The harmony is data on the timeline**, not a node. It is saved with the
   timeline, undoable, and copied, moved and looped with the arrangement, like
   notes. Nodes read it; nobody has to cable it.
2. **Following is per destination, and off by default.** A project without a
   harmony track behaves exactly as today. A synth or roll follows only once
   you choose so (one click).
3. **One theory library.** The HarmonyBox engine moves to a shared header that
   both the timeline and SuperCollider include. The timeline must not depend
   on SuperCollider, so the header goes to ofxOceanode core or the timeline
   addon, and HarmonyBox includes it from there.
4. **Show before you snap, snap before you transform.** Three levels of
   following, each one more invasive, each its own choice (see the roll below).

## The track itself

A **Harmony** track, at most one per timeline, pinned at the top under the
ruler (like the tempo track). Two thin rows:

- **Key row**: key sections (tonic + mode: "D dorian"). Most songs have one.
  A new key starts where you click; it lasts until the next one.
- **Chord row**: chord blocks over time, each `{chord, start, length}`. A chord
  is HarmonyBox's `Chord` (root, bass, intervals), plus an optional **scale
  override** (by default the chord's scale is `chordScale(chord, key)`: the key
  bent to the chord's notes).

Blocks show the symbol ("Dm9", "F/C") and, small, the Roman numeral in the key
("ii9", "IV/I"). They are coloured by function: tonic, subdominant, dominant,
borrowed and secondary chords each have a colour.

### Writing chords: four ways, from fastest to most guided

1. **Type them.** Select a span and type `Dm7 G7 Cmaj7 Cmaj7`, or numerals
   `ii7 V7 I I` (relative to the key). Each word becomes one equal block. A bar
   line `|` sets the bars: `Dm7 G7 | Cmaj7 |`.
2. **Palette.** A strip above the track shows the key's diatonic chords as
   buttons (I ii iii IV V vi vii°), with a second row of common colours:
   secondary dominants, borrowed iv and bVII, sus and add9 versions. Click to
   put the chord at the playhead for one bar, or drag onto the track. While
   the transport plays, clicking writes on the beat: you "play" the
   progression in.
3. **Generate.** Select a span → Generate → a style (HarmonyBox's: Functional,
   Jazz, Glass, Reich, Neo-Riemann, Neo-Soul, Modal) with its Color, Extension
   and Tension knobs, or a progression from the library (chord_progressions,
   standards). The result is ordinary blocks: edit them afterwards.
4. **From notes.** Select notes in a roll → "Chords from these notes" writes
   blocks where the notes change chord (the old harmonyDetector logic). Or bake
   a ChordBox or HarmonyBox playback into blocks.

### Editing

- Drag a block's edges to resize it and its middle to move it; Alt-drag
  duplicates. Snaps to the grid.
- Mouse wheel on a block moves its root by a fifth. Shift + wheel cycles its
  quality: maj, min, 7, maj7, m7, sus4, dim…
- Double-click opens the chord editor: a 12-key keyboard to toggle notes, the
  bass, inversion and scale override.
- Click a block (or press a key while it's hovered) to **audition** it, on the
  preview synth or the first following channel.
- Right-click: substitutions (tritone sub, relative minor or major, the
  parallel chord, a secondary dominant before this one).

## Who follows it, and how

### 1. Synths, through Global Pitch (the backbone)

A Global Pitch node gets a **"Follow harmony"** setting. Its choices are Off,
Key, Chord scale and Chord tones; the scope stays the node's own (All, Level,
Subtree). While it follows:
- Its **Scale Root** and **Scale** come from the harmony at the playhead:
  - **Key:** the key's scale.
  - **Chord scale:** `chordScale(chord, key)`.
  - **Chord tones:** the chord's own notes only, the strongest setting.
- Its own Transpose and Shift stay yours, as do its glides, which become the
  chord-change glide.
- Its Scale parameters show the values but you can't edit them while it
  follows (no fight between automation and harmony).

The SuperCollider side sees no change: it already reads Root and Scale from
Global Pitch through buses, with glides. Every synth already ticked for Global
Pitch follows the chords the moment the node follows.

**Timing:** the change is scheduled like a note, so the synths change
scale exactly on the chord's beat (the scheduling path already exists for
parameters).

**Limit, stated plainly:** Global Pitch snaps each note to the nearest scale
degree. That keeps everything in harmony, but it doesn't voice-lead: a line
drawn over C keeps its shape over F only as far as the snap allows. For
lines that should *move* with the chords, use the roll's Follow mode (below).

### 2. Piano rolls: three levels

Each piano roll lane gets a **Harmony** setting in its Lane tab, with four
levels. Each adds to the one before:

| Level | What you see | What is stored | What plays |
|---|---|---|---|
| **Off** | As today | Absolute notes | As written |
| **Show** | Chord names above the roll; the rows shaded per chord over time: chord tones bright, scale tones mid, others dark | Absolute notes | As written |
| **Snap** | As Show, and drawing or moving a note snaps to the scale (or chord tones, with Shift) *at that time* | Absolute notes | As written |
| **Follow** | As Show, notes drawn at the pitch they play now | **Degrees relative to the chord or scale** | Recomputed from the harmony at each note's start |

**Follow** is the powerful one. It's what Cubase calls "Chords" or "Scales"
and Studio One calls "Parallel":
- A note is stored as `{degree, octave, chromatic offset}` relative to the
  chord (or scale) sounding where it starts. A bass line drawn as "root, fifth,
  octave" stays root, fifth and octave when you change the chords above it,
  and an arp-like figure keeps its shape.
- Changing a chord re-voices every following lane at once.
- **Sub-mode:**
  - *Chord:* degrees count chord tones (1st, 3rd, 5th, 7th…).
  - *Scale:* degrees count the chord scale's steps.
  - *Bass:* the root, with intervals above it, for bass lines.
- **Notes held over a chord change:**
  - *Hold:* keeps its pitch, the default.
  - *Retrigger:* plays the new degree.
  - *Glide:* slides to the new degree.
- **Switching a lane to Follow** converts its notes from absolute to degrees
  against the current harmony, losing nothing (chromatic offsets keep notes
  outside the chord). Switching back bakes the sounding pitches.
- Mutation, random deviation and the scale mask already work in pitch classes.
  In Follow they work in degrees: "a note may move one degree" stays in
  harmony by construction.

**A chord brush** for any roll: hold C (or choose "Chord" as the draw tool) and
one click draws the chord sounding at that time as a stack of notes, in the
current voicing (close, open or drop-2, with the HarmonyBox voicer keeping
movement minimal from the previous chord). With Follow on, it draws degrees, so
the stack re-voices as the chords change.

### 3. The Arp: "Chords from"

The Arp tab gets **Chords from: this roll / the harmony track**:
- **This roll:** as today.
- **The harmony track:** the arp plays the chord sounding at each step. The
  roll then holds only *where* it plays and over which range: draw one long
  note per section to set the register and the active spans.
  - Each "chord" in the roll is a range marker (lowest to highest note).
  - The arp takes the harmony's chord within that range, voiced from the bass
    up.
- Every Arp control stays as it is (order, octaves, Each loop…).

### 4. A chord instrument: the harmony made audible

**"+ Track > Harmony pad"** makes an instrument channel (any synth) whose notes
come from the harmony itself:
- A rhythm lane (gates) says when it strikes.
- The harmony says what: the voiced chord, with minimal movement between
  chords.
- Options: voicing (close, open, drop-2, shell), range, with or without bass,
  and a separate bass channel playing the root or bass note.

This covers "I just want to hear the chords" in one click, and it's the
reference sound for writing over the progression.

### 5. The patch: a Harmony node

A **Timeline Harmony** node (core or timeline addon, no SuperCollider) reads
its timeline's harmony at the playhead.
- **Outputs:**
  - Root (0–11)
  - Bass
  - Chord (pitch classes, or MIDI notes voiced in a range)
  - Scale (relative to Root, as Global Pitch and HarmonyBox use it)
  - Key tonic and mode
  - Tension
  - Chord phase (0–1 through the current chord)
  - Chord change (a trigger)
- **Timing:** a chord change is scheduled like a note, so synths fed from it
  change exactly on the beat.
- It registers a `chordlink` provider, so the ArpeggiatorBox and anything
  else that already reads ChordBox can read the timeline's harmony instead,
  with no changes there.
- Forms v2 takes it as its "timeline" source (`setTimelineSteps`), which was
  reserved for this.

This is the general escape hatch: graphics, lights and custom patches can
follow the song's chords as easily as the synths.

## ChordBox and HarmonyBox afterwards

Both stay as they are, as patch generators. Two bridges:
- **Bake:** "Write to harmony track" on either node renders its progression
  over a selected span, or over the song, into blocks. Edit them from there.
- **Read:** "Chords from: the harmony track" on HarmonyBox replaces its bank
  with the timeline's chords. Its voicer, tension and outputs keep working,
  driven by the song.

Live linking the other way (a ChordBox *driving* the harmony track) is
possible, but I'd leave it out: the track would then show chords it doesn't
own, and editing them would make no sense. Baking keeps one source of truth.

## Macro and nested timelines

A macro timeline (or a dependent one) uses the harmony of the timeline that
places it, at its placed position, unless it has a harmony track of its own.
Global Pitch scopes (Level, Subtree) already let a macro carry its own key.

## Storage

On the sequence:

```
harmony: {
  keys:   [{beat, tonic, mode}],                // sorted, first at 0
  chords: [{beat, length, root, bass, iv[], scale?}]
}
```

On each piano lane: `harmonyMode` (Off, Show, Snap, Follow), `followAs`
(Chord, Scale, Bass), `heldNotes` (Hold, Retrigger, Glide). In Follow, each
note gets `{degree, octave, offset}` next to its pitch. The pitch is kept as
the last sounding value, so older builds still open the file.

## Phases

1. **Track and view** (medium):
   - The harmony track: key and chord rows; typing, palette, editing, audition.
   - The theory header shared out of HarmonyBox.
   - Rolls: **Show** and **Snap**.
   - Global Pitch **Follow harmony**.
   - *Result: write a progression, see it in every roll, and every Global
     Pitch synth is in key, on the chord's beat.*
2. **Reading it everywhere** (small to medium):
   - The Timeline Harmony node and its chordlink provider.
   - Arp **Chords from: harmony track**.
   - Bake from ChordBox and HarmonyBox.
   - Forms v2 source.
3. **Follow** (large):
   - Degree-relative notes, conversion both ways, and held-note policies.
   - Mutation and deviation in degrees.
   - The chord brush.
4. **Composition aids** (medium):
   - Generate over a span, the progression library, chords from notes.
   - Substitutions.
   - The Harmony pad and bass channels.

## Open questions for you

1. **One harmony per timeline, or per folder?** One per timeline is simpler and
   matches Cubase. Per folder would let two song parts use different
   progressions at once (a polytonal piece). My recommendation: one per
   timeline, with macro timelines able to have their own.
2. **Should Global Pitch's Follow default to Chord scale or Key?** Chord scale
   sounds "right" sooner. Key is less surprising when you add a harmony track
   to a finished piece.
3. **Is Follow (degree-relative notes) worth phase 3's size for you?** It's
   the feature that makes changing a progression painless. Without it, Show,
   Snap and Global Pitch already cover a lot.
4. **The palette while playing:** should clicking write on the next beat or the
   next bar (or follow the grid)?
5. **Microtonal scales** (Forms v2 has cents): in scope, or 12-TET only?

## Answers (2026-12-19)

1. One harmony per timeline; macro timelines can have their own.
2. Global Pitch's Follow defaults to Chord scale.
3. Follow (degree-relative notes, phase 3) is worth building.
4. A palette click while playing lands on the next bar.
5. 12-TET only for now; cents later.

## Phase 1 as built (2026-12-19)

- **The theory** moved, unchanged, out of HarmonyBox's engine into core:
  `ofxOceanode/src/ofxOceanodeHarmonyTheory.h` (header only). HarmonyBox
  includes it (its own tests pass: 5361 checks). The timeline reads it
  through `src/Timeline/ofxOceanodeTimelineHarmony.h`.
- **Data**: `sequence.harmony` (shown, keys, chords, followers, follow),
  saved under "harmony" only when used, undone with the timeline.
- **The track**: "+ Track > Harmony" shows it under the tempo lane.
  - Key row: right-click for a key from there (tonic, mode) or to remove it.
  - Chord row: blocks with the symbol and the numeral, coloured by function.
    Drag to move, edges to resize (on the grid); a chord written or dropped
    over others cuts them. Wheel: the root by a fifth; Shift+wheel: the
    quality. Right-click: change (a symbol or a numeral) or delete.
  - Typing: "Type" (from the playhead's bar) or a double-click on empty
    space: "Dm7 G7 | Cmaj7" (bars split by |, one chord a bar without), or
    numerals in the key ("ii7 V7 | I").
  - Palette: the key's seven chords (triads or sevenths) in the left column;
    a click writes a bar of it at the playhead's bar, or the next bar while
    playing (Santi's answer).
  - Not yet: audition, substitutions, generate (phase 4).
- **Rolls**: a lane's Harmony setting (Off, Show, Snap). Show: chord names
  along the top, rows shaded per chord over time (its tones bright, its
  scale mid, the rest dark; the key's scale between chords). Snap: a note
  drawn or moved lands on the scale sounding there, Shift on a chord tone.
- **Global Pitch follows** without a core change: the harmony row's
  "Follow" lists the patch's Global Pitch nodes; those ticked get Scale
  Root and Scale (and Scale Bypass off) from the harmony at their
  timeline's playhead: the key's scale, the chord's scale (default) or its
  tones. Only when that changes, so a hand edit holds until the next chord.
  It lands on the frame, not exactly on the beat (Global Pitch's parameters
  take no timestamped events).
- Test: `tests/harmony_regression.py`.

## Phase 2 as built (2026-12-20)

- **Timeline Harmony node** (Timeline category, `src/Nodes/timelineHarmony.h`):
  reads the Harmony track of a chosen timeline (default: the first of its
  canvas) at that timeline's playhead. Outputs Root, Bass, Chord pcs, Notes
  (the chord voiced upwards from Low), Scale, Key, Mode, Phase (through the
  chord) and Change (a trigger on each new chord).
  - With ofxOceanodeSuperCollider it is also a chordlink provider on its
    Notes output: an Arpeggiator (or anything that reads ChordBox's link)
    cabled to it reads the chord at any beat, exactly on the beat.
- **Roll arp: "Chords from the Harmony track"** (a checkbox in the roll's
  arp): the arp takes the chords of the track instead of the held notes; it
  writes again when the harmony changes.
- **To Harmony track** (a button in HarmonyBox's and ChordBox's windows):
  writes the box's chords into the Harmony track of the first timeline of
  its canvas, from the bar the playhead is in, in one undo step there
  (Follow lanes re-voice in the same step).
  - HarmonyBox: its cards, one a bar; its key goes in there if it is not
    already the key.
  - ChordBox: one lap of a timed progression with its lengths (Random and
    Markov: the beats in View); the chord outputs' notes make the chord, the
    lowest its bass. Its key goes in only when the track has none (ChordBox
    has scales, not modes). Index order has no lengths: the button is off.
- Not built: the Forms v2 source (optional).

## Phase 3 as built (2026-12-20)

- A piano lane's Harmony setting has **Follow** (and the track menu's
  "Follow harmony"). Each note keeps its place in the harmony at its start:
  a degree, an octave and semitones off it (`harmonyDegree/Octave/Offset`,
  saved with the note), and the pitch that gave (`harmonyPitch`).
  - Change a chord and the following notes take the pitch their place has
    now. Edit a note's pitch and it takes its new place. Both happen in the
    same undo step as the edit (the harmony row re-voices after its own
    edits; the root update does the rest, in a timeline edit).
  - **Follow as**: Chord (degrees count chord tones), Scale (the chord's
    scale), Bass (semitones above the root). Changing it places the notes
    again as they sound.
  - Held notes keep the pitch of their start (Hold). Retrigger and Glide,
    and mutation / deviation in degrees, are not built.
- **Chord brush**: hold C and click in a roll with Show, Snap or Follow: the
  chord sounding there, voiced close upwards from its bass under the click.
- Tests in `tests/harmony_regression.py`.

## Phase 4 as built (2026-12-20)

- **Substitute** (a chord's right-click): tritone substitute of a dominant,
  relative and parallel major or minor, and its secondary dominant put
  before it (in the first half of its time).
- **Progressions** (in the Type popup): twelve common ones as numerals in
  the key there (pop, axis, fifties, ii-V-I, turnaround, royal road, canon,
  Andalusian, minor plagal, Dorian vamp, Mixolydian, 12-bar blues).
- **Generate** ("Gen" on the harmony row): HarmonyBox's styles, steps
  (how many chords), step (each chord's length: 1 beat, 1/2, 1, 2, 4 or 8
  bars; 1 bar by default), color, extensions, tension and seed ("Another":
  the next seed), written from the playhead's bar in the key there. The generator stays in
  ofxOceanodeSuperCollider: it fills a hook the timeline offers
  (`ofxOceanodeTimelineHarmonyTheory::generator()`); without it, Gen says so.
- **Chords from notes** (a roll's note menu): a chord wherever what the
  selected notes sound changes; passing notes shorter than a quarter join
  the chord before.
- **Fill from harmony** (an instrument track's menu): a clip over the whole
  progression with its chords voiced (a pad) or its bass notes (a bass
  line), following the harmony, so it moves when a chord changes. (Instead
  of a separate "Harmony pad" track type: any instrument can be the pad.)
- **Audition**: clicking a chord (without moving it) plays it on the
  selected instrument track, else the first track whose rolls show the
  harmony, for 0.8 s.


## Scales on the Harmony row (2026-12-20)

A region of the Harmony row can be a scale instead of a chord (`scale` on
the region, its steps above the root in `iv`; saved only when set).

- **Writing one:** type a root and a scale's name or its own steps:
  "C dorian", "D whole tone", "ii:phrygian" (a numeral in the key there),
  "Eb [0 2 4 7 9]". Typed text mixes chords and scales ("D dorian | G7 |
  C lydian"). A region's menu has "Make it a scale" (its own scale, the key
  bent to the chord, or any of the list on its root), "Another scale", and
  "Back to a chord". The wheel moves its root by a fifth; Shift+wheel picks
  the next scale.
- **The list:** major, dorian, phrygian, lydian, mixolydian, minor, locrian,
  harmonic and melodic minor, lydian dominant, altered, phrygian dominant,
  Hungarian minor, major and minor pentatonic, blues, whole tone, diminished
  (whole-half), half-whole, chromatic. Steps of no listed scale show as
  "[0 2 4 7 9]".
- **Who takes what:** what follows a scale takes all of it: Snap's shading,
  Follow as Scale, a Global Pitch following the chord's scale, the Timeline
  Harmony node's Scale output. What plays a chord takes its 1-3-5(-7) (steps
  1, 3, 5 and 7; 1, 3, 5 for a scale of fewer than seven): Follow as Chord,
  chord tones, the brush, Fill from harmony, audition, the arp's chords and
  the node's Chord and Notes outputs. A scale has no substitutes.
- **Picked from lists** (no typing): a region's right-click menu starts
  with three dropdowns: its root (from the key's tonic up, the notes
  outside the key marked), a chord quality or a scale (one list, chords
  then scales), and a chord's bass (a slash chord). The type popup (double-
  click empty space) has the same row and Insert: it writes the pick for a
  bar and moves on a bar, so a progression can be picked one after another.
- Drawn in teal, with its steps as ticks along its bottom edge.
- Tests in `tests/harmony_regression.py`.

## Review pass (2026-12-20)

- **Row:** a click plays a region without moving it (a drag starts after a
  few pixels); a left-edge drag can't make a negative beat or a region
  longer than it was. The wheel over a region is the region's (the view
  doesn't zoom too); Shift+wheel works on macOS (its horizontal wheel).
- **Keys:** the key row's menu changes the key block under the mouse (where
  it starts), or makes a new key at the click; "Remove this key" works on
  any key but the first. Before the first key, C major is drawn greyed.
  Positions read "bar 3 beat 2".
- **Typing:** words that read as nothing are named in red; a region's text
  that doesn't read says so. Flat numerals take scales ("bVII mixolydian").
  A secondary dominant too short to fit is greyed with a reason.
- **Scales as chords** pick the third, fifth and seventh by interval: minor
  pentatonic is Am, major pentatonic C, blues Cm (no longer sus chords).
- **Follow** leaves alone a lane a tool writes (the Arp follows through its
  own "Chords from the Harmony track"), and a lane switched into Follow
  places its notes as they sound (not from places kept from before).
- **Arp:** chords from the Harmony track land right in a stretched clip and
  re-render when the stretch changes; the option stays visible while on,
  with a note when no chord is under its notes.
- **Timeline Harmony** fires Change when what sounds changes (not on any
  edit), and recomputes its outputs only then.
- **Global Pitch followers** are kept per timeline; ticking one again sends
  at once.
- **Bake** puts the song's key back after the baked bars, and refreshes the
  arp in the same step.
- **Limit:** a repeating clip follows the harmony of its first pass (Follow,
  Snap and the brush place notes in the clip's content, which every repeat
  plays).

## Chord selection (2026-12-21)

- Cmd+click a chord adds it to the selection or takes it out (a Cmd drag
  copies); Shift+click adds every chord from the last one clicked; a drag
  over empty chord space selects the chords it spans (Shift/Cmd adds); a
  plain click on empty space, or elsewhere in the timeline, drops it. The
  selection lives in the controller (by start beats), not in the timeline:
  selecting is no undo step.
- Dragging a selected chord moves the whole selection by one grid-snapped
  shift (spacing kept, the first never before 0). Dragging the selection's
  outer edges (the first's left, the last's right) stretches it around the
  other edge: the dragged edge on the grid, beats and lengths scaled by one
  factor (proportional: inner boundaries may fall between grid lines), each
  chord keeping its minimum. An inner edge resizes that chord alone.
  On release the group is taken out and written back over what it covers
  (`theory::placeChords`), still selected. One undo step (the click's
  gesture). A click without moving on a selected chord selects it alone and
  plays it.

## Live knobs (2026-12-21)

The Harmony row unfolds (its arrow; a view, kept with the zoom in the view
state, never an undo step) to show four live knobs and, under each chord, a
one-octave keyboard of the notes it sounds (the bass brighter).

- The chords stay as written. `theory::sounding()` is how they play, in this
  order: **Sh** (Shift) (each tone moves N degrees along the key's scale, a borrowed
  note keeping its offset: I becomes ii, V7 becomes vi7; a scale region becomes
  the next mode; keys stay), **Neg** (negative harmony around the key's axis,
  as Global Pitch's Negative: C becomes Cm, G7 becomes Dm7b5, and the key's mode
  is mirrored), **Tr** (Transpose, semitones, chords and keys), **Inv** (which chord
  tone is the bass, in chords with no written slash; only inversion, no spread yet).
- Everything that follows reads the sounding harmony: Global Pitch followers,
  Follow lanes (they move with a knob and back), the Arp's "Chords from",
  Fill from harmony, the Timeline Harmony node, a roll's shading and chord
  brush, and Hear. The row names and colours chords as they sound; editing
  (typing, wheel, palette, substitutes) works on the written chords, whose
  symbol the hover tooltip gives.
- Global Pitch followers take the moved key and chords as their Scale Root and
  Scale; their own Transpose and Shift stay the user's. Inversion reaches only
  what voices a chord (the node's notes and bass, Fill, Hear, the brush), not a
  scale-snapping follower nor a lane following as bass (it takes the root).
- The knobs are saved with the harmony (only when set) and undone with the
  timeline. Test: `tests/harmony_live_regression.py`.
- **Gl** (Glide, 2026-12-21): the chord-change glide, in beats. Set, it becomes
  every Global Pitch follower's Shift Glide (the glide of a Scale or root
  change), in seconds at the timeline's tempo, sent again when the tempo moves
  it (clamped to Global Pitch's 10 s). Off (right-click; the default), the
  followers keep their own glide, and a value set by hand stays. Follow lanes
  don't glide: their notes are re-pitched, which needs Retrigger/Glide (not built).

## A key's tonic moves its chords (2026-12-23)

- Changing the key had no audible effect where chords were written (they are
  absolute; follow lanes and Global Pitch take the chord), which read as broken.
- The key row's menu, on the key under the mouse: **Tonic** moves every region
  that starts in that key (up to the next key) by the same interval, slash
  basses and scale regions too, so the numerals stay and the song is heard in
  the new key (`theory::moveKey`). **Tonic, chords stay** only renames the key
  (`theory::putKey`, as before).
- Still a rename: Mode, "A new key from here" (the chords are usually written
  when a modulation is marked), and the assistant's key tool (it writes the
  chords itself). A mode change by hand still renames the key; Variation's
  Random mode (2027-01-01, below) re-maps the chords by degree as they play.

## Follow: the short way, and bass from the bass (2026-12-25)

- A chord change puts a following note in the octave nearest the pitch it
  was written (or last edited) at (`harmonyAnchor`, saved as a fifth number in
  the note's places; older files anchor where the note sounded): within a
  tritone of it, not up from a root that rose. Under Db -> Bb a C5 melody note
  became an Ab5 before, an Ab4 now. The same chords always give the same notes
  (no drift over a cycle of edits); a tritone goes down. A pad moving C -> F
  -> G7 keeps C E G's register: F A C above, G B below.
- **Follow as Bass** counts from the chord's bass: a slash bass, or the tone the
  Inv knob puts there, else the root. A C pedal under Db/C stays C when the
  chord above becomes Bbm7/C (it became A before). So Inv now reaches Bass
  lanes too.
- Loading: a Bass lane's saved places (counted from the root before) are not
  read; its notes are placed again from their saved pitch, which is what they
  sounded, so an old file plays the same.

## Markov regions and Variation (2026-12-26)

The harmony can be drawn as it plays: a Markov region draws its chords from
weighted states, and Variation moves whatever chords play (written or drawn).
Both are theory functions of the harmony and the pass being played, so the
frame, the scheduler's look ahead and an engine all get the same chords.

- **Markov region**: a region of the chord row (`markov` on the region; moved,
  resized, cut and written over as any region). It has a step length and a
  list of steps; it starts on step 1 and plays one step each step length (the
  last cut at its end). A step is only what it plays and where it may go: a
  chord (`Dm7`, absolute), a numeral in the key there (`ii7`, `bVII`, follows
  the key) or a scale (`C dorian`, `ii:phrygian`), and a jump weight (0..1) to
  every step, itself included (all 0: the next step). Transpose and inversion
  are not a step's: Variation does them, over every chord.
- A step may hold a pool (2026-12-27): its first chord or scale and
  alternatives, each with a weight (0..1, shared out; all 0: the first).
  Each time the step is drawn one of them plays: the jumps choose the step
  (the function), the pool the colour (`i` / `i7` / `VI`). In the editor a
  card has a row per chord (its dropdown or typed field, a weight bar with
  its share, x), "+ alternative", and "Suggest": a menu of what could join
  the pool from its first chord (`theory::suggestAlternatives`): the other
  chords of the key with the same function (tonic I iii vi, subdominant ii
  IV, dominant V vii; sevenths for a seventh), then its substitutes
  (relative and parallel, a dominant's tritone substitute); each picked
  joins at half weight.
- Compact controls (2026-12-27): Drift (header slider): each loop pass, a
  slot is drawn again with this chance, else it plays what it played the
  pass before (100%: anew each pass, as before; 0%: a loop; counted from the
  start of a 1024-pass window, so the memory lasts that long; with a seed
  above 0 the evolution is the same every play). Land (a button on a
  card): the region's last slot is that step. Repeats join: consecutive
  slots playing the same chord are one longer chord, so a step's own
  ("itself again") bar sets how long chords last. Smooth / Bold (header
  slider, -1..1): each jump weight times 4^(-b(2s-1)), s the share of the
  candidate's notes the playing chord has; 0 leaves the weights as set.
- Made from the chord menu: "Make a Markov region" of the selected chords
  (their span; those chords as steps, any to any other) or of one chord (the
  key's seven chords, a bar each). Double-click or "Edit its steps..." opens
  its editor: a card per step, each with its chord or scale (a dropdown of
  the key's chords, sevenths and scales from each degree, as numerals, or
  "User": a field read as ChordBox reads names, through
  `ofxOceanodeChordNames::shared()` (core: ChordBox's chord and scale
  libraries, aliases and reading, which ChordBox's engine inherits;
  ofxOceanodeSuperCollider loads the shared one from its Pitchclass folder;
  unloaded, the row's own reading); numerals stay the row's) and a multislider
  of a bar per step (drag across the bars; right-click: never; its own bar is
  grey), the card of the step playing lit; presets for every card at once
  (even, in order, stay or go on, functional); "Write it out" writes the
  pass's draw as ordinary chords.
- **Variation** (the "Var" button): random transpose (chance, range,
  quantize, along the key or by semitones), random inversion (chance, up to
  which chord tone), and a transposition sequencer (intervals added one per
  period, cycling, wrapped at a modulo), each every N chords, bars or loop
  passes. A chromatic move takes the keys with it (a key begins wherever the
  move changes), so the numerals stay; along the key, keys stay. It applies
  after the Markov draw and before the knobs (Sh, Neg, Tr, Inv).
- **Seed** (in Var, shared by both): 0, the default, draws anew each loop
  pass and on a seek (the transport's generation); above 0 the same draws
  every pass, while what counts in passes still moves on.
- **Two views of the harmony**: `theory::soundingAt(h, scratch, roll)` is the
  harmony as a pass plays it (`rollOf(playContext)`: pass, generation,
  session salt); `theory::sounding(h, scratch)` is the reference draw (pass 0
  of generation 0). Edits read the reference: `reharmonize` (a Follow lane's
  stored notes), note placement, the piano tools (the Arp), Fill, a roll's
  shading. What plays reads the pass: a Follow lane is re-pitched from its
  notes' places in `repeatNotes` (it goes through the per-repeat path,
  `voicing.chance`), so its stored notes, the undo and the file stay as they
  are; Global Pitch followers and the Timeline Harmony node take the pass at
  the playhead (`playContextOf(ref)`: the pass of the engine playing the
  timeline, its transport wrapped in the timeline's loop); the row shows it.
- (2026-12-27) Steps lost their own length, first weight, transpose and
  inversion chances, and the Ton/Sub/Dom functions: Variation covers moves,
  and the editor became cards with jump multisliders. Old files load; the
  dropped fields are ignored.
- In the sounding copy a region's first drawn chord keeps the region's index
  (the row edits chord i and shows how chord i sounds) and the rest come
  after the written chords, `drawnFrom` naming their region.
- Engines copy the timeline when its signature changes: the harmony is in it
  now (`soundingHash`), so a harmony edit reaches what plays.
- Not done: an Arp's "Chords from" follows the reference draw, not each pass;
  a mode change still renames the key; the assistant does not write Markov
  regions or Variation; a region is made from a chord's menu, not from empty
  space; a key's Tonic moves numeral steps, not a region's absolute ones.
  With seed 0 the row shows the pass playing while a roll's shading and the
  stored notes show the reference draw. Tests:
  `tests/harmony_markov_regression.py`, `tests/harmony_markov_engine_regression.py`
  (on an engine, across a loop wrap).

## The chord map (2026-12-30)

A window for finding a progression by ear: **Map**, under the palette on the
Harmony row, opens it (one per Timeline window).

- **The centre** is the chord you are at: a chord selected on the track (the
  last of a selection), else the chord before the cursor (it follows the
  playhead until you pick one), else the key's I.
- **Three rings around it**, each chord placed by its root round the circle
  of fifths (the key's tonic at the top, the dominant side to the right; a
  ring's chords that would touch are pushed apart along it):
  1. *The key:* its seven chords (triads or sevenths, the palette's 3/7).
  2. *Colours:* secondary dominants (V7 of ii, iii, IV, V, vi), the parallel
     mode's chords the key lacks (borrowed), the Neapolitan, and the
     centre's tritone substitute when it is a dominant.
  3. *Moves from the centre:* the Neo-Riemannian P, L and R (one note moves)
     and its four chromatic mediants. Only around a major or minor triad
     (a seventh's 1-3-5); none around a sus or a diminished chord.
  No chord shows twice: L and R of C (Em, Am) stay in the key's ring.
- **Glow:** how well a chord follows the centre: half the functional pull
  (tonic → subdominant → dominant → tonic, the Markov editor's table), half
  how often the common progressions (`progressions()`) take that step; a
  dominant's resolution down a fifth is the strongest, its tritone
  resolution next.
- **Trail:** the last four chords before the cursor, as arrows between their
  places (those on the map).
- **Click** hears it (on the Hear target, as it sounds), with its bass kept
  near the last heard chord's (register kept, not voice-led).
  **Double-click** writes it at the cursor for the step (1 beat, 1/2 bar, 1 bar,
  2 bars), selects it, moves the cursor after it and makes it the centre: a
  progression is a walk across the map, each step one undo.
  **Right-click** goes there without writing. **Playhead** returns the cursor
  to the playhead's bar.
- Theory: `chordMap()` in `ofxOceanodeTimelineHarmony.h`, tested in
  `tests/harmony_regression.py`.
- Tabs (2026-12-30): **Neighbours** (the rings above), **Tonnetz**,
  **Functions**, **Modes**. All share the centre, the cursor, the step, 3/7
  and the clicks (click hear, double-click write and go there, right-click
  go there), and glow by the same score (`likelyAfter()`).
  - *Tonnetz:* the triads on the note lattice (fifths to the right, major
    thirds up-right, minor thirds up-left; an up-triangle major, a
    down-triangle minor), the centre's triad in the middle (a seventh's
    1-3-5; a chord with no major or minor triad: the key's tonic). Each edge
    is a one-note move (P, L, R); triads with notes outside the key are
    dimmer; notes of the key are brighter. Triads only (3/7 does not apply).
    `tonnetzTriad()`, `tonnetzOrigin()`.
  - *Functions:* columns tonic, subdominant, dominant; rows in the key,
    borrowed from the parallel mode, and secondary dominants and substitutes
    (V7 of each, subV7, vii°7, the Neapolitan, iv, I6 or a Picardy I).
    `functionGrid()`.
  - *Modes:* each degree's chord in all nine modes on the key's tonic,
    brightest (Lydian) to darkest (Locrian), then harmonic and melodic
    minor; the key's mode highlighted, chords the key already has faint.
    `modalInterchange()`.
  - *Axes:* Bartók's axis system (Lendvai) as a wheel: the roots round the
    circle of fifths from the key's tonic, coloured by axis (tonic: I, bIII,
    #IV, VI; subdominant: IV, II, bVI, VII; dominant: V, III, bII, bVII).
    Lines join each axis's pole and counterpole (a tritone apart, thick) and
    its secondary branch (thin); the centre's axis is brighter. Majors
    outside, minors inside (with 7: dominant sevenths on the dominant axis,
    maj7 elsewhere, m7). **Chords / Keys:** an axis point is a key area too;
    in Keys, a double-click writes a key change at the cursor on the key row
    (`putKey`: the chords stay as written, only the key's name changes), the
    wheel turns to the new key and its tonic chord is the centre.
    `axisOf()`, `axisWheel()`.
- **The pool** (2026-12-30), under the tabs: drag a chord from any tab (a
  pill, or a Tonnetz triangle), or Shift+click it, and it joins the pool at
  the step's length; drop it on a pool chord to put it before that one.
  Pool chords are as wide as they last: click to hear, drag to reorder,
  right-click for the length (1 beat, 1/2 bar, 1 bar, 2 or 4 bars),
  duplicate, remove. **To Harmony track** writes the pool at the cursor
  (`writeProgression`, over what is there, one undo step), selects it, moves
  the cursor after it and makes its last chord the centre; the pool stays
  (send it again elsewhere) until **Clear**. Kept while the app runs, per
  Timeline window; not saved.
- Not done: voice-led audition; likely-next from the project's own songs or
  `chord_progressions.json`; a trail outside Neighbours; likely-next by axis
  (a substitution on the centre's axis is not scored higher).

## Load: ChordBox's saved progressions (2026-12-30)

**Load**, beside Map, lists ChordBox's snapshots, banks and named presets
(`data/nodeSnapshots/ChordBox`: `snapshot_<k>.json`, `banks/*.json`,
`Presets/*.json`), a submenu each, with no ChordBox in the patch. Hovering one
shows its key and chords; clicking writes them from the playhead's bar (the
next bar while playing), selected, one undo step, as ChordBox's own
**To Harmony track** does.

- What comes along: the chords its chord outputs play (not Scale, Root, Key
  or Sum outputs), with their lengths: one lap of an Ascending or Descending
  progression; a take of a Random or Markov one (seed 1, a lap's length, at
  least 16 beats); an Index one each step once, a bar each. Its key (the
  global key, the mode by the global scale's name) goes in only when the
  track has no key. Voicings, spread, inversion and the outputs' other
  settings do not: the track keeps chords, not voicings.
- How: the timeline's `progressionSources()` slot (filled by
  ofxOceanodeSuperCollider, as `generator()`), and `writeProgression()`, which
  ChordBox's and HarmonyBox's To Harmony track now use too.
  `chordbox::harmonyItems()` (`scChordBoxHarmony.h`) is the one reading of a
  ChordBox state for both.
- Not read: a ChordBox's state inside a patch preset (load the patch preset
  and use the node's To Harmony track).

## Scale stacks, a lane's own stack, Random mode, Accumulate (2027-01-01)

Built to bring "The Architecture of Clouds" (a functional-harmony generator
in fourths chords, a new mode every chord, a key that climbs by fifths) onto
the Harmony track. Each is saved only when set: older files save as before.

- **Scale stack**: a chord built by stacking steps of the key's scale on a
  root: `size` notes, each `step` scale steps above the last. 4 by 3 is the
  fourths chord of that degree, 5 by 2 its ninth chord in thirds.
  - Typed anywhere a chord is: `I:stack4x3`, `D:stack5x2`, and over another
    bass `iii:stack4x3/I` (a note or a numeral after the slash). A region's
    menu has **Make it a scale stack** (notes, steps apart; **Back to a plain
    chord**); a Markov step's dropdown lists the fourths of the seven
    degrees, any other stack is typed ("User").
  - Its notes are its intervals (`iv`, from the key where it was written or
    drawn), so everything that reads a chord reads it: its tones, its scale,
    a roll's shading, Fill, the brush, the Harmony node. A Follow lane's
    places (`placeSteps`) are its own notes, in pitch order from the root: no
    third or fifth is looked for (a fourths chord has no fifth, and Follow as
    Chord would have played one). Its slash bass is a bass line's root.
  - On the row it reads `C:stack4x3` with `I 4x3` under it. Saved on the
    chord as `"stack": [size, step]`.
  - Limit: a written stack keeps the notes of the key it was written in; a
    key renamed by hand afterwards does not restack it (Random mode does).
- **Follow as Stack** (a lane's Harmony setting, beside Chord / Scale /
  Bass): the lane counts its notes in a stack of its own on the chord's root,
  along the key there: the colour another part plays over the same harmony
  (5 notes 2 apart: the ninth chord on the degree, while the row's chord is
  in fourths). Between chords: on the key's tonic. No second chord on the
  harmony: the lane chooses its reading, as it chooses chord, scale or bass.
  Saved as `pianoFollowAs` 3 and `pianoFollowStack: [size, step]`.
- **Random transpose** (Var) has a direction (**up or down**, **up only**,
  **down only**) and **Accumulate**: each period's move adds to where the
  moves before it left the harmony (by 7, up only, with a chance: the key
  goes round the circle of fifths), wrapped at the octave (or the scale).
  It counts from the first period of the pass, so it starts over at each
  loop wrap; counted in passes it adds up from the first pass. Seed above 0:
  the same walk every pass; Seed 0: another each pass. `transposeAccumulate`,
  `transposeDirection`.
- **Random mode** (Var): each period (every N chords, bars or passes) the
  key's mode is drawn from a list of modes, on the same tonic. The chords
  move with it degree by degree, each note as far above its degree as it
  was (`remodeChord`): written chords, a Markov region's, scale stacks (still
  stacks, in the new mode) and scale regions (the new mode from their
  degree). C major's Em plays as C phrygian's Eb, G7 as Gm7b5. The sounding
  key carries the mode, so Follow lanes (chord, scale, bass, stack), Global
  Pitch followers, the Harmony node and the row all read it; the written
  chords and keys stay. A mode listed twice is drawn twice as often (the
  popup's checkboxes keep one of each: a weighted list is written in the
  file). Applied after the Markov draw and before the transposes: a numeral
  step is read in the written key, then moved to the drawn mode (so `ii` is
  the mode's own chord on its second degree, not a minor chord forced on
  it). `variation.modes: {list, unit, every}`.
- Tests: `tests/harmony_stack_regression.py`,
  `tests/harmony_random_mode_regression.py`.
- Not done: the assistant does not write stacks or Random mode; Random mode
  draws uniformly (no chain between modes); Accumulate does not carry on
  across loop passes (the pass is the unit everything is drawn in).
