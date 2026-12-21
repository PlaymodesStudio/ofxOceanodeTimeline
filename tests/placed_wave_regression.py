#!/usr/bin/env python3
"""Wave clips of a timeline placed as clips in another one play.

Uses real macro nodes (core's native headless fixture). The placed
timeline's Wave clip is reported under its own timeline's track key (the key
the node playing that track selects it by), with a clip id of its own per
engine; it is reported every frame (inactive outside the placing clip, so
the backend has it loaded beforehand and stops it as any clip), follows the
placing clip's repeats and stretch, and is released when its clip is gone.
"""
import attachment_regression as native

native.fixture.CASES = r'''
#include "ofxOceanodeTimeline.h"
#include "Nodes/ofxOceanodeNodeMacro.h"
struct Report { std::string track, clip; double sourceBeat = 0; float rate = 0; bool active = false, sync = false; };
class AudioProbe : public ofxOceanodeTimelineWaveAudioProvider {
public:
    std::vector<Report> frame;
    std::vector<std::pair<std::string, std::string>> released;
    void updateWaveClip(const std::string& trackId, const std::string& clipId, const std::string&, float, float,
                        int, double clipContentStartBeat, double, double, double, float playbackRate, bool, float,
                        bool, bool active, bool forceTransportSync) override {
        frame.push_back({trackId, clipId, clipContentStartBeat, playbackRate, active, forceTransportSync});
    }
    void releaseWaveClip(const std::string& trackId, const std::string& clipId) override { released.push_back({trackId, clipId}); }
};
static int failures = 0;
static void check(bool condition, const std::string& message) {
    if(!condition) { std::cerr << "FAIL: " << message << "\n"; ++failures; }
}
int main(int, char**) {
    ofDisableDataPath(); ofSeedRandom();
    auto window = std::make_shared<ofAppNoWindow>(); ofGetMainLoop()->setCurrentWindow(window);
    auto registry = std::make_shared<ofxOceanodeNodeRegistry>();
    auto types = std::make_shared<ofxOceanodeTypesRegistry>();
    auto owner = std::make_shared<ofxOceanodeContainer>(registry, types); owner->setCanvasID("Canvas");
    auto& model = ofxOceanodeTimeline::attach(*owner);
    model.setEditTarget(model.addTimeline("", "Timeline 1"));
    model.setSchedulingEnabled(false);
    auto& macroNode = owner->createNode(std::make_unique<ofxOceanodeNodeMacro>(), 1);
    auto inside = static_cast<ofxOceanodeNodeMacro&>(macroNode.getNodeModel()).getContainer();
    auto* list = model.getMacroTimelines(*inside);
    if(list->timelines.empty()) model.createTimeline(inside->getCanvasID(), model.getMacroSequenceLabel(*inside));
    auto* pattern = list->timelines.front().get();

    // The placed timeline: one Wave clip over its 4 beats.
    const auto wt = model.createWaveTrack(*pattern, "Audio");
    const auto wc = model.createClip(*pattern, wt, "Sample", 0, 4);
    check(!wt.empty() && !wc.empty(), "Wave track and clip in the macro's timeline");
    const ofxOceanodeTimelineManager::TimelineRef patternRef{inside->getCanvasID(), pattern->timelineId};
    const std::string trackKey = ofxOceanodeTimelineManager::timeSourceId(patternRef) + "|" + wt;

    // Host: a clip at beat 8 placing it, two repeats.
    const auto mt = model.createTimelineTrack(model.editSequence(), patternRef);
    const auto mc = model.createMacroClip(mt, 8.0, 8.0);
    check(!mc.empty(), "Clip placing the timeline");

    // The user's case: two timelines of the main canvas, one placed in the other.
    const auto loopRef = model.addTimeline("", "Loop");
    auto* loop = model.findTimeline(loopRef);
    check(loop != nullptr, "A second timeline of the main canvas");
    const auto lt = model.createWaveTrack(*loop, "Loop audio");
    const auto lc = model.createClip(*loop, lt, "Loop sample", 0, 4);
    const std::string loopKey = ofxOceanodeTimelineManager::timeSourceId(loopRef) + "|" + lt;
    check(loopKey.rfind("root#", 0) == 0, "Its track key is the main canvas's: " + loopKey);
    const auto st = model.createTimelineTrack(model.editSequence(), loopRef);
    const auto sc = model.createMacroClip(st, 24.0, 8.0);
    check(!st.empty() && !sc.empty(), "Clip placing the main canvas's other timeline");

    AudioProbe audio; model.addWaveAudioProvider(&audio);
    owner->getTransport()->play();
    auto at = [&](double beat) {
        audio.frame.clear(); audio.released.clear();
        owner->getTransport()->seekToBeat(beat);
        model.update(); model.applyAutomation();
    };
    // A placement's report: under the placed track's key, with a clip id
    // that starts with the clip's but is not the clip's own. One at most.
    auto placedReport = [&](const std::string& key, const std::string& clip) -> const Report* {
        const Report* found = nullptr; int count = 0;
        for(const auto& report : audio.frame)
            if(report.track == key && report.clip != clip && report.clip.rfind(clip, 0) == 0) { found = &report; ++count; }
        check(count <= 1, "One voice per placed clip and engine");
        return found;
    };

    at(2.0);
    const auto* report = placedReport(trackKey, wc);
    check(report != nullptr && !report->active, "Before the placing clip the voice is there already, inactive");
    const std::string voiceId = report != nullptr ? report->clip : std::string();

    at(9.0);
    report = placedReport(trackKey, wc);
    check(report != nullptr && report->clip == voiceId, "Inside the placing clip: the same voice, under its timeline's track key");
    if(report != nullptr) {
        check(report->active, "...playing");
        check(std::abs(report->sourceBeat - 1.0) < 1e-6, "...one beat into its content");
        check(std::abs(report->rate - 1.0f) < 1e-4f, "...at its own speed");
    }
    report = placedReport(loopKey, lc);
    check(report != nullptr && !report->active, "The other placed timeline is inactive meanwhile");

    at(13.5);
    report = placedReport(trackKey, wc);
    check(report != nullptr && report->clip == voiceId, "The second repeat keeps the voice");
    if(report != nullptr) {
        check(report->active && std::abs(report->sourceBeat - 1.5) < 1e-6, "...and starts the content again");
        check(report->sync, "...telling the backend to take the new position at once");
    }

    at(17.0);
    report = placedReport(trackKey, wc);
    check(report != nullptr && !report->active, "After the placing clip the voice goes inactive, as any clip's");
    check(audio.released.empty(), "...and is not released");

    // The main canvas's own timeline, placed.
    at(25.0);
    report = placedReport(loopKey, lc);
    check(report != nullptr && report->active && std::abs(report->sourceBeat - 1.0) < 1e-6,
          "A timeline of the main canvas placed in another plays its Wave clip, under " + loopKey);

    // Stretched to twice as long: the content is read at half speed.
    model.getClip(mt, mc)->contentStretch = 2.0;
    at(12.0);
    report = placedReport(trackKey, wc);
    check(report != nullptr && report->active, "Stretched placement plays");
    if(report != nullptr) {
        check(std::abs(report->sourceBeat - 2.0) < 1e-6, "...half way in after half the stretched clip");
        check(std::abs(report->rate - 0.5f) < 1e-4f, "...at half speed");
    }
    model.getClip(mt, mc)->contentStretch = 1.0;

    // A muted placing clip, and a muted track inside the placed timeline.
    check(model.setClipMuted(mt, mc, true), "Placing clip muted");
    at(9.5);
    report = placedReport(trackKey, wc);
    check(report != nullptr && !report->active, "A muted placing clip plays nothing of it");
    check(model.setClipMuted(mt, mc, false), "Placing clip unmuted");
    at(9.5);
    report = placedReport(trackKey, wc);
    check(report != nullptr && report->active, "...and plays again unmuted");
    check(model.setTrackMuted(*pattern, wt, true), "Wave track muted in the placed timeline");
    at(9.5);
    report = placedReport(trackKey, wc);
    check(report != nullptr && !report->active, "The placed timeline's own track mute silences it");
    check(model.setTrackMuted(*pattern, wt, false), "Wave track unmuted");

    // A reversed placing clip plays no Wave clips.
    check(model.reverseClip(mt, mc), "Placing clip reversed");
    at(9.5);
    report = placedReport(trackKey, wc);
    check(report == nullptr || !report->active, "A reversed placing clip plays no Wave clip");
    check(model.reverseClip(mt, mc), "Placing clip forward again");

    // The Wave clip removed from the placed timeline: its voice is released.
    at(9.5);
    check(model.removeClip(*pattern, wt, wc), "Wave clip removed");
    at(9.5);
    check(placedReport(trackKey, wc) == nullptr, "A removed clip is no longer reported");
    check(std::find(audio.released.begin(), audio.released.end(), std::make_pair(trackKey, voiceId)) != audio.released.end(),
          "...and its voice is released");

    model.removeWaveAudioProvider(&audio);
    if(failures > 0) return 1;
    std::cout << "Placed Wave passed: track key (macro and main canvas), one voice kept inactive outside the placing clip, repeats, stretch, mutes, reversed, release of a removed clip.\n";
}
'''

if __name__ == '__main__':
    sources = [str(p) for p in (native.ADDON / 'src').rglob('*.cpp')]
    sources += ['src/Managers/ofxOceanodeScheduling.cpp', 'src/Controls/ofxOceanodeBaseController.cpp']
    includes = [native.ADDON / 'src', *sorted({p.parent for p in (native.ADDON / 'src').rglob('*.h')})]
    native.fixture.main(extra_sources=sources, extra_includes=includes)
