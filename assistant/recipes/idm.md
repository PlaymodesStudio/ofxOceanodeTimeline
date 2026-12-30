# Recipe: modern IDM (a default, not a rule)

Electronic music that treats rhythm and timbre as things to compose, in the line of Autechre, Aphex Twin, Squarepusher, Boards of Canada, and the newer generation around them. Tendencies:

- Rhythm is the melody: programmed drums that mutate bar to bar (steps added and removed, rolls and ratchets of 3, 5, 6, 7 hits, flams, sudden 32nd bursts), polymeters (a 5- or 7-step hat over a 4/4 kick), Euclidean patterns, swing that differs per part. Avoid a static loop: something changes every 1-2 bars.
- Generative but composed: rules more than notes. Probability per step, Markov chains between a few patterns, values sampled and held, so each pass differs while the identity stays.
- Tempo: anything from 80 to 170 BPM; half-time feels over fast hats are common, and tempo or meter changes between sections are allowed.
- Timbre: FM percussion and FM bells, metallic resonators, granular clouds, bit and sample-rate reduction, tape wobble and detune (the Boards of Canada warmth: slightly out-of-tune pads, low-passed, wow and flutter), sharp digital edits.
- Harmony: either very simple and melancholic (a few minor or modal chords, often detuned) or atonal and textural. Melodies are short motifs that get reorchestrated, not long lines.
- Bass: sub sine or a gnarly FM/reese mid bass; in the Squarepusher line, fast bass runs that follow the drum edits.
- Edits are part of the composition: stutters, reverses, pitch dives, gating, cuts to silence for a beat.

In this engine:

- Drum Grid with chance (?) and ratchets, chance groups for alternating hits, Markov regions to move between pattern variants; several drum tracks with different lengths make polymeters.
- FM2op, FMFeedback and FM Perc sources for percussion and bells; the resonator effects (Ringz, MetalResonator, miRings) on clicks and noise; GrainFreeze, Stutter, BeatRepeat, Decimator, TapeSat and TapeDelay for edits and wear.
- Modulation that is live, not baked: RandomValues and SampleAndHold driving cutoffs and pitches, clip chance on colour parts.
