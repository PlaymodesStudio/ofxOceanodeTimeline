#!/usr/bin/env python3
"""The composition assistant's patch survey (src/Assistant/ofxOceanodeTimelineAssistantSurvey.h).

Compiles the header alone (standard library and JSON; a few seconds) and reads
real hand-patched presets of OceanAudio from their folders, as the live tool
reads the running patch: what plays each sound source, through portals and
macro pins, with seeds and step patterns; where its audio goes; which mixers
there are; what is a track already.

- GENERATIVE_MUSIC/194--A_BOX_FULL_OF_BOXES: a Mixer Pro, sequencer Boxes on
  seed 1, no timeline.
- GENERATIVE_MUSIC/176--MELODIC_MUTATIONS: older mixers, a step sequencer's
  pattern, seeded and random generators inside macros.
- DEBUG/68--FUTURE_GARAGE_revfix: already converted (every source a track).

Skipped (exit 0, "SKIP") when the presets are not in the app's data folder.
"""
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ADDON = Path(__file__).resolve().parents[1]
OF = ADDON.parents[1]
PRESETS = Path(os.environ.get('OCEANODE_ASSISTANT_PRESETS', OF / 'apps/Playmodes/OceanAudio/bin/data/Presets'))
NAMES = ['GENERATIVE_MUSIC/194--A_BOX_FULL_OF_BOXES', 'GENERATIVE_MUSIC/176--MELODIC_MUTATIONS', 'DEBUG/68--FUTURE_GARAGE_revfix']

CASES = r'''
#include "ofxOceanodeTimelineAssistantSurvey.h"
#include <iostream>
int main(int argc, char** argv) {
    for(int i = 1; i < argc; ++i)
        std::cout << ofxOceanodeTimelineAssistant::survey::describe(ofxOceanodeTimelineAssistant::survey::fromPresetFolder(argv[i])) << "=====\n";
}
'''


def main():
    folders = [PRESETS / name for name in NAMES]
    if not all(folder.is_dir() for folder in folders):
        print(f'SKIP: the presets are not under {PRESETS} (set OCEANODE_ASSISTANT_PRESETS)')
        return 0
    with tempfile.TemporaryDirectory() as folder:
        folder = Path(folder)
        (folder / 'main.cpp').write_text(CASES)
        exe = folder / 'survey'
        subprocess.run([os.environ.get('CXX', 'clang++'), '-std=c++17', '-O1', '-w', '-I' + str(ADDON / 'src/Assistant'),
                        '-I' + str(OF / 'libs/json/include'), str(folder / 'main.cpp'), '-o', str(exe)], check=True)
        text = subprocess.run([str(exe)] + [str(f) for f in folders], check=True, capture_output=True, text=True).stdout
    boxes, mutations, garage = text.split('=====\n')[:3]
    print(boxes)
    failures = 0

    def check(condition, message):
        nonlocal failures
        if not condition:
            print('FAIL:', message, file=sys.stderr)
            failures += 1

    def source(block, name):
        lines = block.splitlines()
        for i, line in enumerate(lines):
            if line.startswith('- ' + name):
                out = [line]
                for following in lines[i + 1:]:
                    if not following.startswith('    '):
                        break
                    out.append(following)
                return '\n'.join(out)
        return ''

    # 194: a Mixer Pro, no tracks, sequencer Boxes with their seeds.
    check('the timeline has 0 tracks' in boxes and 'Mixers: SC_Mixer_Pro_1' in boxes and 'not a Mixer Pro' not in boxes, '194: one Mixer Pro, no timeline')
    guitar = source(boxes, 'SC_analogBox_2')
    check('[not a track]' in guitar and 'Gate <- SC_ArpeggiatorBox_1' in guitar and 'Seed 1' in guitar and 'input "GUITAR"' in guitar,
          '194: the arpeggiated AnalogBox: its player, seed and strip:\n' + guitar)
    kick = source(boxes, 'SC_SampleBox_1')
    check('Trig/Gate Audio <- SC_MetroBox_1' in kick and 'input "KICK"' in kick, '194: the kit is played by a MetroBox through an audio gate:\n' + kick)
    check('portal "root" <- SC_ChordBox_1' in boxes, '194: pitches traced through a portal to the ChordBox')
    zap = source(boxes, 'SC_KickDrum*_1 in Macro_1')
    check('SC_DJFilter*_1 -> SC_Echo*_1 -> SC_Mixer_Pro_1 input "ZAP"' in zap, '194: audio followed out of a macro, through its effects, to its strip:\n' + zap)
    listed = [line for line in boxes.splitlines() if line.startswith('- ')]
    check(len(listed) == 11 and not any(('EchoBox' in line or 'MetroBox' in line or 'Mixer' in line or 'ArpeggiatorBox' in line) for line in listed),
          '194: eleven sound sources; effects, sequencers and mixers are not among them')
    check('Global Pitch: Global_Pitch_1' in boxes, '194: its Global Pitch is pointed out')
    # 176: old mixers, a readable step pattern, seeded and random generators.
    check('not a Mixer Pro' in mutations and 'SC_PolyMixer*_1' in mutations and 'SC_PolyMixerTrack_1' in mutations, '176: its mixers are not Mixer Pros')
    sub = source(mutations, 'SC_SinOs*_1')
    check('Poly_Step_Sequencer_1' in sub and '[[1.0,0.0,0.0,1.0,0.0,0.0,0.0,0.0]]' in sub, '176: a step sequencer with its pattern:\n' + sub)
    lead = source(mutations, 'SC_SuperSaw*_1 in Macro_13')
    check('Melodic_Mutation_1 (MelSeed 3731, MutSeed 42' in lead, '176: the seeded melody generator inside a macro:\n' + lead)
    check('Jazz_Walk_1' in source(mutations, 'SC_SuperSaw*_1'), '176: the random walk')
    check('SC_PolyMixer*_1 input "In"' in lead, '176: its audio through four effects to the old mixer')
    # 68: converted.
    check('the timeline has 11 tracks' in garage and '[track "Bass"]' in garage and '[not a track]' not in garage.split('SOUND SOURCES')[1].split('sound source')[0].replace('SC_Filter4Pole', ''),
          '68: every sound source is a track')
    check('Gate <- Timeline_Piano_Roll_1' in garage, '68: a Piano Roll node feeds the Bass')
    for block, name in ((boxes, '194'), (mutations, '176'), (garage, '68')):
        check(len(block) < 9000, f'{name}: the survey stays compact ({len(block)} characters)')
    if failures:
        print(f'{failures} failure(s)', file=sys.stderr)
        return 1
    print(f'Assistant survey passed: 194 ({len(boxes)} chars), 176 ({len(mutations)}), 68 ({len(garage)}).')
    return 0


if __name__ == '__main__':
    sys.exit(main())
