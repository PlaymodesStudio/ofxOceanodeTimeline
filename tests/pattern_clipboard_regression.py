#!/usr/bin/env python3
"""Copy and paste between patterns (native headless fixture).

Clips copied in one pattern and pasted (Cmd+V with no track chosen) in
another pattern of the same timeline land on the tracks they were copied
from, at the same beats, without new tracks; inside one pattern a paste
works as before. A copied track pasted into a timeline on another pattern
keeps each pattern's clips on that same pattern.
"""
import encapsulate_timeline_regression as base

native = base.native
native.fixture.CASES = r'''
#include "ofxOceanodeTimeline.h"
#include "Nodes/ofxOceanodeNodeMacro.h"
class Probe : public ofxOceanodeNodeModel {
public:
    Probe() : ofxOceanodeNodeModel("Probe") {}
    ofParameter<float> pitch, gate;
    void setup() override { addParameter(pitch.set("Pitch", 60, 0, 127)); addParameter(gate.set("Gate", 0, 0, 1)); }
};
static int failures = 0;
static void check(bool condition, const std::string& message) {
    if(!condition) { std::cerr << "FAIL: " << message << "\n"; ++failures; }
}
int main(int, char**) {
    ofDisableDataPath(); ofSeedRandom();
    const auto workFolder = std::filesystem::temp_directory_path() / "oceanode-pattern-clipboard";
    std::filesystem::create_directories(workFolder);
    std::filesystem::current_path(workFolder);
    auto window = std::make_shared<ofAppNoWindow>(); ofGetMainLoop()->setCurrentWindow(window);
    auto registry = std::make_shared<ofxOceanodeNodeRegistry>();
    registry->registerModel<Probe>("Test");
    registry->registerModel<ofxOceanodeNodeMacro>("Macro");
    auto types = std::make_shared<ofxOceanodeTypesRegistry>();
    auto owner = std::make_shared<ofxOceanodeContainer>(registry, types); owner->setCanvasID("Canvas");
    auto& model = ofxOceanodeTimeline::attach(*owner);
    model.setSchedulingEnabled(false);
    auto& node = owner->createNode(std::make_unique<Probe>(), 1);
    auto param = [&](const std::string& name) -> ofxOceanodeAbstractParameter& {
        return static_cast<ofxOceanodeAbstractParameter&>(node.getParameters().get(name));
    };
    const auto ref = model.addTimeline("", "Song");
    auto& song = *model.findTimeline(ref);
    // Two tracks, a clip on each, in pattern 1 (index 0).
    const auto a = model.createTrack(song, "A");
    const auto b = model.createTrack(song, "B");
    const auto ab = model.addBinding(song, a, param("Pitch"));
    const auto bb = model.addBinding(song, b, param("Gate"));
    auto curveClip = [&](const std::string& track, const std::string& binding, double start) {
        const auto clip = model.createClip(song, track, "Clip", start, 4);
        const auto lane = model.createLane(song, track, clip, "Lane", ofxOceanodeTimelineLaneType::Curve);
        model.addBindingToLane(song, track, clip, lane, binding);
        return clip;
    };
    const auto ca = curveClip(a, ab, 4);
    const auto cb = curveClip(b, bb, 8);
    check(model.copyClips(song, {{a, ca}, {b, cb}}) == 2, "Two clips copied");
    check(!model.clipboardFromOtherPattern(song), "Same pattern: an ordinary paste");
    // Pattern 2: empty tracks; the paste puts each clip back on its own track.
    check(model.setPattern(ref, 1), "Switched to pattern 2");
    check(model.getTrack(song, a)->clips.empty() && model.getTrack(song, b)->clips.empty(), "Pattern 2 starts empty");
    check(model.clipboardFromOtherPattern(song), "The clipboard is from another pattern");
    const size_t tracks = song.tracks.size();
    model.beginTimelineEdit(song);
    const auto made = model.pasteClips(song, std::string(), model.trackClipboard().firstBeat, nullptr, true);
    check(model.endTimelineEdit(song), "The paste is one undo step");
    check(song.tracks.size() == tracks, "No new tracks");
    check(made.size() == 2, "Both pasted");
    for(const auto& [track, clip] : made) {
        const auto* pasted = model.getClip(song, track, clip);
        check(pasted != nullptr, "Pasted clip found");
        if(pasted == nullptr) continue;
        if(track == a) check(std::abs(pasted->startBeat - 4.0) < 1e-9 && pasted->lanes.size() == 1 &&
                             pasted->lanes.front().bindingIds == std::vector<std::string>{ab}, "A's clip on A, at beat 4, its target");
        else check(track == b && std::abs(pasted->startBeat - 8.0) < 1e-9, "B's clip on B, at beat 8");
        check(clip != ca && clip != cb, "New ids");
    }
    check(model.getTrack(song, a)->bindings.size() == 1, "No target added twice");
    // Pattern 1 untouched.
    model.setPattern(ref, 0);
    check(model.getTrack(song, a)->clips.size() == 1 && model.getClip(song, a, ca) != nullptr &&
          model.getTrack(song, b)->clips.size() == 1, "Pattern 1 keeps its own clips");
    // Undo of the paste (made on pattern 2), from pattern 1: back on 2, empty.
    check(model.undoTimelineEdit(song), "Undo after switching");
    check(model.getPattern(ref) == 1 && model.getTrack(song, a)->clips.empty(), "Undo went back to pattern 2, without the paste");
    // A copied track keeps its patterns' numbers in a timeline on another pattern.
    model.setPattern(ref, 0);
    check(model.copyTracks(song, {a}) == 1, "Track copied");
    const auto otherRef = model.addTimeline("", "Other");
    auto& other = *model.findTimeline(otherRef);
    model.setPattern(otherRef, 1);
    // Track A has a clip on pattern 1 (ca) and a second one on pattern 3.
    model.setPattern(ref, 2);
    curveClip(a, ab, 0);
    model.setPattern(ref, 0);
    check(model.copyTracks(song, {a}) == 1, "Track with two patterns copied");
    const auto pastedTracks = model.pasteTracks(other, std::string());
    check(pastedTracks.size() == 1, "Track pasted");
    if(!pastedTracks.empty()) {
        const auto* t = model.getTrack(other, pastedTracks.front());
        check(t->clips.empty(), "Nothing on the other timeline's pattern 2");
        check(t->patternClips.count(0) == 1 && t->patternClips.at(0).size() == 1 &&
              std::abs(t->patternClips.at(0).front().startBeat - 4.0) < 1e-9, "Pattern 1's clip on pattern 1");
        check(t->patternClips.count(2) == 1 && t->patternClips.at(2).size() == 1, "Pattern 3's clip on pattern 3");
    }
    if(failures > 0) return 1;
    std::cout << "Pattern clipboard passed: clips copied in one pattern pasted onto their own tracks at their beats "
                 "in another, one undo step; a pasted track keeps its patterns.\n";
}
'''

if __name__ == '__main__':
    sources = [str(p) for p in (native.ADDON / 'src').rglob('*.cpp')]
    sources += ['src/Managers/ofxOceanodeScheduling.cpp', 'src/Controls/ofxOceanodeBaseController.cpp']
    includes = [native.ADDON / 'src', *sorted({p.parent for p in (native.ADDON / 'src').rglob('*.h')})]
    native.fixture.main(extra_sources=sources, extra_includes=includes)
