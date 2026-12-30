# Recipe: UK garage, dubstep and their dark, broken descendants (a default, not a rule)

The user's references: Burial, Volor Flex, Jafu, Djrum, Kercha. Read future_garage.md too (the user's own song in this family). Tendencies:

- Tempo: 130-140 BPM. Garage and 2-step around 130-134; dubstep 138-142 with a half-time feel (snare on beat 3 of the bar). Djrum-style tracks also switch to jungle/breakbeat energy (170 feel, or double-time breaks over the same 140 pulse).
- Drums: shuffled, swung 2-step (kick on 1 and on an off-beat 16th before or after 3, never four-on-the-floor), snare and clap on 2 and 4, many quiet ghost hits. Burial's drums are deliberately loose: hits a little off the grid, sounds taken from games and films, rimshots and woodblock-like clicks, one-shots with crackle. Breakbeats chopped and re-sequenced for the broken styles.
- Sub: a clean sine sub that carries the harmony (root notes, slides between them), mono, long notes or syncopated stabs; one part owns the lowest octave. Classic dubstep: a sub wobble (a low-pass or amplitude moved at 1/4, 1/8 or triplet rates) rather than a distorted mid bass.
- Atmosphere is the genre: vinyl crackle and hiss, rain and city field recordings, distant sirens, reverbs that never fully stop, pads low-passed as if heard through a wall. Burial: a constant noise bed under everything.
- Vocals: chopped, pitch-shifted (up or down, often gender-ambiguous) R&B phrases in fragments; sung syllables used as an instrument, swimming in reverb.
- Harmony: minor and modal, sustained pads or detuned organ-like chords, few changes; or almost none, with the sub and the vocal implying it.
- Melancholy over energy: sparse arrangements, long intros and outros, sections that drop to atmosphere alone, sudden stops before the drums return.
- Djrum's line adds acoustic material (piano, strings, harp, jazz samples) cut against the beats, dynamic shifts from near silence to full breaks, and long-form development across a track.

In this engine:

- Drums from samples (the user prefers them), swing ~0.25-0.3 on 16ths; a little timing chance and velocity variation. Freesound for crackle, rain and city ambience (search_sounds), the user's Splice library for vocal chops and breaks.
- Sub: a sine on its own strip, mono_below, sidechained by the kick (duck_by) only a little; slides via glide notes.
- Space: a long reverb return (GreyholeReverb or a Valhalla VST) and a dub delay (OHMBOYZ macro) on stabs and vocals; TapeSat and a low-pass on pads.
- For the half-time dubstep wobble, cable an LFO synced to the tempo into the sub's or bass's cutoff; see NeuroBass.md for heavier mid basses.
