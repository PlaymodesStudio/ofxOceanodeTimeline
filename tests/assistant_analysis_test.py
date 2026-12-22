#!/usr/bin/env python3
"""The composition assistant's audio analysis (src/Assistant/ofxOceanodeTimelineAssistantAnalysis.h).

Compiles the header alone (standard library only; a few seconds) and measures
files synthesized here, whose answers are known:

- A 1 kHz sine at -20 dBFS on both sides: -20 LUFS, peak -20 dBFS, centred,
  all its energy in the mid band.
- A sine on F#1 (46.25 Hz) on the left only: the low partial named F#1, the
  sub band, one-sided.
- The same signal inverted on the right: correlation -1.
- Clicks at 132 BPM: on the 8ths, swung off-16ths (0.28 of a 16th late), one
  hit on an 8th 25 ms late: counted as on the grid, swung, and listed.
- The same clicks 10 ms late on every beat: a steady lateness is reported.
- Stems compared: who owns the low end.
"""
import math
import os
import random
import struct
import subprocess
import sys
import tempfile
import wave
from pathlib import Path

ADDON = Path(__file__).resolve().parents[1]
RATE = 48000
BPM = 132.0

CASES = r'''
#include "ofxOceanodeTimelineAssistantAnalysis.h"
#include <iostream>
using namespace ofxOceanodeTimelineAssistant::analysis;
int main(int argc, char** argv) {
    Grid grid; grid.bpm = 132.0; grid.beatsPerBar = 4.0; grid.startBeat = 16.0;
    std::vector<Report> stems;
    for(int i = 1; i < argc; ++i) {
        Audio audio; std::string error;
        if(!readWav(argv[i], audio, error)) { std::cerr << "FAIL: " << error << "\n"; return 1; }
        std::string name = argv[i];
        name = name.substr(name.find_last_of('/') + 1);
        const auto report = measure(audio, name, grid);
        std::cout << summary(report) << barsText(report, grid) << onsetsText(report, grid);
        stems.push_back(report);
    }
    std::cout << compare(stems);
    return 0;
}
'''


def write(path, left, right=None):
    with wave.open(str(path), 'wb') as out:
        out.setnchannels(1 if right is None else 2)
        out.setsampwidth(2)
        out.setframerate(RATE)
        frames = bytearray()
        for i, value in enumerate(left):
            frames += struct.pack('<h', max(-32767, min(32767, int(round(value * 32767)))))
            if right is not None:
                frames += struct.pack('<h', max(-32767, min(32767, int(round(right[i] * 32767)))))
        out.writeframes(bytes(frames))


def sine(hz, level_db, seconds):
    gain = 10 ** (level_db / 20)
    return [gain * math.sin(2 * math.pi * hz * i / RATE) for i in range(int(seconds * RATE))]


def clicks(beats, seconds, late_ms=0.0):
    random.seed(7)
    out = [0.0] * int(seconds * RATE)
    for beat in beats:
        start = int((beat * 60.0 / BPM + late_ms / 1000.0) * RATE)
        for i in range(int(0.03 * RATE)):
            if start + i < len(out):
                out[start + i] += 0.6 * (random.random() * 2 - 1) * math.exp(-i / (0.006 * RATE))
    return out


def main():
    seconds = 8 * 60.0 / BPM   # two bars
    with tempfile.TemporaryDirectory() as folder:
        folder = Path(folder)
        tone = sine(1000.0, -20.0, 4.0)
        write(folder / 'tone.wav', tone, tone)
        sub = sine(46.249, -12.0, 4.0)
        write(folder / 'sub.wav', sub, [0.0] * len(sub))
        write(folder / 'phase.wav', tone, [-v for v in tone])
        on = [b for b in range(8)] + [b + 0.5 for b in range(8) if b != 2]   # (the hit on 2.5 is the stray, below)
        swung = [b + 0.25 + 0.28 * 0.25 for b in range(8)]
        drums = clicks(on + swung, seconds)
        late = clicks([2.5], seconds, late_ms=25.0)
        drums = [a + b for a, b in zip(drums, late)]
        write(folder / 'drums.wav', drums, drums)
        lagging = clicks([b for b in range(8)], seconds, late_ms=10.0)
        write(folder / 'lagging.wav', lagging, lagging)
        (folder / 'main.cpp').write_text(CASES)
        exe = folder / 'analysis'
        subprocess.run([os.environ.get('CXX', 'clang++'), '-std=c++17', '-O1', '-w', '-I' + str(ADDON / 'src/Assistant'),
                        str(folder / 'main.cpp'), '-o', str(exe)], check=True)
        names = ['tone.wav', 'sub.wav', 'phase.wav', 'drums.wav', 'lagging.wav']
        text = subprocess.run([str(exe)] + [str(folder / n) for n in names], check=True, capture_output=True, text=True).stdout
    print(text)
    blocks = {}
    current = None
    for line in text.splitlines():
        head = line.split(':')[0]
        if head in names:
            current = head
        if line.startswith('STEMS COMPARED'):
            current = 'compare'
        blocks.setdefault(current, []).append(line)
    block = {k: '\n'.join(v) for k, v in blocks.items()}
    failures = 0

    def check(condition, message):
        nonlocal failures
        if not condition:
            print('FAIL:', message, file=sys.stderr)
            failures += 1

    import re
    lufs = float(re.search(r'loudness (-?[\d.]+) LUFS', block['tone.wav']).group(1))
    check(abs(lufs + 20.0) < 0.3, f'1 kHz at -20 dBFS on both sides is -20 LUFS, got {lufs}')
    check('peak -20.0 dBFS' in block['tone.wav'] and 'centred' in block['tone.wav'] and 'correlation 1.00' in block['tone.wav'], 'tone: peak, centred, correlated')
    check('mid 400-2k 0.0 dB' in block['tone.wav'], 'tone: all its energy in the mid band')
    check('(F#1' in block['sub.wav'] and 'one-sided' in block['sub.wav'] and 'left only' in block['sub.wav'], 'sub: F#1, one-sided on the left')
    check('sub <60 0.0 dB' in block['sub.wav'] or 'sub <60 -0.' in block['sub.wav'], 'sub: its energy in the sub band')
    check('correlation -1.00' in block['phase.wav'] and 'out of phase' in block['phase.wav'], 'inverted sides: out of phase')
    drums = block['drums.wav']
    found = re.search(r'onsets: (\d+) found; (\d+) on a 16th \(within 12 ms\), (\d+) swung \(late on the off 16ths by ([\d.]+) of a 16th', drums)
    check(found is not None, 'drums: onsets counted: ' + drums)
    if found:
        total, on_grid, swung_count, amount = int(found.group(1)), int(found.group(2)), int(found.group(3)), float(found.group(4))
        check(total == 24 and on_grid == 15 and swung_count == 8, f'drums: 15 on the grid, 8 swung, 1 stray of 24: {total} {on_grid} {swung_count}')
        check(abs(amount - 0.28) < 0.04, f'drums: the swing measured is 0.28, got {amount}')
    check('1 off the grid: beat 18.5' in drums and re.search(r'\(\+2[4-6] ms from the 16th\)', drums) is not None, 'drums: the stray hit is listed with its lateness')
    check('hits on the beat sit on it' in drums, 'drums: the beats are on time')
    check('bar 5' in drums and 'bar 6' in drums and 'bar 7' not in drums, 'drums: two bars, numbered from the range')
    lag = re.search(r'hits on the beat sit ([\d.]+) ms late', block['lagging.wav'])
    check(lag is not None and abs(float(lag.group(1)) - 10.0) < 3.0 and 'adds latency' in block['lagging.wav'], 'a steady 10 ms lateness is reported: ' + block['lagging.wav'])
    check('sub <60: sub.wav;' in block['compare'], 'stems: the sub owns the sub band')
    if failures:
        print(f'{failures} failure(s)', file=sys.stderr)
        return 1
    print('Assistant analysis passed: loudness, spectrum, low pitch, stereo, bars, onsets (grid, swing, strays, latency), stems.')
    return 0


if __name__ == '__main__':
    sys.exit(main())
