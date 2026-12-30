# Composition assistant (read, edit, build sound, hear, learn, convert)

The **Composer** panel is closed until you open it (Window menu > Composer);
it then docks as a chat column to the right of the timeline (moved anywhere after that,
ImGui keeps it there). It lets you talk about the song on the timeline with Claude Opus
5.5. It reads and explains the song (phase 1) and edits its music (phase 2):
notes, drum rows, swing, harmony and key, clips, loop, tempo and track mutes,
live, one undo step per request. Phase 3 lets it build sound: instrument and
effect controls, a kit's pads and samples, modulation routes, mixer strips,
new instruments, effects, returns, Mute and FX tracks. Phase 4 lets it hear
(an offline render measured into numbers) and learn (taste lines and notes
it proposes, which you accept or dismiss). It can also survey a hand-patched
project and turn its sounds into tracks, step by step (first part). Design: the "Timeline AI composition assistant
— design" doc (claude.ai).

## Using it

- Type a question and press Send (Cmd+Enter). The reply streams in; Stop
  ends the request at once (what streamed stays on screen; the request is not
  kept in the conversation). New conversation starts over.
- Context: what you selected in the last focused Timeline window (tracks,
  clips and the bars they cover) goes with each request; uncheck "Use
  selection" for the whole song, or type bars ("5-8").
- Edits: a small request is done at once; for a bigger one the assistant
  proposes a short plan and waits: press **Go** (or answer). Every request
  that changes something is **one undo step**: **Undo request** in the panel,
  or Cmd+Z in the timeline. **Allow edits** off makes it read-only again.
  A selection is also the request's scope: tools refuse to change tracks or
  bars outside it. If you edit a part while it works, it stops instead of
  writing over you. Nothing changes while the timeline's padlock is on.
- Effort: Auto uses `medium` for short factual questions and `high` for the
  rest ("why", "suggest", "how", "improve"); High and Medium force one.
- Cost: the top line shows the last request's cost and the session's; hover
  for the token breakdown. Each finished request also prints its cost.
- Taste tab: your taste profile (`bin/data/assistant/taste_profile.md`, made
  from `assistant/taste_profile_default.md` the first time). It is read when a
  conversation starts; an edit applies from the next conversation.
- Knowledge tab: the knowledge files loaded, and the sample index's size.
- Key: `bin/data/anthropic_api_key.txt` (the key alone). It is passed to
  curl in a private temporary config file, never logged or shown.

## How it works

| Part | File |
| --- | --- |
| Song state as text (pure: model in, text out) | `src/Assistant/ofxOceanodeTimelineAssistantState.h` |
| Read tools: definitions and live execution | `src/Assistant/ofxOceanodeTimelineAssistantTools.h` |
| Edit tools: definitions, validation, the undo step | `src/Assistant/ofxOceanodeTimelineAssistantEdits.h` |
| Agent loop: stream, tool rounds, cost | `src/Assistant/ofxOceanodeTimelineAssistantAgent.h` |
| System prompt and context block | `src/Assistant/ofxOceanodeTimelineAssistantPrompt.h` |
| What an audio addon adds (notes, mixer, samples) | `src/Assistant/ofxOceanodeTimelineAssistantProvider.h` |
| Sample index | `src/Assistant/ofxOceanodeTimelineAssistantLibrary.h` |
| Splice and Freesound tools (`search_sounds`, `get_sound`) | `src/Assistant/ofxOceanodeTimelineAssistantSources.h` |
| The selection the editor publishes | `src/Assistant/ofxOceanodeTimelineAssistantSelection.h` |
| The panel | `src/Assistant/ofxOceanodeTimelineAssistantController.h` |
| Streaming Messages API transport (core) | `ofxOceanode/src/ofxOceanodeAnthropic.h` |
| SC provider; Mixer Pro as text | `ofxOceanodeSuperCollider/src/integration/scTimelineAssistant.h`, `scAssistantMixer.h` |

Everything is header-only, included from translation units the app already
compiles (`ofxOceanodeTimelineAddon.cpp`, `ofxOceanodeSuperCollider.cpp`):
the app's Xcode project needs no change. The timeline builds without the SC
addon: SC knowledge, the mixer text and the sample roots come through the
provider interface, which `scTimelineAssistant::install()` registers.

- **Agent loop.** In the app process. A worker thread streams one request
  (curl, server-sent events) and assembles the reply; the panel's `update()`
  runs the tools on the main thread against the live model and starts the
  next round, up to 16 tool rounds per request. Request settings: model
  `claude-opus-5-5`, adaptive thinking with `display: "updates"` (the model's
  short notes between tool calls show in the chat), `output_config.effort`,
  `max_tokens` 64000, server-side refusal fallback (`fallbacks: "default"`),
  strict tool schemas with eager input streaming (inputs are parsed strictly
  and a bad one is returned to the model as `INVALID_JSON`). `stop_reason`
  is checked before any tool runs (refusal, output limit).
- **Prompt caching.** The prefix is frozen for a conversation: tools, then the
  system prompt (`assistant/prompt.md`, the knowledge files, the taste
  profile) with a cache breakpoint at its end; the history is append-only,
  every block echoed back unchanged (thinking blocks with their signatures),
  and a top-level `cache_control` caches the conversation up to its last
  block. A request that ends without an answer is removed whole, so the
  history never holds half a turn.
- **State.** `get_state("song")` is a compact summary: tempo, harmony with
  numerals, each track with its instrument, chain and strip, clips, Drum Grid
  rows as steps grouped by identical bars, note patterns with their repeat
  period, the Mute and FX tracks, then the mixer. The first request of a
  conversation carries it, so most questions need no tool call.
  `get_state("bars 5-8")`, `get_track` and `get_node` drill down.
  A Markov region prints as MARKOV with its steps and their jumps (regions
  with the same steps print them once); piano lanes show Avoid repeats, Keep
  in range and how mutation moves pitch; Drum Grid hits show their chance
  group (`g1`, which `set_drum_row` also writes).

## Edit tools (phase 2)

`set_notes`, `set_drum_row`, `set_swing`, `set_harmony`, `set_key`,
`add_clip`, `set_clip`, `remove_clip`, `set_loop`, `set_tempo`,
`set_track_muted`, `undo_last_change`. Notes and hits are written in the
notation the state is read in ("2.75 F#2 .3 v.9", ".... X... .... X...").

- **Validated whole.** A call is parsed and checked before anything changes;
  a refusal says why and changes nothing. Writes address a clip's content, so
  stretched, reversed or offset clips are refused; in a clip whose content
  repeats, the first pass is written and every repeat plays it.
- **Markov regions are kept.** `set_harmony` refuses to write over a Markov
  region, or part of one, unless an earlier entry of the same call removes it
  whole (`"0 - 32; 0 Cm9 16; ..."`); the refusal says so.
- **Echo.** Each result shows what now plays there, as `get_track` prints it.
- **One undo step per request.** The editor closes any open history edit on
  every idle frame, so an edit cannot stay open across tool rounds. Instead
  the first change of a request records a step (`beginTimelineEdit` /
  `endTimelineEdit`) and later ones fold into it (`foldTimelineEdit`). The
  step joins the Timeline window's undo order (`recordedSteps`, taken in the
  editor's `draw`), so Cmd+Z reaches it; editors drop note selections when
  content was replaced (`contentSerial`). `set_tempo` on the transport is a
  step of its own in the global history.
- **Your edits win.** Each part (a track, the harmony, the play settings) is
  hashed when a request begins and after each of the assistant's writes; a
  part that changed in between is refused. A user edit elsewhere makes the
  next change a new step, so undo never takes the user's work.
- **Scope.** The selection sent with the request bounds what may change.
- **A rewritten note keeps what it had:** handle values (a per-note cutoff),
  mutation and, when no velocity is given, its velocity; a new note takes
  its neighbour's handle values.
- **Drum rows.** A row is unrolled over the clip's content, the bars are
  replaced, and it is folded back to the shortest pattern that plays the same.
- **Stopped requests.** If tools already changed something, the rounds that
  ran stay in the conversation (the model must know what it changed).

## Sound tools (phase 3, first part)

`set_controls`, `set_mod_route`, `set_mixer`, `load_sample`
(`src/Assistant/ofxOceanodeTimelineAssistantSound.h`).

- **The real parameters.** A node's own parameters are set by name. A Box's
  window controls (most of its sound) come from the audio addon by their
  saved key ("Env2_Decay"): in ofxOceanodeSuperCollider a Box implements
  `scAssistantControls` (AnalogBox, SampleBox with its pads, PolyComb,
  WaspBox so far) and hands out the parameter its window edits. Every value
  is checked against the parameter's range first; a call applies whole or
  not at all; a parameter a track automates or a cable feeds is refused.
- **Mixer.** `set_mixer` edits one strip by named settings in musical units
  (level in dB, sends by return name, ducking by track name, Adapt by mode):
  a pure edit of the saved mixer block (`scAssistantMixerEdit.h`), applied
  through Mixer Pro's own state path, which clamps to each parameter.
- **Samples.** `load_sample` takes a file as `list_library` lists it and
  loads it onto a SampleBox pad; the pad's settings and row stay.
- **Splice and Freesound.** `search_sounds(source, query, type, bpm, key,
  max_seconds, page)` searches the user's Splice library or freesound.org;
  `get_sound(id)` makes a listed sound a file in `Supercollider/Samples`
  (Splice: copied to `Splice/`; Freesound: downloaded to `Freesound/`, the
  original when logged in, else the preview, with a line in `credits.txt`)
  and returns its absolute path for `load_sample` / `set_step_pattern`. The
  audio addon does the work with the sample browser's own code
  (`scSplice.h`: Splice's local database, read-only, no API; `scFreesound.h`:
  the browser's API key and login) on detached workers
  (`ofxOceanodeTimelineAssistantProvider::SoundJob`), polled through the
  agent's defer, so a stopped request never waits on the network. Without a
  Freesound key a search says where to get one; Splice is offered only when
  its app is installed; a bought but not downloaded sound is only counted.
- **Wave tracks.** `place_audio(track, name, file, beat, length_beats,
  fit_beats, keep_pitch, gain_db)` (in the graph tools) puts a file on a
  Wave track as one clip: a new track (`createWaveTrack`, then
  `requestWaveChannel` for its node and strip, waited for through the defer
  as `add_instrument` waits) or one there is. The clip is sized as a dropped
  file is (the file's length at the song's tempo); `fit_beats` sets one
  pass's length (`contentStretch`), `length_beats` loops or cuts it
  (`repeatContent`), `keep_pitch` turns on `waveTimestretch`. One undo step
  with the request (the strip's own step joins it). A file that is not WAV is first made
  WAV by the timeline's shared converter
  (`Timeline/ofxOceanodeTimelineAudioConvert.h`, cached under
  `Supercollider/Samples/Converted`), waited for through the defer.
- **Undo.** Node values are in no history, so a request keeps its own: each
  value before its first change, put back by **Undo request** and
  `undo_last_change` together with the timeline step. Cmd+Z in the timeline
  does not reach sound changes.
- Other Boxes and plain SynthDef nodes take `set_controls` on the parameters
  the node shows; a Box without `scAssistantControls` lists only those.

`set_step_pattern` writes a Box that plays a pattern of its own: the Rhythm
Box (a step sequencer that takes no notes from the timeline). `get_node`
shows its tracks and the current slot's patterns; the tool changes a track's
pattern (X accent, x hit, o ghost, ? on a chance, . rest), length, sample,
volume or mute, adds a track, and sets the Box's swing, in the request's
undo. The Box does it itself (`scAssistantPattern`,
`rhythmBox/scRhythmBoxAssistant.inl`), with the data its window edits.

## Graph tools (phase 3, second part)

`add_instrument`, `add_effect`, `remove_effect`, `add_return`,
`set_mute_track`, `set_fx_track`, `adopt_as_track`
(`src/Assistant/ofxOceanodeTimelineAssistantGraph.h`).

- Nothing is patched by hand: they call what the "+ Track" menu and the
  track graph call (`requestChannel`, `requestInsertEffect`,
  `requestAdoptChannel`, `createMuteTrack`, `createFxTrack`,
  `requestFxEffect`), which build, wire and record their own undo steps.
- Those run at the root's next update, so a tool hands the agent loop a
  **poll** (`Agent::defer`): the loop asks it every frame, the tools after it
  in the round wait, and it gives up after 30 s with a plain message.
- A new track or return is a step the timeline records itself. A request
  counts the steps it leaves (`EditSession::steps`: its own edits fold into
  one, each new track is another) and **Undo request** steps back that many.
  An effect added to a chain is a canvas edit: Cmd+Z in the canvas.
- `set_mute_track` / `set_fx_track` make the track or update the one of that
  name: targets ("all", "all except A", "only A, B"), gaps or blocks as beat
  ranges. An FX track's effects are added by kind; their per-block values
  stay the user's to set in the FX window.
- `adopt_as_track` is the first step of converting a hand-patched project:
  with no node it lists the instruments that are not tracks yet; with one it
  gives it a track and, when it reaches no mixer, its own strip. It refuses
  an instrument whose Gate or Pitch is cabled: that one is a generator track
  (below), or its cables go first.

## Converting a hand-patched project (first part)

`survey_patch`, `add_generator_track`, `remove_cable`, `set_lane_follow`,
`set_generator`, `tidy_canvas` (`src/Assistant/ofxOceanodeTimelineAssistantConvert.h`,
`...Survey.h`, instructions in `assistant/prompt_convert.md`). Primitives the
model plans with, one step at a time and with your Go; there is no "convert"
button.

- **survey_patch** is the patch as text, which the timeline's state does not
  show: every sound source, what is cabled into its gate and pitch (traced
  through portals and macro pins back to the sequencer, phasor or random
  source, with their seeds and patterns), where its audio goes (which mixer,
  which strip), and whether it is a track already. On GENERATIVE_MUSIC 194
  ("a box full of boxes") and 176 ("melodicmutations") it is about 4,000
  characters.
- **add_generator_track** gives a sound that something in the canvas plays a
  track with no notes: its strip is mixed, muted (Mute tracks) and arranged
  from the timeline while the generator keeps playing. A sound that reaches
  no mixer gets a Mixer Pro strip of its own; one that plays into an older
  mixer is refused with the steps to move it (read the old input, remove its
  cable, call again, set the new strip).
- **remove_cable** removes the cables into one input of a node, so a clip
  can play what a generator played. Undo request puts them back (so does
  Cmd+Z in the canvas).
- **set_lane_follow** sets how a Piano Roll lane follows the Harmony track
  (off, chord, scale, bass), in the request's undo step.
- **set_generator** makes a clip's notes or drum rows a live generated
  pattern, or freezes it. The generators are lane tools that
  ofxOceanodeSuperCollider registers; the timeline knows them by name only,
  writes the settings into the lane and lets the tool write the notes (one
  undo step). Without the audio addon it is refused.
  - "euclid", a Piano Roll clip (the roll's Euclid tab,
    `ui/scPianoRollEuclidean.h`, on EuclideanBox's own engine): one Box track
    as notes, written again when a setting, the clip's length or the harmony
    under it changes.
  - "walk", a Piano Roll clip (the roll's Walk tab,
    `Timeline/ofxOceanodeTimelineWalk.h`, on the Jazz Walk's own engine,
    `ofxOceanodeJazzWalk.h` in core, which the Jazz Walk node of ofxSantiNodes
    runs too): a melody wandering over the Harmony track's scale (or a named
    one), pulled to chord tones, with phrases, rests, motifs and trills. With
    seed 0 every repeat walks again. This one needs no audio addon.
  - "arp", a Piano Roll clip (the roll's Arp tab, the ArpeggiatorBox engine):
    the clip's notes are taken as chords and become their arpeggio; with
    fromHarmony the chords come from the Harmony track.
  - "metro", a Drum Grid clip (the grid's Metro tab, `ui/scDrumGridMetro.h`,
    on the MetroBox engine): one row as a MetroBox lane. Row n is lane n of
    one engine, so a row can follow, avoid, answer, choke or duck under
    another. The clip is the transport: each repeat goes on where the last
    ended, so phrases, fills and Change move on as in the Box; the grid shows
    the first repeat.
  They are how a canvas EuclideanBox, MetroBox, ArpeggiatorBox or Jazz Walk
  comes onto the timeline with the same rules, and how the model writes such
  parts when composing. `get_node` prints a MetroBox's playing lanes in the
  names "metro" takes, mutations included, so a lane carries over exactly;
  and a ChordBox's progression as chord symbols with lengths, for
  `set_harmony`. One MetroBox lane that plays several sounds is converted as
  rows with the same values, seed and id (they then play the same hits), or
  not at all.
- **tidy_canvas** runs the app's Auto Layout on the root canvas (not part
  of the request's undo).

The model keeps generators as generators by default and offers to transcribe
a pattern only when it can read it (a step sequencer's steps): it reads the
node, works out the timing from what clocks it, writes the clip with the
edit tools and says what it assumed. It asks you to save the project as a
new preset before the first change.

The user's direction (2026-12-22): canvas generators become lane tools with
the same behaviour (not the same draws), live, seedable with seed 0 for new
draws. Euclidean and Walk (piano roll) and MetroBox (Drum Grid) are done. A pattern starts with its clip (the Boxes count
from the transport's start). A repeat may play another number of notes than
the roll shows (the timeline lays out each repeat's voices from what that
repeat plays), and a Drum Grid generator gives each repeat its own rows.
In a lane that shares its instrument's voices with another lane of the same
clip, a repeat with another number of notes plays the written ones.

`wrap_track` (a graph tool) gives an adopted track the shape of one made
here: its instrument and effects go into a macro named after the track (the
timeline's own wrapping, which also happens when a macro control is added),
and a pitched instrument gets a Timeline Piano Roll node beside the macro,
cabled through Pitch, Gate and Velocity pins (the audio addon's
`feedNotesThroughNode`, the code new tracks are made with); the track's note
targets move to that node. One undo step.

Not built yet: capturing what a seeded or
random generator plays into a clip; moving what an older mixer did besides summing (its effects, sends
and master chain: the model moves the inputs one by one and reports the
rest); wrapping a converted track into its own
macro; saving the copy from code; Auto Layout inside macros.

## Hearing and learning (phase 4)

`render`, `analyze`, `propose_taste`, `propose_note`
(`src/Assistant/ofxOceanodeTimelineAssistantHear.h`, `...Analysis.h`).

- **render** asks the audio addon for an offline render of a range of bars
  (ofxOceanodeSuperCollider's Render Audio, started without its dialog): the
  master and, with stems, each server's first stem source. It stops playback
  while it runs, so **Allow renders** in the panel is off until you switch it
  on; Stop cancels a running render and gives the transport back. The Render
  Audio window's own settings are left as they were. A timeline on its own
  clock is refused. When it
  ends, every file is measured and the numbers go back to the model.
- **The measurements** (pure C++, no audio addon needed; made off the main
  thread; a 15 s stereo file takes about 70 ms): loudness in LUFS
  (BS.1770), peak, RMS, crest; energy in six bands; the strongest low partial
  as a note; left/right balance, correlation, side against mid; level per
  bar; onsets against the 16th grid (on the grid, swung, strays in ms, a
  steady lateness; on a full mix only the count, since parts cover each
  other's attacks: timing is read from a stem); and across stems, who owns each band and who shares the
  low end. No pitch track per note and no chord fit yet.
- **Proposals.** `propose_taste` and `propose_note` queue a line; the Taste
  and Knowledge tabs show them with Accept and Dismiss. An accepted taste
  line is appended to the taste profile; an accepted note to
  `bin/data/assistant/learned_notes.md`, which is read as a knowledge file.
  Both apply from the next conversation. Nothing is learned silently.

Not built yet: "work on a copy" (saving a preset copy from code; today the
undo step is the safety net, and for a conversion the model asks you to save
the project as a new preset first), a flash on changed tracks, A/B.

## Knowledge files

- `assistant/prompt_convert.md`: how to convert a hand-patched project
  (survey, copy, plan, what to keep as a generator).
- `assistant/prompt.md`: the instructions (phase-1 scope; the model's own
  musical knowledge leads, recipes and notes are defaults).
- `assistant/timeline/`: how the timeline works (tracks, clips, lanes, Drum
  Grid, harmony following, Mute and FX tracks, Markov regions, lane
  options and chance groups, Follow pitfalls).
- `assistant/recipes/`: style recipes, written as tendencies: future garage
  (with what the "futgar" song settled on), jazz noir (the "bohren" songs),
  ambient glitch ("sandglassdust"), abstract drum'n'bass (the Echo Map
  passes). Learned from the user's songs and their reactions (2026-12-29).
- `ofxOceanodeSuperCollider/assistant/nodes/`: node notes (SampleBox,
  AnalogBox with its matrix layout and the filter-made pitch glide,
  SuperSaw, TB303, PolyComb with Follow input, Filter4Pole, WaspBox, Mixer
  Pro with Adapt Wrap; SoundPalette: the instruments and library macros the
  user's recent songs use, and the ones they rejected); `assistant/library/`:
  where sounds are.

## Tests

- `tests/assistant_survey_test.py`: the survey on real hand-patched presets
  read from their files (194, 176, 68; no openFrameworks).
- `tests/assistant_convert_regression.py`: the survey on live nodes,
  remove_cable, set_lane_follow in one undo step, refusals.
  add_generator_track and tidy_canvas need the audio addon and a canvas: only
  in the app.
- `tests/assistant_graph_hear_regression.py`: Mute and FX tracks made and
  updated in one step, render through its poll with a stand-in renderer,
  analyze, proposals. Adding instruments and effects needs the audio addon:
  only in the app.
- `tests/assistant_analysis_test.py`: the measurements against synthesized
  files with known answers (a few seconds, no openFrameworks).
- `tests/assistant_sound_regression.py`: the sound tools on real core nodes
  with a stand-in provider (types, ranges, pads, routes, the request's undo).
  What the SC Boxes and Mixer Pro do with the calls runs only in the app.
- `tests/assistant_edits_regression.py`: every edit tool on preset 68, bad
  calls, one undo step per request, user edits in between, scope.
- `tests/assistant_state_regression.py`: preset 68's timeline through the real
  model: the song state's size and content, bars 5-8, one track, lookups.
  Skipped when the preset is not in the app's data folder.
- `tests/assistant_markov_state_regression.py`: GENERATIVE_MUSIC
  207--BOHREN_MARKOV: its Markov regions and lane options in the state, the
  set_harmony guard, a chance group written and shown, one undo. Skipped
  when the preset is not there.
- `ofxOceanodeSuperCollider/tools/assistant/mixer_state_test.py`: preset 68's
  Mixer Pro as text.
- `ofxOceanodeSuperCollider/tools/assistant/live_run.py`: a manual run of one
  real conversation without the app (calls the API; a few tens of cents).

## Size of the state (phase-1 gate: a whole song in about 5k tokens)

Measured on preset 68 (2026-12-21) with the API's token counter: the first
message of a conversation (context, the whole song's state and the mixer,
6979 characters) is **3947 tokens**; the system prompt (instructions, 12
knowledge files, taste profile) is 6918 tokens, cached. Building the state
takes about 2 ms (unoptimized test build), so it is made on demand, not kept up to date
while playing. The tests hold the timeline part under 6500 characters and the
mixer under 2500 (about 1.77 characters a token).

A live run (tools/assistant/live_run.py, two questions) cost $0.10 for "what is
playing in bars 5-8?" (medium, one tool call) and $0.23 for "why is the low end
muddy, and three ways to make the snare clearer" (high, 11 tool calls); the
second read 141k tokens from the cache.
