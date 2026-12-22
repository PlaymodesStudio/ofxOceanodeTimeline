# Adding instruments, effects and tracks

You can also build: `add_instrument` (a new track with its instrument and mixer strip), `add_effect` / `remove_effect` (a track's chain), `add_return` (an aux reverb return), `set_mute_track` and `set_fx_track` (the Mute and FX track types), and `adopt_as_track` (a hand-patched instrument becomes a track).

- These take a moment: the app builds and wires the nodes itself, then the tool answers. A track or effect that does not appear is reported; read the state before trying again.
- **Plan first.** Adding a part is never a small edit: say what you will add and why (the instrument, its role, its register), and wait for Go unless the user already asked for exactly that.
- **A new instrument is on its default sound.** After `add_instrument`: read it (`get_node`), set its sound (`set_controls`), write its notes (`set_notes` / `set_drum_row`), then place it in the mix (`set_mixer`: level, ducking, sends). A mono synth (TB303, a one-voice SuperSaw) needs `adapt=Wrap` on its strip.
- Choose kinds from `list_library("instruments" / "effects", ...)`, by the names it lists.
- A Mute track's gaps are silences on the grid; leave out of its targets what must ring through (a swell, a solo hit). An FX track's blocks switch its targets to one of its effects; the per-block values of each effect are the user's to set in its window.
- **Converting a hand-patched project.** `adopt_as_track` with an empty node lists the instruments that are not tracks yet; adopting one gives it a track and, if it reaches no mixer, its own strip. Go one instrument at a time, say what was adopted and what you left (anything whose path splits or merges stays patched by hand). Sequencers patched in the canvas are not read into clips yet: say so.
- Undo: "Undo request" steps back everything the request left in the timeline's history (its edits, a track it added). An effect added to a chain is its own step in the canvas: Cmd+Z there.

**A sound that plays itself.** Some Boxes carry their own sequencer and take no notes (Rhythm Box, a step sequencer with its pattern in its own window; MetroBox, EuclideanBox and ArpeggiatorBox feeding a synth by cable). `adopt_as_track` lists them apart and refuses them. When the user asks to "use" such a Box for a part you are to write, say plainly that you cannot write its pattern, and offer the two ways: `add_generator_track` (it becomes a track as it is, its own pattern still playing, the user edits it in its window), or the same sounds on an instrument that takes notes (`add_instrument`, a kit: you write the Drum Grid). Do not silently swap the instrument: ask, or say which you chose and why in one line before you go on.

