# Recipe: minimal glitch / microsound (Alva Noto, Ryoji Ikeda, the Raster-Noton line; a default, not a rule)

The music is made of the smallest digital events, placed with total precision. Tendencies:

- Material: sine tones, single-sample clicks, test tones, short white-noise bursts, digital errors and dropouts, fax/modem and data-like textures. Few sound sources, each very clean. No acoustic "instruments" unless as a contrast (Alva Noto with Sakamoto's piano: clicks and hum around sparse, held piano notes).
- Grid: a strict, audible grid (often 120-ish BPM, but the pulse matters more than the tempo). 16ths and 32nds with hits that are a few milliseconds long; rhythm comes from which steps are on, from exact durations (a 10 ms click and a 40 ms one are different instruments) and from repetition with one change.
- Frequency extremes: sub sines (30-60 Hz) against very high tones and clicks (8-16 kHz), little in the mids. Ikeda pushes to the edges of hearing; Alva Noto keeps a warmer sine bass under glitch rhythms.
- Stereo as composition: hard left/right alternation, one click per side, a tone in one ear and its near-unison in the other (beating), mono collapses as events.
- Dry and close: almost no reverb. Space comes from silence and from sudden cuts to nothing. Mutes are arrangement.
- Dynamics: loud, flat, limited; then total silence. Ikeda's "datamatics" style: dense barcode bursts (very fast on/off gating of noise or sines) that switch abruptly.
- Form: blocks of 8-32 bars that switch by hard cut, each a variation of a pattern (a step added, a pitch moved, a duration changed); tracks build by addition and subtraction, not by melodies or chords.
- Pitch: single sustained tones, octaves, fifths, microtonal beating pairs (a sine at 440 and 441 Hz). Harmony is rare; when there is one, a slow drone or a piano chord under the grid.

In this engine:

- Sources: IkedaBass (a phase-modulated sine pair; Harm sets the upper partial: 2 and 4 clean, odd values gnarly), simple sine sources for tones, Click and Pulsar / PulseTrain for impulses, noise sources gated very short, InterferenceRhythm for beating sine fields, Decimator for digital grit (sparingly).
- Durations: give hits note lengths of 1/32 beat or less and short envelopes (attack ~0, release 5-30 ms). Ratchets and Markov or chance steps keep a pattern alive without losing the grid.
- Rhythm by gating: a Mute track with many very short gaps (1/16-1/32 beat) is a barcode stutter; BeatRepeat and Stutter on the master give digital repeats.
- Pan per track hard left/right, or alternate pan per hit; keep the sub strip mono.
