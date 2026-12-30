# Sequencing patterns: plan

Status: **built 2026-12-30** (phases 1-3, and phase 4's Make an arrangement
and Print; uncommitted), as described in `timeline.md`, "Arranging
patterns". Differences from the plan below: the pattern is set from the
block's menu only (the Clip settings window has no section for timeline
clips); changing a block's pattern refits its pass like Fit does (a block of
whole passes keeps as many); Print writes into a new pattern of the pattern
timeline rather than a new timeline (no second set of tracks driving the
same instruments). Tests: `tests/pattern_arrangement_regression.py`.
Originally: Written 2026-12-30 on branch `daw-channels`,
after patterns were built (`timeline.md`, "Patterns"; uncommitted). Each
claim about today's code was read in the source unless marked
**[unverified]**.

## The goal

A song made of patterns, laid out in time like FL Studio's playlist: blocks
saying "P1, P1, P2, P3, P2", moved, resized and copied like clips, each block
playing its pattern from its start, exactly on time.

## The idea: a pattern number on clips that place a timeline

No new kind of track. A second timeline (the **arrangement**) has a timeline
track placing the pattern timeline (the one holding the tracks and the Song
macro). Placing a timeline already works: the placed timeline becomes
Dependent, follows the host's clock beat for beat, and each placing clip
plays it from its start (content offset, repeat, stretch, reverse, mute and
chance as on any clip).

The only addition: each placing clip says **which pattern** it plays.

```
Arrangement   1         5         9         13        17
Song (tl)    [P1      ][P1      ][P2      ][P3 ][P2      ]
```

## How the engine plays it today

- `rebuildPlayedMacros` (Evaluation.cpp) makes, for each timeline the played
  one reaches, a copy with absolute paths (`PlayedMacro`), **and a mirrored
  copy** for reversed clips (`reversed`, `mirrorLength`).
- `playedSequences` gives each placing clip's repeat a placement (time map,
  window, instance key); the clip picks its copy with
  `playedMacroAt(track, clip.reversed)`.
- The value walk, scheduler (with its lookahead), Global Tracks
  (`applyGlobalTracks`, through `playedSequences`) and placed Wave clips
  (Players.cpp, `playedMacroAt(track, clip.reversed)`) all read those copies.

So a reversed clip already plays "another version" of the placed timeline.
A pattern is the same thing: one more key on the copy.

## What changes

**Data.** `int placedPattern = -1` on `ofxOceanodeTimelineClip`: the pattern
a clip on a timeline track plays (0-based); -1 plays whatever pattern the
placed timeline is on (today's behaviour, and every existing file). Saved as
`"placedPattern"` only when set; hashed in `sequenceSignature` so the engine
rebuilds when it changes.

**Engine.**
- `PlayedMacro` gets `int pattern = -1`. `rebuildPlayedMacros` makes, besides
  the default pair (forward and mirrored), a pair per pattern that some clip
  placing that timeline asks for, each copy switched with `switchPattern`
  (`mirrorLength` from that pattern's clips). Only the patterns used, so a
  song with three patterns makes three pairs, not 99.
- `playedMacroAt(track, reversed, pattern)`: the copy for the clip's pattern,
  else the default one. Used in `playedSequences` and in the placed Wave pass
  (both have the clip at hand). Lookups without a clip (macro gating, the
  macro node's Active) stay as they are: the macro is the same node whatever
  the pattern.
- Carried timelines (a macro placed as a whole) and timelines placed inside
  the placed one use their default copy. A pattern applies to the timeline
  the clip places.
- Because each pattern is its own copy, the switch at a block boundary is
  exact: the scheduler sees the next block's copy ahead of time, like any
  other clip edge. Two overlapping blocks with different patterns both play
  (as two copies would). Same-track overlap already resolves to "the later
  clip plays".

**Clip length.** `macroPassLength` / `macroTimelineLength` measure the
placed timeline's current pattern. A new clip placing pattern N measures
pattern N; changing a clip's pattern does not resize it (as today a placed
timeline growing does not).

**Editor.**
- A placing clip shows its pattern on the block ("P2"); none when -1.
- Setting it: in the clip's right-click menu and the Clip settings window,
  "Pattern: Follows timeline / 1..99". With several clips selected, it sets
  them all.
- A new placing clip takes the placed timeline's current pattern when that
  timeline uses more than one pattern, else -1. So drawing a block while the
  pattern timeline shows pattern 3 makes a P3 block.
- The block's miniature (`drawPlacedClip`) draws that pattern's clips.
- **Unfolded** timeline tracks (rows under the track, editable in place) show
  the placed timeline's current pattern. A block of another pattern is drawn
  dimmed, and clicking it switches the pattern timeline to that pattern, so
  what you edit is always the pattern you see.

**Song macro.** Its Pattern router keeps following the pattern timeline's
current pattern (now an editing choice: while placed, the arrangement decides
what plays). Optional: a "Pattern" output on the arrangement playing it (the
pattern under the playhead), for driving other things.

## Phases

1. **Engine and data (medium).** `placedPattern`, save/load, signature, the
   per-pattern copies, `playedMacroAt` with a pattern, the Wave pass.
   Test: `tests/pattern_arrangement_regression.py`: blocks of P1/P2/P1 drive
   a parameter with each pattern's values at the right beats, while playing
   with scheduling on (no stale event at a boundary), plus save/load, reverse,
   and -1 following the timeline's own pattern.
2. **Editor (small-medium).** The P label, the menu and Clip settings
   field, new clips taking the current pattern, the miniature.
3. **Unfolded rows (small-medium).** Dimmed blocks of other patterns, click
   to switch. Needs a read of `drawUnfoldedRows` first **[unverified]**: it
   draws the inner timeline's clips per placement.
4. **Later.** Make an arrangement from the pattern timeline in one step
   (a new timeline with a track placing it); "Print" an arrangement into one
   flat timeline; the Section track ideas of `song-sections-plan.md` (tracks
   on/off per block) on top, with Mute Tracks meanwhile.

## Open decisions

1. **Where the arrangement lives.** Proposed: a second timeline on the same
   canvas, any number of them (several song versions over the same
   patterns). Alternative: a fixed "Song" timeline made with the Song macro.
2. **Default for new blocks.** Proposed above: the pattern timeline's
   current pattern once it uses more than one. Alternative: always -1 until
   chosen.
3. **Unfolded editing of other patterns.** Proposed: click to switch.
   Alternative: edit any block's pattern in place without switching (each
   unfolded block shows its own pattern's clips; more work in the editor).
4. **Pattern timeline alone.** When nothing places it, it plays its current
   pattern on its own clock as now (pattern mode). Placed, it is Dependent
   and only the arrangement plays it. Fine as is?
