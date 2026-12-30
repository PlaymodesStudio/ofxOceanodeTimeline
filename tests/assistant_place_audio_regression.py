#!/usr/bin/env python3
"""The composition assistant's place_audio tool (src/Assistant/ofxOceanodeTimelineAssistantGraph.h):
a sound file as a clip of a Wave track.

Real timeline model and a WAV file written by the test (1 s, 44.1 kHz mono),
no audio engine (so no mixer strip is asked for):

- A new Wave track with the file once at its own length (1 s at the song's tempo).
- On a track there is: fitted into 4 beats (pitch kept) and looped
  over 16; cut short (length below one pass).
- The request's undo removes what it placed.
- An AIFF converted to WAV first (cached), then placed.
- Refused, nothing changed: not a Wave track, a missing file, a negative beat, a new track under a selection.

The strip a new track gets from the audio addon (requestWaveChannel) is only
made in the app.
"""
import attachment_regression as native

native.fixture.CASES = r'''
#include "ofxOceanodeTimeline.h"
#include "Assistant/ofxOceanodeTimelineAssistantGraph.h"
#include <cmath>
#include <fstream>
#include <unistd.h>

static int failures = 0;
static void check(bool condition, const std::string& message) {
    if(!condition) { std::cerr << "FAIL: " << message << "\n"; ++failures; }
}
static bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }
namespace assistant = ofxOceanodeTimelineAssistant;
using Json = nlohmann::json;

static void writeWav(const std::string& path, int frames) {
    std::ofstream f(path, std::ios::binary);
    auto u32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    auto u16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    f.write("RIFF", 4); u32(36 + frames * 2); f.write("WAVE", 4);
    f.write("fmt ", 4); u32(16); u16(1); u16(1); u32(44100); u32(88200); u16(2); u16(16);
    f.write("data", 4); u32(frames * 2);
    for(int i = 0; i < frames; ++i) u16(static_cast<uint16_t>(static_cast<int16_t>(8000 * std::sin(i * 0.0627))));
}

int main(int, char**) {
    ofDisableDataPath(); ofSeedRandom();
    auto window = std::make_shared<ofAppNoWindow>(); ofGetMainLoop()->setCurrentWindow(window);
    auto registry = std::make_shared<ofxOceanodeNodeRegistry>();
    auto types = std::make_shared<ofxOceanodeTypesRegistry>();
    auto owner = std::make_shared<ofxOceanodeContainer>(registry, types); owner->setCanvasID("Canvas");
    auto& model = ofxOceanodeTimeline::attach(*owner);
    model.setSchedulingEnabled(false);
    const auto ref = model.addTimeline("", "Timeline 1");
    auto* sequence = model.findTimeline(ref);
    const double pass = owner->getTransportState().bpm / 60.0;   // 1 s in beats

    char folder[] = "/tmp/place_audio_XXXXXX";
    const std::string dir = mkdtemp(folder);
    const std::string wav = dir + "/rain_on_tin.wav", aif = dir + "/loop.aif";
    writeWav(wav, 44100);
    // An AIFF of the same sound, made by afconvert (as a user's library holds them).
    check(std::system(("/usr/bin/afconvert -f AIFF -d BEI16 '" + wav + "' '" + aif + "'").c_str()) == 0, "Test AIFF made");

    assistant::LiveContext context;
    context.manager = &model; context.root = owner.get(); context.ref = ref;
    assistant::EditSession edits;
    assistant::SoundSession sound;
    edits.beginRequest(&model, sequence, {});
    assistant::Poll pending;
    const assistant::Defer defer = [&](assistant::Poll poll) { pending = std::move(poll); };
    auto run = [&](const Json& input, bool expectError = false) {
        bool isError = false;
        auto text = assistant::runGraphTool("place_audio", input, context, edits, sound, defer, isError);
        while(pending) if(pending(text, isError)) pending = nullptr;
        if(isError != expectError) { std::cerr << "FAIL: place_audio" << (expectError ? " should have been refused: " : " was refused: ") << text << "\n"; ++failures; }
        std::cout << "--- place_audio" << (isError ? " [refused]" : "") << "\n" << text << "\n";
        return text;
    };
    auto input = [&](const std::string& track, const std::string& file, double beat, double length = 0, double fit = 0, bool keep = false, double gain = 0) {
        return Json{{"track", track}, {"name", ""}, {"file", file}, {"beat", beat}, {"length_beats", length}, {"fit_beats", fit},
                    {"keep_pitch", keep}, {"gain_db", gain}};
    };
    auto waveTrack = [&]() -> ofxOceanodeTimelineTrack* {
        for(auto& t : sequence->tracks) if(t.isWaveTrack) return &t;
        return nullptr;
    };

    check(assistant::isGraphTool("place_audio"), "A graph tool");

    // ---- A new track, the file once.
    auto text = run(input("", wav, 8, 0, 0, false, -6));
    auto* track = waveTrack();
    check(track != nullptr && track->name == "rain_on_tin" && track->clips.size() == 1, "New Wave track named after the file");
    if(track != nullptr && !track->clips.empty()) {
        const auto& clip = track->clips.front();
        check(clip.waveFilePath == wav && std::abs(clip.startBeat - 8.0) < 1e-9, "Its file at beat 8");
        check(std::abs(clip.durationBeats - pass) < 1e-6 && std::abs(clip.contentDurationBeats - pass) < 1e-6 && !clip.repeatContent &&
              std::abs(clip.contentStretch - 1.0) < 1e-9, "One pass: 1 s at the song's tempo");
        check(std::abs(clip.waveGain - 0.501f) < 0.01f, "-6 dB gain");
    }
    check(has(text, "Made Wave track \"rain_on_tin\"") && has(text, "No audio engine"), "Says what it made");
    const std::string trackName = track != nullptr ? track->name : "";

    // ---- On the track there is: fitted and looped, then cut short.
    text = run(input(trackName, wav, 16, 16, 4, true));
    track = waveTrack();
    check(track != nullptr && track->clips.size() == 2, "A second clip on the same track");
    if(track != nullptr && track->clips.size() == 2) {
        const auto& clip = track->clips.back();
        check(std::abs(clip.durationBeats - 16.0) < 1e-6 && clip.repeatContent && std::abs(clip.contentStretch - 4.0 / pass) < 1e-6 && clip.waveTimestretch,
              "Fitted into 4 beats, pitch kept, looping over 16");
    }
    check(has(text, "fitted into 4 beats") && has(text, "pitch kept") && has(text, "looping"), "Says how it plays: " + text);
    text = run(input(trackName, wav, 40, pass / 2));
    check(has(text, "cut short"), "Shorter than a pass: cut short");

    // ---- An AIFF: converted to WAV (into the data folder's Samples/Converted), then placed.
    text = run(input(trackName, aif, 48));
    track = waveTrack();
    check(has(text, "converted to WAV") && track != nullptr && track->clips.size() == 4, "AIFF converted and placed: " + text);
    if(track != nullptr && track->clips.size() == 4) {
        const auto& clip = track->clips.back();
        check(ofxOceanodeTimelineAudioConvert::isWav(clip.waveFilePath) && clip.waveFilePath.find("/Converted/loop_") != std::string::npos &&
              std::abs(clip.durationBeats - pass) < 0.01, "The clip plays the converted WAV, as long as the file");
        const auto again = ofxOceanodeTimelineAudioConvert::start(aif);
        check(again->done && again->path == clip.waveFilePath, "Converted once: the second time is the cached copy");
        // (Only the copy and its folders, when the test made them empty.)
        std::filesystem::path made = clip.waveFilePath;
        std::filesystem::remove(made);
        std::error_code ec;
        for(auto folder = made.parent_path(); folder.filename() != "tests" && std::filesystem::is_empty(folder, ec); folder = folder.parent_path())
            if(!std::filesystem::remove(folder, ec)) break;
    }

    // ---- The request's undo.
    bool isError = false;
    text = assistant::runUndoLastChange({{"reason", "test"}}, context, edits, sound, isError);
    std::cout << "--- undo_last_change\n" << text << "\n";
    check(!isError && waveTrack() == nullptr, "Undo removes the Wave track and its clips");

    // ---- Refused, nothing changed.
    const auto before = model.sequenceToJson(*sequence).dump();
    model.createTrack(*sequence, "Keys");
    const auto withKeys = model.sequenceToJson(*sequence).dump();
    edits.baseline(model, *sequence);
    check(has(run(input("Keys", wav, 0), true), "not a Wave track"), "Not a Wave track");
    check(has(run(input("", dir + "/missing.wav", 0), true), "No file"), "Missing file");
    std::ofstream(dir + "/notes.txt") << "not audio";
    check(has(run(input("", dir + "/notes.txt", 0), true), "can convert"), "Not a sound file");
    check(has(run(input("", wav, -1), true), "counts from 0"), "Negative beat");
    assistant::EditScope scope;
    scope.trackIds = {"some_track"};
    edits.scope = scope;
    check(has(run(input("", wav, 0), true), "whole song"), "A new track under a selection");
    edits.scope = {};
    check(model.sequenceToJson(*sequence).dump() == withKeys, "Refusals changed nothing");
    (void)before;

    if(failures > 0) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << "Assistant place_audio passed: new and existing Wave tracks, fit, loop, cut, refusals, undo.\n";
    return 0;
}
'''

if __name__ == '__main__':
    sources = [str(p) for p in (native.ADDON / 'src').rglob('*.cpp')]
    sources += ['src/Managers/ofxOceanodeScheduling.cpp', 'src/Controls/ofxOceanodeBaseController.cpp']
    includes = [native.ADDON / 'src', *sorted({p.parent for p in (native.ADDON / 'src').rglob('*.h')})]
    native.fixture.main(extra_sources=sources, extra_includes=includes)
