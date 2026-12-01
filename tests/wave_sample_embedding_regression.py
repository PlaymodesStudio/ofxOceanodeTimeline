#!/usr/bin/env python3
"""Wave clips: a preset save copies their audio into the preset's samples folder, and a load finds it there."""
import timeline_regression as fixture

CASES = r'''
#include "Managers/ofxOceanodeContainer.h"
#include "Timeline/ofxOceanodeTimeline.h"
#include "Timeline/ofxOceanodeTimelineSampleEmbedding.h"
#include <cassert>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
void ofxOceanodeAbstractParameter::removeAllConnections() {
    assert(!hasInConnection() && !hasOutConnections() && !isScoped());
}
namespace fs = std::filesystem;
void writeWav(const fs::path& path, int16_t level) {
    std::vector<int16_t> samples(4800, level);
    std::ofstream out(path, std::ios::binary);
    auto u32 = [&](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    auto u16 = [&](uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };
    const uint32_t bytes = static_cast<uint32_t>(samples.size() * 2);
    out.write("RIFF", 4); u32(36 + bytes); out.write("WAVE", 4);
    out.write("fmt ", 4); u32(16); u16(1); u16(1); u32(48000); u32(96000); u16(2); u16(16);
    out.write("data", 4); u32(bytes);
    out.write(reinterpret_cast<const char*>(samples.data()), bytes);
}
std::vector<fs::path> filesIn(const fs::path& folder) {
    std::vector<fs::path> files;
    if(fs::exists(folder)) for(const auto& entry : fs::directory_iterator(folder)) files.push_back(entry.path());
    return files;
}
int main() {
    ofSeedRandom();
    const auto work = fs::weakly_canonical(fs::temp_directory_path()) / "oceanode-wave-embedding";
    fs::remove_all(work);
    const auto data = work / "data", library = work / "library";
    fs::create_directories(data / "Presets/Bank");
    fs::create_directories(library);
    ofSetDataPathRoot(data.string() + "/");
    writeWav(library / "kick.wav", 12000);
    writeWav(library / "snare.wav", -9000);

    ofxOceanodeContainer project;
    TestTimeline timeline(&project);
    const auto track = timeline.createTrack("Audio");
    timeline.getTrack(track)->isWaveTrack = true;
    auto add = [&](const std::string& file, double beat) {
        const auto id = timeline.createClip(track, "Clip", beat, 1);
        timeline.getClip(track, id)->waveFilePath = (library / file).string();
        assert(timeline.reloadWaveform(track, id));
        return id;
    };
    const auto kick = add("kick.wav", 0), kickAgain = add("kick.wav", 1), snare = add("snare.wav", 2);
    auto savedPath = [&](const std::string& preset, int clip) {
        return ofLoadJson(preset + "/timeline.json")["timelines"][0]["tracks"][0]["clips"][clip]["waveFilePath"].get<std::string>();
    };

    // A save copies each distinct file once, named by its content, and the
    // file names those copies; the running clips keep their files.
    const std::string a = "Presets/Bank/A";
    assert(timeline.savePreset(a));
    assert(filesIn(data / a / "samples").size() == 2);
    const auto kickSaved = savedPath(a, 0), snareSaved = savedPath(a, 2);
    assert(kickSaved.rfind("Presets/Bank/A/samples/", 0) == 0 && fs::path(kickSaved).extension() == ".wav");
    assert(fs::path(kickSaved).stem().string().size() == 16 && savedPath(a, 1) == kickSaved && snareSaved != kickSaved);
    assert(fs::file_size(data / kickSaved) == fs::file_size(library / "kick.wav"));
    assert(timeline.getClip(track, kick)->waveFilePath == (library / "kick.wav").string());
    // Saved again: nothing more is copied.
    assert(timeline.savePreset(a) && filesIn(data / a / "samples").size() == 2 && savedPath(a, 0) == kickSaved);

    // The folder under another name, and the originals gone: it still plays.
    fs::rename(data / a, data / "Presets/Bank/B");
    fs::remove_all(library);
    const std::string b = "Presets/Bank/B";
    TestTimeline loaded(&project);
    assert(loaded.loadPreset(b));
    const auto refs = loaded.timelinesOfCanvas("");
    assert(!refs.empty());
    loaded.setEditTarget(refs.front());
    const auto* clip = loaded.getClip(track, kick);
    assert(clip != nullptr && clip->waveFileDurationMs > 0.0 && clip->waveNumChannels == 1);
    assert(fs::equivalent(clip->waveFilePath, data / b / "samples" / fs::path(kickSaved).filename()));
    assert(loaded.getClip(track, snare)->waveFileDurationMs > 0.0);

    // Saved where it is: its samples are their own copies. Saved as another
    // preset: they go along.
    assert(loaded.savePreset(b) && filesIn(data / b / "samples").size() == 2);
    assert(savedPath(b, 0) == "Presets/Bank/B/samples/" + fs::path(kickSaved).filename().string());
    const std::string c = "Presets/Bank/C";
    assert(loaded.savePreset(c) && filesIn(data / c / "samples").size() == 2);
    assert(savedPath(c, 2) == "Presets/Bank/C/samples/" + fs::path(snareSaved).filename().string());

    // A save outside the data folder (copy, undo: a temporary one) and into
    // clipboardPreset embeds nothing.
    const auto temporary = work / "temporary";
    fs::create_directories(temporary);
    assert(loaded.savePreset(temporary.string()) && !fs::exists(temporary / "samples"));
    assert(ofLoadJson((temporary / "timeline.json").string())["timelines"][0]["tracks"][0]["clips"][0]["waveFilePath"]
           == loaded.getClip(track, kick)->waveFilePath);
    assert(loaded.savePreset("clipboardPreset") && !fs::exists(data / "clipboardPreset/samples"));

    // The preset it was loaded from is deleted: the clips still name its
    // files, and a save keeps the copies this preset already holds.
    fs::remove_all(data / b);
    assert(loaded.savePreset(c) && savedPath(c, 0) == "Presets/Bank/C/samples/" + fs::path(kickSaved).filename().string());
    {
        TestTimeline again(&project);
        assert(again.loadPreset(c));
        again.setEditTarget(again.timelinesOfCanvas("").front());
        assert(again.getClip(track, kick)->waveFileDurationMs > 0.0 && again.getClip(track, snare)->waveFileDurationMs > 0.0);
    }

    // A macro inside the open preset shares the preset's samples; a global
    // macro, or a folder outside the open preset, keeps its own.
    namespace Samples = ofxOceanodeTimelineSamples;
    fs::create_directories(data / c / "Macro_1");
    fs::create_directories(data / "Macros/Global");
    assert(fs::equivalent(Samples::saveRoot("Presets/Bank/C/Macro_1", "./Presets/Bank/C"), data / c));
    assert(fs::equivalent(Samples::saveRoot("./Presets/Bank/C/Macro_1", "Presets/Bank/C"), data / c));
    assert(fs::equivalent(Samples::saveRoot("Macros/Global", "./Presets/Bank/C"), data / "Macros/Global"));
    assert(fs::equivalent(Samples::saveRoot("Macros/Global"), data / "Macros/Global"));
    assert(Samples::saveRoot((work / "temporary").string(), "./Presets/Bank/C").empty());
    // Read from the macro's folder, under whatever name the preset has now
    // (saved relative, or absolute on a machine where that place is gone).
    const auto name = fs::path(kickSaved).filename().string();
    for(const std::string stored : {"Presets/Bank/Old/samples/" + name, "/other/machine/data/Presets/Bank/Old/samples/" + name}) {
        ofJson macro = {{"timelines", {{{"tracks", {{{"clips", {{{"waveFilePath", stored}}}}}}}}}}};
        Samples::rebaseWavePaths(macro, "Presets/Bank/C/Macro_1");
        const auto found = macro["timelines"][0]["tracks"][0]["clips"][0]["waveFilePath"].get<std::string>();
        assert(fs::equivalent(found, data / c / "samples" / name));
    }
    {
        ofJson macro = {{"timelines", {{{"tracks", {{{"clips", {{{"waveFilePath", "Presets/Bank/C/samples/" + name}}}}}}}}}}};
        ofJson embedded = macro;
        Samples::embedWavePaths(embedded["timelines"], Samples::saveRoot("Macros/Global"));
        assert(embedded["timelines"][0]["tracks"][0]["clips"][0]["waveFilePath"] == "Macros/Global/samples/" + name);
        assert(fs::exists(data / "Macros/Global/samples" / name));
    }

    // A clip whose file is gone keeps its path, and the save goes through.
    loaded.getClip(track, kickAgain)->waveFilePath = "/nowhere/lost.wav";
    assert(loaded.savePreset(c) && savedPath(c, 1) == "/nowhere/lost.wav" && filesIn(data / c / "samples").size() == 2);

    fs::remove_all(work);
    std::cout << "wave sample embedding ok\n";
}
'''

if __name__ == "__main__":
    fixture.main(cases=CASES)
