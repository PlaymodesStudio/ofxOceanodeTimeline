# Pattern pages and song sections: plan

Status: proposal. **Superseded in part (2026-12-30):** a simpler form of
pages was built as **patterns** (`timeline.md`, "Patterns"): a Pattern field
in the scope bar and a Pattern router on the Song macro, no fall-through, no
per-pattern loop length, no Section track or Song mode. The rest below is
still a proposal. Written 2026-12-21 against branch
`daw-channels` (`71d4d9f`). Each claim about today's code is marked
**[code]** (read in the source), **[docs]** (from `timeline.md` /
`architecture.md`, not re-read in code) or **[unverified]**.

## The goal

A loop with many tracks already exists. Different subsets of its tracks make
different parts of a song (only the atmospheric tracks: an ambient intro; only
the rhythmic ones: a danceable part). The song should grow out of that loop
without copying its clips along a long timeline, so that:

- the loop stays one thing: a fix to the bass reaches every part of the song;
- the same tracks and instruments can hold several written contents, as FL
  Studio's patterns do (a variation is written, not rolled by chance);
- a part of the song is a named **section**: which tracks play, and which
  content each one plays;
- the arrangement is a row of section blocks, moved and resized like clips;
- later, the same sections can be driven by a curve or a generator, and any
  result can be printed into an ordinary linear arrangement.

It has to stay inside the decisions of `daw-channels-plan.md`: a linear,
Reaper-style arrangement, built on top of the patch, no clip launcher.

## The idea: a timeline with pages, and two ways to play it

A timeline gets **pages**. Its tracks, instruments, mixer strips and targets
are the same on every page; what changes is the clips. Each page is a short
loop.

A timeline with pages plays in one of two modes, as FL Studio's PAT / SONG
switch:

- **Pattern mode**: the page shown loops. This is where material is written.
- **Song mode**: the **Section track** plays: blocks in song time, each
  saying which tracks play and from which page.

Both are the same timeline, in the same window, with the same tracks. There
is no second timeline and nothing is placed in anything.

| Term | Meaning |
|---|---|
| **Page** | One set of clips for the timeline's tracks, with a name (Main, B, Fill) and its own loop length. |
| **Fall-through** | A track with no clips on a page plays its clips of the first page. A variation page only holds the tracks it rewrites. |
| **Section** | A named row of choices, one per track: off, or which page. Defined once, used many times. |
| **Section block** | A section placed in song time, with a length. |

## What it looks like

**Pattern mode.** Page tabs beside the scope bar; `+` makes a page (empty, so
everything falls through) or duplicates the one shown. Clips that fall
through from the first page are drawn dimmed; editing one asks "edit Main, or
make this track its own on B?".

```
[ Main ] [ B ] [ Fill ] [+]            PAT | song
          1         5         9
Pad      (pad clip, dimmed: from Main)
Kick     [ rewritten kick       ]
Hats     [ rewritten hats       ]
Bass     (bass clip, dimmed: from Main)
```

**Copying between pages.** A variation starts from the original and changes
only what differs, so copying has to be one gesture at each size:

- **The whole page**: **Duplicate page** on a tab's right-click menu makes a
  new page with real copies of every clip (not fall-through), and **Copy
  page contents to...** lists the other pages (replace what is there, or add
  to it).
- **A track**: **Copy this track's clips to page...** in the track menu, and
  **Make its own here** on a track that falls through (copies the first
  page's clips of that track onto the page shown).
- **A selection of clips**: the ordinary copy, then switch page and paste:
  clips land on the same tracks at the same beats. **Send to page...** in the
  clip menu does it without switching.

Copies are independent: later edits do not follow the original. Fall-through
is the linked case, a copy the unlinked one.

**Song mode.** The ruler is song time. The Section track is on top; each
track's row shows, read-only, what the blocks make it play.

```
[ Main ] [ B ] [ Fill ] [+]            pat | SONG
            1        17        33       41                 73
Sections  | Intro   | Build   | Break  | Groove | Groove 2 | Outro  |
  Pad       M M M M M M M M M M M M M M ........................ M M M
  Kick      ......... M M M M F ........ M M M M  B B B F ...........
  Hats      ............................ M M M M  B B B B ...........
  Bass      ......... M M M M M ........ M M M M  M M M M ...........
```

Blocks behave like Marker Track markers that have a length: colour, name,
drag to move, drag an edge to resize, Alt-drag to duplicate, click to seek.
Double-clicking a page name on a row jumps to that page in Pattern mode.

**Section matrix**: opened by double-clicking a block, or as a panel under
the timeline. Tracks are rows, sections are columns, a cell is off or a page.
Clicking a cell cycles off / Main / B / ...; a column header sets the whole
section to one page.

```
            Intro  Build  Break  Groove  Groove 2  Outro
Pad          Main   Main   Main    -        -      Main
Kick          -     Main    -     Main      B       -
Hats          -      -      -     Main      B       -
Bass          -     Main    -     Main     Main     -
exit fill     -     Kick    -      -       Kick     -
```

**Exit fill**: a per-section option. In the last bar (or last N bars) of each
block of that section, the listed tracks play the Fill page instead. It
belongs to the block's end, so it follows the block when moved or resized.
`fillFxPattern` already writes this shape ("the last N beats of every M
bars") for FX tracks **[docs]**.

## How it plays

Every engine plays a copy of its timeline, rebuilt in `syncPlayer` when the
source changes; Mute Tracks already get their bindings added to that copy
there **[docs]**. Pages and sections are resolved at the same point, so the
engine always plays an ordinary linear timeline:

- **Pattern mode**: the copy holds, per track, the clips of the page shown
  (or of the first page, by fall-through), and the page's loop.
- **Song mode**: each block is expanded into clips. For every track the
  section turns on: that track's clips of the chosen page, starting at the
  block's start, the page repeated to the block's end, cut there; the exit
  fill replaces the last bars.

Nothing changes in evaluation, the scheduler or `isTrackAudible`. Track ids
are the timeline's own, so mixer strips, Wave nodes, Mute Tracks, FX Tracks
and driven solo keep working as on any timeline **[unverified: follows from
what was read, not tried]**. "Print to arrangement" is saving the expanded
clips as real ones.

## What exists today

| Piece | State |
|---|---|
| Several timelines, each in its window, each with its own loop | Works **[docs]** |
| Marker Track: titled, coloured markers, each colouring the span to the next; Go To Marker | Works **[docs]**. The UI to copy for section blocks |
| Mute Track: blocks that silence listed tracks' mixer strips, timestamped, with a glide ending on the block's edges | Works **[docs]**. The mechanism for clean section edges on channel tracks |
| FX Track fill pattern | Works **[docs]** |
| Clip Repeat | Works **[docs]** |
| Clip chance, lane chance, linked chance | Works **[docs]**; the probability part of a later generator |
| A Toggle lane that drives its track's solo | Works, only on the timeline an engine plays itself **[code]** (`isTrackSoloed`) |
| A timeline placed as clips in another, repeating | Works for notes and automation **[docs]**, with the limits below |

## Findings about placed timelines

The first sketch of this feature nested the loop inside a Song timeline. What
the code says about that:

1. **A placed timeline can repeat inside one long clip** (Repeat) **[docs]**.
   One pass is the end of its last clip (`macroTimelineLength`), not its loop
   brackets **[code]**.
2. **Mute and solo on a placed timeline's rows are not per placement.** They
   are the source timeline's own track state **[docs]**;
   `isTrackAudible(track)` takes only the track, at about 15 call sites
   **[code]**.
3. **Wave clips of a placed timeline did not play** (the Wave pass skipped
   every placement). Fixed on 2026-12-21, see the work item below.
4. **Mute Tracks in placed timelines are not resolved** **[docs]**; FX Tracks
   probably the same **[unverified]**.
5. **Driven solo does not reach placed timelines** **[code]**. An earlier
   suggestion in conversation ("a lane can already drive track activity")
   holds only inside one timeline.

## Alternatives considered

- **A. The loop placed inside a Song timeline**, a Section track switching
  its tracks per block. Needs findings 2 to 5 fixed, and cannot give one
  track a different content than the others: a placement maps the whole
  timeline through one time map.
- **B. One long timeline, sections as mute rules**: every clip on Repeat,
  stretched to the song's length, Mute Track blocks as sections. Nothing to
  build, **and it can be tried today**. But the loop stops being a place of
  its own, a track with several clips does not repeat as a group, gated
  instruments keep playing, and non-channel tracks are not gated.
- **C. Two timelines, the Song compiling the Loop's clips.** The same
  expansion as this plan, with the patterns laid out along one timeline and
  the song in another. Pages replace it: same engine work, without two
  players on the same tracks and without resolving one timeline's tracks from
  another.

## Done: Wave clips on placed timelines

Built on 2026-12-21, not needed by pages but an open leftover of the
multi-timeline plan. The engine's Wave pass now reports the Wave clips of
the timelines it places: under the placed timeline's own track key (so the
Wave Track node that plays the track needs no change, and none was made in
ofxOceanodeSuperCollider), with a clip id of the placing engine's, every
frame (inactive outside the placing clips, so the file is loaded beforehand
and the voice stops as any clip's). Details in `architecture.md` ("Wave
tracks play on any timeline"); test: `tests/placed_wave_regression.py`.

Left out: a reversed placing clip and a Macro Morphing Track play no Wave
clips; two clips playing the same timeline at once share its Wave voices
(one of them sounds). Tested against a mock backend only: not yet built
into the app nor heard.

## Data model

```cpp
// on the sequence (saved; a timeline without pages saves nothing new)
struct ofxOceanodeTimelinePage { int uid; std::string name; double loopBeats; };
std::vector<ofxOceanodeTimelinePage> pages;      // empty: one implicit page
int shownPage = 0;                               // a view setting
bool songMode = false;

// on a clip
int page = 0;                                    // uid of its page

struct ofxOceanodeTimelineSectionChoice { std::string trackId; int page; };  // listed = on
struct ofxOceanodeTimelineSection {
    int uid;  std::string name;  ofColor color;
    std::vector<ofxOceanodeTimelineSectionChoice> plays;
    std::vector<std::string> exitFillTracks;  int exitFillPage = -1;  double exitFillBeats = 4.0;
};
struct ofxOceanodeTimelineSectionBlock { int uid; int sectionUid; double startBeat, durationBeats; };
// on the Section track:  bool isSectionTrack;  sections;  sectionBlocks;
```

A track a section does not list is off. A track added later is off in every
existing section until ticked, with one "add to all sections" action.
Existing files load with every clip on the one implicit page.

## Phases

0. **Trial by hand (no code).** Alternative B on the real song, to hear
   whether on/off sections are musically enough and where tails get cut.
1. **Pages, Pattern mode (medium).** Model, save/load, undo, page tabs, the
   page filter with fall-through in `syncPlayer` and in the drawing, per-page
   loop length. Useful alone: several short loops on the same instruments.
2. **Section track and Song mode, whole pages only (medium).** Sections,
   blocks (UI from the Marker Track), the expansion, the mode switch, the
   read-only rows. A section is "page X, these tracks".
3. **Per-track page and exit fills (small to medium).** The full matrix.
4. **Edges (small).** Per track: "cut" (strip gate with glide, as a Mute
   Track) or "let ring" (no new notes, tails play out). Returns always ring.
5. **Print (small).** "Make arrangement from sections": the expanded clips
   become real clips on a new timeline, for hand editing.
6. **Later.** An energy curve with a threshold per track; a section graph
   with bar-quantized weighted transitions. Both only write section blocks.

Risks to settle at the start of phase 1:

- **Rebuild cost**: the expansion joins `sourceSequenceSignature`, so an edit
  rebuilds once, not per frame; a long song times many tracks is many clips.
- **Edits while playing**: a clip edited on a page must reach the notes
  already queued in Song mode (`invalidateSchedule`).
- **Every place that walks `track.clips`** (drawing, selection, copy/paste,
  the assistant's state, MIDI export, bounce) must know about pages. This is
  the real size of phase 1 and should be counted before starting.

Tests: a new `tests/pattern_pages_regression.py` plus the existing
`tests/*_regression.py`.

## Open decisions

1. **Does a page switch the whole timeline, or can it be chosen per track?**
   Proposed: both, in order. Pattern mode always shows one page for all
   tracks; in Song mode phase 2 uses whole pages and phase 3 adds the
   per-track cell. Fall-through already gives most of the per-track case.
2. **Phase at a block's start.** Proposed: every block starts its page from
   the beginning. The alternative (pages keep running in song time, blocks
   only open and close tracks) keeps long evolving pads continuous; it could
   be a per-track option.
3. **One-offs.** May Song mode also hold ordinary clips (a single
   hand-written bar that overrides a page)? Proposed: yes, on a "song" layer
   that only Song mode plays.
4. **Non-audio tracks.** Automation, Global, Harmony, FX and Mute tracks:
   per section like any track, or always on? Proposed: Harmony and Global
   always on and not paged, the rest per section.
5. **Pages on macro timelines and placed timelines.** Proposed: pages on any
   timeline; a placed timeline plays the page chosen on the placing clip.
   Not in the first build.
6. **Switching pages while playing in Pattern mode.** At once, or on the next
   bar or loop end (the launch quantize a free timeline already has)? This is
   the closest the feature comes to a clip launcher; proposed: quantized to
   the loop end, by hand only, no grid of launch buttons.
