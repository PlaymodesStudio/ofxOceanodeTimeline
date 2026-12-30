#!/usr/bin/env python3
"""Per-frame cost of the timeline window on a large session, built optimized
(-O2, no sanitizers), with the production controller and headless ImGui. Not
part of the regression suite: it prints timings. The engine's own cost is
perf_benchmark.py.

    python3 tests/perf_draw_benchmark.py

48 tracks in 6 folders, 16 clips each (a piano roll of 32 notes and a curve),
two markers tracks' worth of markers on the ruler; a 1280 x 1000 window, so
about a quarter of the rows are on screen.

Environment:
    OCEANODE_TEST_BUILD_DIR  keep the build there; a later run compiles only
                             what changed in this addon's sources.
    OCEANODE_PERF_SAMPLE     a file: the run lasts longer and macOS `sample`
                             writes its call tree there.
"""
import attachment_regression as native
from pathlib import Path
import os
import subprocess
import sys
import threading

native.fixture.CASES = r'''
#include "ofxOceanodeTimeline.h"
#define private public
#include "Controls/ofxOceanodeTimelineController.h"
#undef private
#include "imgui_internal.h"
#include <chrono>
#include <cstdlib>
#include <random>
class BenchSynth : public ofxOceanodeNodeModel {
public:
    BenchSynth() : ofxOceanodeNodeModel("Synth") {}
    ofParameter<float> pitch, gate, cutoff;
    void setup() override {
        addParameter(pitch.set("Pitch", 60, 0, 127));
        addParameter(gate.set("Gate", 0, 0, 1));
        addParameter(cutoff.set("Cutoff", 0.5, 0, 1));
    }
};
static double microseconds(std::chrono::steady_clock::duration d) {
    return std::chrono::duration<double, std::micro>(d).count();
}
static void report(const char* name, std::vector<double> samples) {
    std::sort(samples.begin(), samples.end());
    double sum = 0; for(double s : samples) sum += s;
    std::printf("%-44s mean %8.1f us   median %8.1f us   p95 %8.1f us\n", name, sum / samples.size(),
                samples[samples.size() / 2], samples[samples.size() * 95 / 100]);
    std::fflush(stdout);
}
int main() {
    ofDisableDataPath(); ofSeedRandom();
    const bool sampling = std::getenv("OCEANODE_PERF_SAMPLE") != nullptr;
    const int frames = sampling ? 5000 : 200;
    std::mt19937 rng(1234);
    auto uniform = [&](double lo, double hi) { return std::uniform_real_distribution<double>(lo, hi)(rng); };
    auto window = std::make_shared<ofAppNoWindow>(); ofGetMainLoop()->setCurrentWindow(window);
    auto registry = std::make_shared<ofxOceanodeNodeRegistry>();
    auto types = std::make_shared<ofxOceanodeTypesRegistry>();
    auto owner = std::make_shared<ofxOceanodeContainer>(registry, types);
    owner->setCanvasID("Canvas");
    auto& model = ofxOceanodeTimeline::attach(*owner);
    model.setEditTarget(model.addTimeline("", "Timeline 1"));

    const int kFolders = 6, kTracksPerFolder = 8, kClips = 16;
    std::string firstTrack, firstClip, firstLane;
    for(int f = 0; f < kFolders; ++f) {
        const auto folder = model.createFolder(model.editSequence(), "Group " + ofToString(f + 1));
        for(int t = 0; t < kTracksPerFolder; ++t) {
            auto& node = owner->createNode(std::make_unique<BenchSynth>(), f * kTracksPerFolder + t + 1);
            const auto track = model.createTrack("Synth " + ofToString(f * kTracksPerFolder + t + 1));
            model.moveTrack(model.editSequence(), track, folder, t);
            auto bind = [&](const char* name) {
                return model.addBinding(track, static_cast<ofxOceanodeAbstractParameter&>(node.getParameters().get(name)));
            };
            const auto pitch = bind("Pitch"), gate = bind("Gate"), cutoff = bind("Cutoff");
            for(int c = 0; c < kClips; ++c) {
                const auto clip = model.createClip(track, "Phrase " + ofToString(c + 1), c * 8.0, 8.0);
                const auto piano = model.createLane(track, clip, "Melody", ofxOceanodeTimelineLaneType::PianoRoll);
                model.addBindingToLane(track, clip, piano, pitch); model.addBindingToLane(track, clip, piano, gate);
                auto& notes = model.getLane(track, clip, piano)->pianoNotes;
                for(int i = 0; i < 32; ++i)
                    notes.push_back({std::floor(uniform(0, 7.5) * 4) / 4, 0.25 * (1 + int(uniform(0, 4))), int(uniform(48, 72)),
                                     float(uniform(0.3, 1.0)), 1.0f});
                const auto curve = model.createLane(track, clip, "Filter", ofxOceanodeTimelineLaneType::Curve);
                model.addBindingToLane(track, clip, curve, cutoff);
                if(firstTrack.empty()) { firstTrack = track; firstClip = clip; firstLane = piano; }
            }
        }
    }
    for(int m = 0; m < 16; ++m) model.addMarker(m * 8.0);

    ImGui::CreateContext(); auto& io = ImGui::GetIO();
    io.IniFilename = nullptr; io.DisplaySize = ImVec2(1280, 1000); io.DeltaTime = 1.f / 60;
    unsigned char* atlas; int aw, ah; io.Fonts->GetTexDataAsRGBA32(&atlas, &aw, &ah);
    ofxOceanodeTimelineController ui(owner);
    auto frame = [&](ImVec2 mouse = ImVec2(-100, -100)) {
        io.AddMousePosEvent(mouse.x, mouse.y);
        ImGui::NewFrame();
        ui.drawBeforeWindows();
        ImGui::SetNextWindowPos(ImVec2(0, 0)); ImGui::SetNextWindowSize(ImVec2(1280, 980));
        ImGui::Begin("Timeline", nullptr, ImGuiWindowFlags_NoDecoration);
        ui.draw(); ImGui::End(); ImGui::Render();
    };
    auto measure = [&](const char* name, bool update, ImVec2 mouse = ImVec2(-100, -100)) {
        frame(mouse); frame(mouse);
        std::vector<double> draws, updates;
        for(int i = 0; i < frames; ++i) {
            if(update) {
                const auto start = std::chrono::steady_clock::now();
                model.update();
                updates.push_back(microseconds(std::chrono::steady_clock::now() - start));
            }
            const auto start = std::chrono::steady_clock::now();
            frame(mouse);
            draws.push_back(microseconds(std::chrono::steady_clock::now() - start));
        }
        report(name, draws);
        if(update) report("    its update()", updates);
    };
    std::printf("%d tracks, %d clips, %zu rows on screen of %zu\n", kFolders * kTracksPerFolder, kFolders * kTracksPerFolder * kClips,
                ui.trackHeaderRows.size(), model.editSequence().tracks.size());
    measure("draw, stopped", false);
    measure("draw, stopped, mouse over a clip", false, ImVec2(600, 300));
    owner->getTransport()->seekToBeat(0); owner->getTransport()->play();
    model.update();
    measure("draw, playing", true);
    owner->getTransport()->stop();
    model.update();
    // One clip's editor open under its track (the piano roll and the curve).
    ui.editorState.editorTrackId = firstTrack; ui.editorState.editorClipId = firstClip; ui.editorState.editorLaneId = firstLane;
    ui.editorState.clipEditorOpen = true;
    ui.editorState.openTrackIds.insert(firstTrack);
    measure("draw, stopped, a clip editor open", false);
    ImGui::DestroyContext();
}
'''

if __name__ == '__main__':
    fixture = native.fixture
    addon_sources = [p for p in (native.ADDON / 'src').rglob('*') if p.suffix in ('.h', '.inl', '.cpp')]
    newest_header = max(p.stat().st_mtime for p in addon_sources if p.suffix != '.cpp')
    real_run = subprocess.run

    def optimized_run(command, **kwargs):
        command = [str(arg) for arg in command]
        if command and command[0].endswith('clang++'):
            command = [arg for arg in command if not arg.startswith('-fsanitize')]
            command = ['-O2' if arg == '-O0' else arg for arg in command]
            if '-c' in command:
                # A kept build: an object newer than its source and (for this
                # addon's sources and the test itself) than every header is reused.
                source, obj = Path(command[command.index('-c') + 1]), Path(command[command.index('-o') + 1])
                if obj.is_file() and obj.stat().st_mtime > source.stat().st_mtime:
                    ours = native.ADDON in source.parents or source.name == 'regression.cpp'
                    if not ours or obj.stat().st_mtime > newest_header:
                        return subprocess.CompletedProcess(command, 0)
        elif command and command[0].endswith('regression') and os.environ.get('OCEANODE_PERF_SAMPLE'):
            process = subprocess.Popen(command, **{k: v for k, v in kwargs.items() if k != 'check'})
            threading.Timer(2.0, lambda: real_run(['sample', str(process.pid), '18', '-file', os.environ['OCEANODE_PERF_SAMPLE']],
                                                  capture_output=True)).start()
            process.wait()
            return subprocess.CompletedProcess(command, process.returncode)
        return real_run(command, **kwargs)
    fixture.subprocess.run = optimized_run
    real_write_text = Path.write_text

    def write_text(self, text, *args, **kwargs):
        # (A kept build: an unchanged test source keeps its object.)
        if self.is_file() and self.read_text() == text:
            return len(text)
        return real_write_text(self, text, *args, **kwargs)
    Path.write_text = write_text
    os.environ.setdefault('OCEANODE_TEST_JOBS', str(os.cpu_count() or 4))
    sources = [str(p) for p in (native.ADDON / 'src').rglob('*.cpp')]
    sources += ['src/Managers/ofxOceanodeScheduling.cpp', 'src/Controls/ofxOceanodeBaseController.cpp']
    includes = [native.ADDON / 'src', *sorted({p.parent for p in (native.ADDON / 'src').rglob('*.h')})]
    fixture.main(extra_sources=sources, extra_includes=includes)
