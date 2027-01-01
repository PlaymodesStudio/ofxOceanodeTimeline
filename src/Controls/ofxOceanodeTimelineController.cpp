#include "Timeline/ofxOceanodeTimelineChanceControls.h"
#include "ofxOceanodeTimelineController.h"
#include "../Assistant/ofxOceanodeTimelineAssistantSelection.h"
#include "Editors/ofxOceanodeTimelineEditorUi.h"
#include "Editors/ofxOceanodeTimelinePresentation.h"
#include "Editors/ofxOceanodeTimelineLaneEditorUi.h"
#include "ofxOceanodeTimelineMuteTrackUi.h"
#include "ofxOceanodeTimelineFxTrackUi.h"

#include "ofxOceanodeContainer.h"
#include "ofxOceanodeParameter.h"
#include "ofxOceanodeNode.h"
#include "ofxOceanodeNodeModel.h"
#include "ofxOceanodeNodeMacro.h"
#include "Timeline/ofxOceanodeTimeline.h"
#include "Timeline/ofxOceanodeTimelineMidiFile.h"
#include "Timeline/ofxOceanodeTimelineAudioConvert.h"
#ifdef OFXOCEANODE_USE_MIDI
#include "Managers/ofxOceanodeMidiClock.h"
#endif
#include "ofxOceanodeTransport.h"
#include "ofxOceanodeTransportWidgets.h"
#include "imgui.h"
#include "imgui_internal.h"
#ifdef TARGET_GLFW_WINDOW
#include "GLFW/glfw3.h"
#ifdef TARGET_OSX
#define GLFW_EXPOSE_NATIVE_COCOA
#include "GLFW/glfw3native.h"
#include <objc/message.h>
#include <objc/runtime.h>
#endif
#endif

#include <algorithm>
#include <limits>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <fstream>
#include <unordered_map>
#include <utility>
#include <cctype>

// Lower case, ASCII only. (ofToLower builds a std::locale on every call:
// far too slow for a name compared each frame, or a sort's comparisons.)
static inline std::string asciiLower(std::string text) {
    for(char& ch : text) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return text;
}

namespace {
using namespace ofxOceanodeTimelineLaneEditorUi;

// A curve chase segment (ofxOceanodeTimelineCurveChaseSegments) as a dashed
// line between top and bottom, at the height the clip previews draw values.
template<typename BeatOffset>
void drawCurveChaseSegment(ImDrawList* dl, const ofxOceanodeTimelineCurveChaseSegment& segment, float originX,
                           float top, float bottom, float clipLeft, float clipRight, ImU32 ink, const BeatOffset& beatOffset) {
    const float fromX = std::max(clipLeft, originX + beatOffset(segment.fromBeat));
    const float toX = std::isfinite(segment.toBeat) ? std::min(clipRight, originX + beatOffset(segment.toBeat)) : clipRight;
    if(toX <= fromX || bottom - top < 10.0f) return;
    const float y = bottom - 5.0f - ofClamp(segment.value, 0.0f, 1.0f) * (bottom - top - 10.0f);
    for(float x = fromX; x < toX; x += 8.0f) dl->AddLine(ImVec2(x, y), ImVec2(std::min(x + 4.0f, toX), y), ink, 1.0f);
}

// Lane editors write the open clip in place. Compare what it plays before and
// after they draw, so events already queued ahead of the playhead are
// corrected instead of playing the old content.
class ScheduledContentEditGuard {
public:
    ScheduledContentEditGuard(ofxOceanodeTimelineManager& timeline, ofxOceanodeTimelineSequence& sequence,
                              std::string trackId, std::string clipId)
    : timeline(timeline), sequence(sequence), trackId(std::move(trackId)), clipId(std::move(clipId)), before(signature()) {}
    ~ScheduledContentEditGuard() { if(signature() != before) timeline.invalidateSchedule(); }
    ScheduledContentEditGuard(const ScheduledContentEditGuard&) = delete;
    ScheduledContentEditGuard& operator=(const ScheduledContentEditGuard&) = delete;
private:
    uint64_t signature() const {
        const auto* clip = timeline.getClip(sequence, trackId, clipId);
        if(clip == nullptr) return 0;
        uint64_t hash = clip->lanes.size();
        for(const auto& lane : clip->lanes)
            hash = hash * 1099511628211ULL ^ ofxOceanodeTimelineManager::lanePlaybackSignature(lane);
        return hash;
    }
    ofxOceanodeTimelineManager& timeline;
    ofxOceanodeTimelineSequence& sequence;
    std::string trackId, clipId;
    uint64_t before;
};

#ifdef TARGET_GLFW_WINDOW
struct NativeDropWindow {
    GLFWdropfun previous = nullptr;
    bool previewActive = false;
    std::vector<std::string> previewFiles;
    void* cocoaView = nullptr;
    ImGuiContext* context = nullptr;
    std::map<void*, std::function<void(const std::vector<std::string>&, float, float)>> targets;
};
std::map<GLFWwindow*, NativeDropWindow> nativeDropWindows;
bool forwardingNativeDrop = false;

#ifdef TARGET_OSX
// Observe Cocoa's hover notifications while preserving GLFW's destination
// methods. This stays in C++ so existing projects need no new ObjC++ source.
template<typename R, typename... Args>
R cocoaSend(id object, const char* selector, Args... args) {
    return reinterpret_cast<R (*)(id, SEL, Args...)>(objc_msgSend)(object, sel_registerName(selector), args...);
}
struct CocoaDragMethods { IMP entered = nullptr, updated = nullptr, exited = nullptr, perform = nullptr; };
std::map<Class, CocoaDragMethods> cocoaDragMethods;

NativeDropWindow* cocoaDropTarget(id view) {
    for(auto& entry : nativeDropWindows)
        if(entry.second.cocoaView == view) return &entry.second;
    return nullptr;
}
void updateCocoaDrag(id view, id sender) {
    auto* target = cocoaDropTarget(view);
    if(target == nullptr) return;
    if(!target->previewActive) {
        target->previewFiles.clear();
        id classes = cocoaSend<id>(reinterpret_cast<id>(objc_getClass("NSArray")),
            "arrayWithObject:", reinterpret_cast<id>(objc_getClass("NSURL")));
        id pasteboard = cocoaSend<id>(sender, "draggingPasteboard");
        id urls = cocoaSend<id>(pasteboard, "readObjectsForClasses:options:", classes, static_cast<id>(nullptr));
        const auto count = cocoaSend<unsigned long>(urls, "count");
        for(unsigned long i = 0; i < count; ++i) {
            id url = cocoaSend<id>(urls, "objectAtIndex:", i);
            if(!cocoaSend<BOOL>(url, "isFileURL")) continue;
            const char* path = cocoaSend<const char*>(cocoaSend<id>(url, "path"), "UTF8String");
            if(path != nullptr) target->previewFiles.emplace_back(path);
        }
    }
    target->previewActive = true;
}
unsigned long cocoaDragEntered(id view, SEL selector, id sender) {
    updateCocoaDrag(view, sender);
    const auto original = cocoaDragMethods.at(object_getClass(view)).entered;
    return original ? reinterpret_cast<unsigned long (*)(id, SEL, id)>(original)(view, selector, sender) : 1;
}
unsigned long cocoaDragUpdated(id view, SEL selector, id sender) {
    updateCocoaDrag(view, sender);
    const auto original = cocoaDragMethods.at(object_getClass(view)).updated;
    return original ? reinterpret_cast<unsigned long (*)(id, SEL, id)>(original)(view, selector, sender) :
        cocoaDragEntered(view, sel_registerName("draggingEntered:"), sender);
}
void cocoaDragExited(id view, SEL selector, id sender) {
    if(auto* target = cocoaDropTarget(view)) target->previewActive = false;
    const auto original = cocoaDragMethods.at(object_getClass(view)).exited;
    if(original) reinterpret_cast<void (*)(id, SEL, id)>(original)(view, selector, sender);
}
BOOL cocoaDragPerform(id view, SEL selector, id sender) {
    if(auto* target = cocoaDropTarget(view)) target->previewActive = false;
    const auto original = cocoaDragMethods.at(object_getClass(view)).perform;
    return original ? reinterpret_cast<BOOL (*)(id, SEL, id)>(original)(view, selector, sender) : NO;
}
void observeCocoaDrag(GLFWwindow* window, NativeDropWindow& target) {
    id view = cocoaSend<id>(glfwGetCocoaWindow(window), "contentView");
    target.cocoaView = view;
    Class cls = object_getClass(view);
    if(cocoaDragMethods.count(cls)) return;
    auto replace = [&](const char* name, IMP hook, const char* encoding) {
        SEL selector = sel_registerName(name);
        Method method = class_getInstanceMethod(cls, selector);
        IMP previous = method ? method_getImplementation(method) : nullptr;
        // Adding an override avoids changing an inherited NSView method.
        if(!class_addMethod(cls, selector, hook, method ? method_getTypeEncoding(method) : encoding))
            method_setImplementation(class_getInstanceMethod(cls, selector), hook);
        return previous;
    };
    CocoaDragMethods originals;
    originals.entered = replace("draggingEntered:", reinterpret_cast<IMP>(cocoaDragEntered), "Q@:@");
    originals.updated = replace("draggingUpdated:", reinterpret_cast<IMP>(cocoaDragUpdated), "Q@:@");
    originals.exited = replace("draggingExited:", reinterpret_cast<IMP>(cocoaDragExited), "v@:@");
    originals.perform = replace("performDragOperation:", reinterpret_cast<IMP>(cocoaDragPerform), "c@:@");
    cocoaDragMethods.emplace(cls, originals);
}
#endif


bool dropWindowExists(GLFWwindow* window, ImGuiContext* context) {
    if(ImGui::GetCurrentContext() != context) return false;
    for(const auto* viewport : ImGui::GetPlatformIO().Viewports)
        if(viewport->PlatformHandle == window) return true;
    return false;
}

void nativeAudioDrop(GLFWwindow* window, int count, const char** paths) {
    const auto found = nativeDropWindows.find(window);
    if(found == nativeDropWindows.end()) return;
    // Finder drags need not update ImGui/OF mouse hover or mouse position.
    double x, y;
    int left, top;
    glfwGetCursorPos(window, &x, &y);
    glfwGetWindowPos(window, &left, &top);
    found->second.previewActive = false;
    const auto previous = found->second.previous;
    auto* savedContext = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(found->second.context);
    const bool desktopCoordinates = ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable;
    std::vector<std::string> files(paths, paths + count);
    for(const auto& target : found->second.targets)
        target.second(files, x + (desktopCoordinates ? left : 0), y + (desktopCoordinates ? top : 0));
    ImGui::SetCurrentContext(savedContext);
    // Preserve existing application callbacks without importing the same drop
    // again through the fallback openFrameworks event listener.
    if(previous != nullptr) {
        forwardingNativeDrop = true;
        previous(window, count, paths);
        forwardingNativeDrop = false;
    }
}
#endif

// The edit lock's read-only stretch of a window: while one of these lives,
// what is drawn sees no mouse (no position, no button) and no key, and its
// widgets are disabled, so nothing in it can be clicked, dragged, typed in
// or opened. Hundreds of the clips area's interactions test the mouse
// directly (not through an ImGui item), so they are cut off here, at the
// input, in one place. ImGui's own state is put back as it was at the end.
// Scrollbars and the wheel are handled before it starts, and still work.
class ReadOnlyInputGuard {
public:
    explicit ReadOnlyInputGuard(bool enabled) : active(enabled) {
        if(!active) return;
        auto& io = ImGui::GetIO();
        mousePos = io.MousePos;
        // Far outside any window, and finite: positions are still computed from it.
        io.MousePos = ImVec2(-1.0e6f, -1.0e6f);
        wheel = ImVec2(io.MouseWheelH, io.MouseWheel);
        io.MouseWheelH = io.MouseWheel = 0.0f;
        for(int i = 0; i < IM_ARRAYSIZE(io.MouseDown); ++i) {
            buttons[i] = {io.MouseDown[i], io.MouseClicked[i], io.MouseDoubleClicked[i], io.MouseReleased[i],
                          io.MouseClickedCount[i], io.MouseDownDuration[i], io.MouseDownDurationPrev[i]};
            io.MouseDown[i] = io.MouseClicked[i] = io.MouseDoubleClicked[i] = io.MouseReleased[i] = false;
            io.MouseClickedCount[i] = 0;
            io.MouseDownDuration[i] = io.MouseDownDurationPrev[i] = -1.0f;
        }
        for(int i = 0; i < IM_ARRAYSIZE(io.KeysData); ++i) {
            keys[i] = io.KeysData[i];
            io.KeysData[i].Down = false;
            io.KeysData[i].DownDuration = io.KeysData[i].DownDurationPrev = -1.0f;
            io.KeysData[i].AnalogValue = 0.0f;
        }
        // Disabled, but drawn as ever: the padlock says it is locked.
        ImGui::PushStyleVar(ImGuiStyleVar_DisabledAlpha, 1.0f);
        ImGui::BeginDisabled();
        ImGui::PopStyleVar();
    }
    ~ReadOnlyInputGuard() {
        if(!active) return;
        ImGui::EndDisabled();
        auto& io = ImGui::GetIO();
        io.MousePos = mousePos;
        io.MouseWheelH = wheel.x;
        io.MouseWheel = wheel.y;
        for(int i = 0; i < IM_ARRAYSIZE(io.MouseDown); ++i) {
            io.MouseDown[i] = buttons[i].down;
            io.MouseClicked[i] = buttons[i].clicked;
            io.MouseDoubleClicked[i] = buttons[i].doubleClicked;
            io.MouseReleased[i] = buttons[i].released;
            io.MouseClickedCount[i] = buttons[i].clickedCount;
            io.MouseDownDuration[i] = buttons[i].downDuration;
            io.MouseDownDurationPrev[i] = buttons[i].downDurationPrev;
        }
        for(int i = 0; i < IM_ARRAYSIZE(io.KeysData); ++i) io.KeysData[i] = keys[i];
    }
    ReadOnlyInputGuard(const ReadOnlyInputGuard&) = delete;
    ReadOnlyInputGuard& operator=(const ReadOnlyInputGuard&) = delete;
private:
    struct Button {
        bool down, clicked, doubleClicked, released;
        ImU16 clickedCount;
        float downDuration, downDurationPrev;
    };
    bool active;
    ImVec2 mousePos, wheel;
    Button buttons[IM_ARRAYSIZE(ImGuiIO::MouseDown)] = {};
    ImGuiKeyData keys[ImGuiKey_NamedKey_COUNT] = {};
};


// Keep long timelines practical: at the minimum zoom, one hour occupies
// about 900 px while still leaving enough scale for beat-based editing.
constexpr float kMinPixelsPerSecond = ofxOceanodeTimelineEditorView::minPixelsPerSecond;
constexpr float kMaxPixelsPerSecond = 600.0f;
constexpr float kSnapMinimumSpacingPixels = 5.0f;

// The ruler's two rows (seconds, beats) each fit a line of text with a
// small gap above and below it.
constexpr float kRulerRowGap = 4.0f;
float rulerRowHeight() { return ImGui::GetFontSize() + 2.0f * kRulerRowGap; }
float rulerHeight() { return 2.0f * rulerRowHeight(); }
constexpr float kHeaderHeight = 25.0f;
constexpr float kRowHeight = 28.0f;
constexpr float kCollapsedHeight = 38.0f;
// Horizontal step per folder level in the track pads.
constexpr float kFolderIndent = kIndentStep;
// Each level of an unfolded macro track's rows is tabbed in by the same step.
constexpr float kUnfoldedIndent = kIndentStep;
// The line between a track's row and the clip editor docked under it.
constexpr float kEditorSeparatorHeight = 2.0f;
constexpr float kWaveTrackMinHeight = 48.0f;
constexpr float kWaveTrackMaxHeight = 360.0f;
constexpr float kTrackResizeHandleHeight = 6.0f;
constexpr float kEdgePixels = 8.0f;
// A pad's controls sit in rows from its top, not centred in it. The first
// row (level with the clip titles) has what every track has; a second one
// under it has what only one kind of track has.
constexpr float kPadRowTop = 6.0f;
constexpr float kPadRowGap = 3.0f;
// The fold arrow's slot at the left of a pad's first row (kept empty by a
// track without one, so colours and names line up down the column).
constexpr float kPadArrowSlot = 22.0f;
constexpr float kPadRightMargin = 6.0f;
// The shortest a track's row (Clips view) can be dragged: its clips show
// their title band only (a clip's box is inset 3 px, its title text 6 px
// from the box's top and its band ends 3 px under the text), no content.
inline float labelOnlyTrackHeight() { return 12.0f + ImGui::GetTextLineHeight(); }

// The chance knob sits in a clip's top-right corner when it fits, just
// inside the right-edge drag strip so resizing still works. top and bottom
// are the row's; the clip is drawn 3 px inside them.
bool chanceKnob(float left, float right, float top, float bottom, ImVec2& center, float& radius) {
    radius = std::min(6.0f, (bottom - top - 8.0f) * 0.5f);
    const float titleBottom = std::min(bottom - 3.0f, top + 9.0f + ImGui::GetTextLineHeight());
    center = ImVec2(right - kEdgePixels - 1.0f - radius, (top + 3.0f + titleBottom) * 0.5f);
    return radius >= 4.0f && right - left >= radius * 2.0f + kEdgePixels + 24.0f;
}

// A wave clip's gain knob sits left of its chance knob, when both fit.
bool waveGainKnob(float left, float right, float top, float bottom, ImVec2& center, float& radius) {
    if(!chanceKnob(left, right, top, bottom, center, radius)) return false;
    center.x -= radius * 2.0f + 4.0f;
    return right - left >= radius * 4.0f + kEdgePixels + 44.0f;
}
// The knob's travel (0..1) for a gain of 0..4: unity is half way, so cutting
// has as much room as boosting.
float waveGainTravel(float gain) {
    gain = ofClamp(gain, 0.0f, 4.0f);
    return gain <= 1.0f ? gain * 0.5f : 0.5f + (gain - 1.0f) / 6.0f;
}
float waveGainAtTravel(float travel) {
    travel = ofClamp(travel, 0.0f, 1.0f);
    return travel <= 0.5f ? travel * 2.0f : 1.0f + (travel - 0.5f) * 6.0f;
}
std::string waveGainText(float gain) {
    char text[48];
    if(gain <= 0.0f) std::snprintf(text, sizeof(text), "x0.00 (silent)");
    else std::snprintf(text, sizeof(text), "x%.2f (%+.1f dB)", gain, 20.0f * std::log10(gain));
    return text;
}
// A pointer knob in its own colour (the chance knob is a filling pie): an arc
// from the bottom left up to the gain, straight up at unity.
void drawWaveGainKnob(ImDrawList* dl, float gain, bool active, const ImVec2& center, float radius) {
    constexpr float pi = 3.14159265358979323846f;
    const float a0 = pi * 0.75f, travel = waveGainTravel(gain), a1 = a0 + pi * 1.5f * travel;
    const bool changed = std::abs(gain - 1.0f) > 1e-4f;
    const ImU32 color = changed || active ? IM_COL32(90, 215, 255, 240) : IM_COL32(150, 215, 240, 150);
    dl->AddCircleFilled(center, radius, IM_COL32(18, 18, 22, changed || active ? 200 : 110));
    if(travel > 0.0f) {
        dl->PathArcTo(center, radius - 1.5f, a0, a1, 20);
        dl->PathStroke(color, ImDrawFlags_None, 2.0f);
    }
    dl->AddLine(center, ImVec2(center.x + std::cos(a1) * (radius - 1.0f), center.y + std::sin(a1) * (radius - 1.0f)),
                IM_COL32(255, 255, 255, changed || active ? 255 : 170), 1.5f);
    dl->AddCircle(center, radius, active ? IM_COL32(255, 255, 255, 240) : IM_COL32(150, 215, 240, 150), 20, 1.0f);
}

// Parameter rows are indented under their track header by half the clip
// editor's indent (20 px), so the hierarchy reads track > row > editor.
constexpr float kParameterRowIndent = 10.0f;
// Wheel travel (ImGui wheel units) before a swipe picks zoom or scroll, and
// the quiet time that ends the swipe.
constexpr float kWheelAxisLockTravel = 0.35f;
constexpr double kWheelGestureGap = 0.2;

using ofxOceanodeTimelineCurve::CurveInterpolationMode;
using ofxOceanodeTimelineCurve::curveInterpolationMode;
using ofxOceanodeTimelineCurve::curveSegmentShape;
using ofxOceanodeTimelineCurve::valueAtBeat;
using ofxOceanodeTimelineClipTime::cycleDuration;
using ofxOceanodeTimelineClipTime::sourceDuration;
using ofxOceanodeTimelineClipTime::sourceToTimelineBeat;
using ofxOceanodeTimelineClipTime::stretch;
using ofxOceanodeTimelineClipTime::timelineToSourceBeat;

// A wave clip's sound between x1 and x2 (the clip's ends, on screen or not),
// drawn over [left, right] x [top, bottom]: each channel in its own band, as
// one shape from the lowest to the highest sample under every pixel column
// (never thinner than a pixel, so silence reads as a line). Where the clip's
// gain pushes the sound over full scale the column ends in a warm cap.
// level: what else scales the sound along the clip (0 at its start, 1 at its
// end), when it is drawn as loud as it plays.
void drawWaveClipWaveform(ImDrawList* dl, const ofxOceanodeTimelineClip& clip, float bpm,
                          float x1, float x2, float left, float right, float top, float bottom, ImU32 ink,
                          const std::function<float(double)>* level = nullptr) {
    const int channels = clip.waveNumChannels;
    if(ofxOceanodeTimelineWaveform::binCount(clip.waveformPeaks, channels) <= 0) return;
    left = std::max({left, x1, dl->GetClipRectMin().x});
    right = std::min({right, x2, dl->GetClipRectMax().x});
    if(!(x2 > x1) || right <= left || bottom - top < 2.0f) return;
    double start = 0.0, span = 0.0;
    if(!ofxOceanodeTimelineWaveform::slice(clip, bpm, start, span)) return;
    // A looping clip draws its slice once per pass, the first from its offset.
    const bool looping = clip.repeatContent;
    const double sliceBeats = sourceDuration(clip);
    const double passes = looping
        ? std::max(1e-9, clip.durationBeats / (sliceBeats * ofxOceanodeTimelineClipTime::stretch(clip))) : 1.0;
    const double passOffset = looping ? ofxOceanodeTimelineClipTime::contentOffset(clip) / sliceBeats : 0.0;

    struct Column { float top, bottom; };
    static std::vector<Column> columns;
    const float firstX = std::floor(left);
    const int count = static_cast<int>(std::ceil(right) - firstX);
    if(count <= 0) return;
    const double perPixel = 1.0 / (static_cast<double>(x2) - x1);
    const ImU32 clipped = IM_COL32(255, 132, 92, (ink >> IM_COL32_A_SHIFT) & 0xFF);
    const ImVec2 uv = dl->_Data->TexUvWhitePixel;
    const float bandHeight = (bottom - top) / channels;
    for(int ch = 0; ch < channels; ++ch) {
        const float mid = top + (ch + 0.5f) * bandHeight;
        const float half = std::max(1.0f, bandHeight * 0.5f - 1.0f);
        columns.clear();
        for(int i = 0; i < count; ++i) {
            const float x = firstX + i;
            const double n0 = std::clamp((static_cast<double>(x) - x1) * perPixel, 0.0, 1.0);
            const double n1 = std::max(n0 + 1e-9, std::clamp((x + 1.0 - x1) * perPixel, 0.0, 1.0));
            float low = 0.0f, high = 0.0f;
            // Where in the slice this column is (s0..s1 of it).
            double s0 = n0, s1 = n1;
            if(looping) {
                const double played = passOffset + n0 * passes;
                s0 = played - std::floor(played);
                s1 = std::min(1.0, std::max(s0 + 1e-9, s0 + (n1 - n0) * passes));
            }
            ofxOceanodeTimelineWaveform::range(clip.waveformPeaks, channels, ch,
                start + (clip.waveReverse ? 1.0 - s1 : s0) * span,
                start + (clip.waveReverse ? 1.0 - s0 : s1) * span, low, high);
            const float gain = clip.waveGain * clip.waveNormalizeGain * (level != nullptr ? (*level)((n0 + n1) * 0.5) : 1.0f);
            low *= gain;
            high *= gain;
            float y1 = mid - ofClamp(high, -1.0f, 1.0f) * half;
            float y2 = mid - ofClamp(low, -1.0f, 1.0f) * half;
            if(y2 - y1 < 1.0f) { y1 = (y1 + y2) * 0.5f - 0.5f; y2 = y1 + 1.0f; }
            columns.push_back({y1, y2});
            if(high > 1.001f) dl->AddRectFilled(ImVec2(x, mid - half - 1.0f), ImVec2(x + 1.0f, mid - half + 1.0f), clipped);
            if(low < -1.001f) dl->AddRectFilled(ImVec2(x, mid + half - 1.0f), ImVec2(x + 1.0f, mid + half + 1.0f), clipped);
        }
        if(count == 1) {
            dl->AddRectFilled(ImVec2(firstX, columns[0].top), ImVec2(firstX + 1.0f, columns[0].bottom), ink);
            continue;
        }
        // One strip through the columns' centres: two vertices a column.
        dl->PrimReserve((count - 1) * 6, count * 2);
        const unsigned int base = dl->_VtxCurrentIdx;
        for(int i = 0; i < count; ++i) {
            const float x = firstX + i + 0.5f;
            dl->PrimWriteVtx(ImVec2(x, columns[static_cast<size_t>(i)].top), uv, ink);
            dl->PrimWriteVtx(ImVec2(x, columns[static_cast<size_t>(i)].bottom), uv, ink);
        }
        for(int i = 0; i + 1 < count; ++i) {
            const unsigned int a = base + static_cast<unsigned int>(i) * 2;
            dl->PrimWriteIdx(static_cast<ImDrawIdx>(a));
            dl->PrimWriteIdx(static_cast<ImDrawIdx>(a + 1));
            dl->PrimWriteIdx(static_cast<ImDrawIdx>(a + 3));
            dl->PrimWriteIdx(static_cast<ImDrawIdx>(a));
            dl->PrimWriteIdx(static_cast<ImDrawIdx>(a + 3));
            dl->PrimWriteIdx(static_cast<ImDrawIdx>(a + 2));
        }
    }
    // A line where each pass of a looping clip ends.
    if(looping) {
        const ImU32 seam = (ink & ~IM_COL32_A_MASK) | (static_cast<ImU32>(((ink >> IM_COL32_A_SHIFT) & 0xFF) * 0.6f) << IM_COL32_A_SHIFT);
        for(int pass = 1; pass < 4096; ++pass) {
            const double n = (pass - passOffset) / passes;
            if(n >= 1.0 - 1e-9) break;
            const float x = x1 + static_cast<float>(n) * (x2 - x1);
            if(x > left && x < right) dl->AddLine(ImVec2(x, top), ImVec2(x, bottom), seam, 1.0f);
        }
    }
}

// Where a macro clip plays its macro's timeline, one placement per repeat
// and segment (the content from the offset, then from 0 up to the offset):
// the map from the macro timeline's beats to those of the clip's own
// timeline, and the stretch [from, to) of the clip it plays in. A reversed
// clip plays the mirrored timeline, mirrorShift (mirrored length minus the
// clip's content) before its start. Only repeats overlapping
// [visibleFrom, visibleTo] (beats of the clip's timeline).
struct MacroPlacement {
    ofxOceanodeTimelineTimeMap map;
    double from = 0.0, to = 0.0;
    int repeat = 0, segment = 0;
};
std::vector<MacroPlacement> macroClipPlacements(const ofxOceanodeTimelineClip& clip, double mirrorShift,
                                                double visibleFrom, double visibleTo) {
    std::vector<MacroPlacement> placements;
    const double content = sourceDuration(clip);
    const double stretch = ofxOceanodeTimelineClipTime::effectiveStretch(clip);
    const double offset = ofxOceanodeTimelineClipTime::contentOffset(clip);
    const double clipEnd = clip.startBeat + std::max(1.0 / 24.0, clip.durationBeats);
    const double cycle = std::max(1e-6, clip.repeatContent ? content * stretch : clipEnd - clip.startBeat);
    const int cycles = clip.repeatContent ? static_cast<int>(std::ceil(clip.durationBeats / cycle)) : 1;
    const int firstRepeat = std::max(0, static_cast<int>(std::floor((visibleFrom - clip.startBeat) / cycle)));
    const int lastRepeat = static_cast<int>(std::min<double>(cycles - 1, std::ceil((visibleTo - clip.startBeat) / cycle)));
    for(int repeat = firstRepeat; repeat <= lastRepeat; ++repeat) {
        const double cycleStart = clip.startBeat + repeat * cycle;
        const double wrap = cycleStart + (content - offset) * stretch;
        // (timeline beat of macro beat 0, segment start, segment end)
        const double segments[2][3] = {
            {cycleStart - offset * stretch, cycleStart, offset > 0.0 ? wrap : cycleStart + cycle},
            {wrap, wrap, cycleStart + cycle}};
        for(int segment = 0; segment < (offset > 0.0 ? 2 : 1); ++segment) {
            const double from = std::max(segments[segment][1], clip.startBeat);
            const double to = std::min(segments[segment][2], clipEnd);
            if(to <= from + 1e-9) continue;
            placements.push_back({{segments[segment][0] - mirrorShift * stretch, stretch}, from, to, repeat, segment});
        }
    }
    return placements;
}

double nextWiderSnapDivision(double beats, double beatsPerBar) {
    // Keep the musical widening predictable: 16th -> 8th -> quarter ->
    // half -> bar, then double the number of bars each time.
    if(beats < 1.0) return beats * 2.0;
    if(beats < 2.0) return 2.0;
    if(beatsPerBar > beats) return beatsPerBar;
    return beats * 2.0;
}

double adaptiveSnapDivision(double baseBeats, double beatsPerBar,
                            float bpm, float pixelsPerSecond) {
    if(baseBeats <= 0.0) return baseBeats;

    const double pixelsPerBeat = 60.0 / std::max(1.0f, bpm) *
                                 std::max(kMinPixelsPerSecond, pixelsPerSecond);
    double beats = baseBeats;
    while(beats * pixelsPerBeat < kSnapMinimumSpacingPixels) {
        const double wider = nextWiderSnapDivision(beats, std::max(1.0, beatsPerBar));
        if(wider <= beats) break;
        beats = wider;
    }
    return beats;
}

const ofxOceanodeTimelineLane* laneForBinding(const ofxOceanodeTimelineClip& clip, const std::string& bindingId) {
    for(const auto& lane : clip.lanes) {
        if(std::find(lane.bindingIds.begin(), lane.bindingIds.end(), bindingId) != lane.bindingIds.end()) return &lane;
    }
    return nullptr;
}

const char* laneTypeName(ofxOceanodeTimelineLaneType type) {
    switch(type) {
        case ofxOceanodeTimelineLaneType::PianoRoll: return "Piano Roll";
        case ofxOceanodeTimelineLaneType::DrumGrid: return "Drum Grid";
        case ofxOceanodeTimelineLaneType::Number: return "Number";
        case ofxOceanodeTimelineLaneType::Dropdown: return "Dropdown";
        case ofxOceanodeTimelineLaneType::Color: return "Colour";
        case ofxOceanodeTimelineLaneType::Curve: return "Curve";
        case ofxOceanodeTimelineLaneType::MultiCurve: return "Multi Curve";
        case ofxOceanodeTimelineLaneType::MultiValue: return "Multi Value";
        case ofxOceanodeTimelineLaneType::MultiSlider: return "Multi Slider";
        case ofxOceanodeTimelineLaneType::MultiGate: return "Multi Gate";
        case ofxOceanodeTimelineLaneType::Wave: return "Wave";
        case ofxOceanodeTimelineLaneType::Lfo: return "LFO";
        default: return "Step Sequencer";
    }
}

// Every type the user can pick from a combo or menu in this file, with the
// little index ints those sites use mapped to/from it in one place instead
// of a hand-maintained ternary chain per site.
//
// Wave is absent: it is a track type whose clips carry audio files, and a
// Wave *lane* no longer exists at all. LFO is a lane type like any other: an
// oscillator whose control sublanes shape it.
// Toggle is a Multi Gate with one row: on / off blocks for a single value
// (mute, solo, an effect's on), the default for a bool parameter's clips.
// Dropdown is the default for a dropdown parameter's clips, Colour for a
// colour parameter's.
constexpr const char* kLaneTypeOptions[] = {
    "Step Sequencer", "Curve", "Piano Roll", "Multi Value", "Multi Slider", "Multi Gate", "Toggle", "Number", "Dropdown",
    "Drum Grid", "LFO", "Colour", "Multi Curve"
};
constexpr int kMultiCurveOptionIndex = 12;
constexpr int kColorOptionIndex = 11;
constexpr int kToggleOptionIndex = 6;
constexpr int kDrumGridOptionIndex = 9;
constexpr int kLfoOptionIndex = 10;
constexpr int kLaneTypeOptionCount = static_cast<int>(sizeof(kLaneTypeOptions) / sizeof(kLaneTypeOptions[0]));

const char* contentDescription(int option) {
    static const char* descriptions[] = {
        "Timed steps with per-step probability; bar height edits probability.",
        "Continuous automation points, mapped through the lane's output range.",
        "Notes with pitch, gate and velocity targets; supports shared polyphonic voices.",
        "Held numeric regions, one component row per vector element.",
        "A dense step grid of output values; bar height edits the value.",
        "On/off regions, one component row per vector element.",
        "On/off regions for a single value.",
        "Absolute numeric values held until the next change.",
        "Named parameter options held until the next change.",
        "A drum kit step grid: one row per kit piece, with per-step velocity, pitch, probability, ratchet and nudge.",
        "An oscillator mapped through the lane's output range; its control sublanes shape it over time.",
        "Colour keys for a colour parameter, each blending into the next along its own sigmoid.",
        "Several curves on one lane, one per element of a vector parameter; tabs pick the one being edited."
    };
    return descriptions[std::max(0, std::min(option, kLaneTypeOptionCount - 1))];
}

ofxOceanodeTimelineLaneType laneTypeFromOptionIndex(int index) {
    switch(index) {
        case 1: return ofxOceanodeTimelineLaneType::Curve;
        case 2: return ofxOceanodeTimelineLaneType::PianoRoll;
        case 3: return ofxOceanodeTimelineLaneType::MultiValue;
        case 4: return ofxOceanodeTimelineLaneType::MultiSlider;
        case 5: return ofxOceanodeTimelineLaneType::MultiGate;
        case 7: return ofxOceanodeTimelineLaneType::Number;
        case 8: return ofxOceanodeTimelineLaneType::Dropdown;
        case kDrumGridOptionIndex: return ofxOceanodeTimelineLaneType::DrumGrid;
        case kLfoOptionIndex: return ofxOceanodeTimelineLaneType::Lfo;
        case kColorOptionIndex: return ofxOceanodeTimelineLaneType::Color;
        case kMultiCurveOptionIndex: return ofxOceanodeTimelineLaneType::MultiCurve;
        case kToggleOptionIndex: return ofxOceanodeTimelineLaneType::MultiGate;
        default: return ofxOceanodeTimelineLaneType::Step;
    }
}

bool isToggleLane(const ofxOceanodeTimelineLane& lane) {
    return lane.type == ofxOceanodeTimelineLaneType::MultiGate && lane.multiRowCount <= 1;
}
void makeToggleLane(ofxOceanodeTimelineLane* lane) {
    if(lane == nullptr || lane->type != ofxOceanodeTimelineLaneType::MultiGate) return;
    lane->multiRowCount = 1;
    lane->multiGateRows.resize(1);
}
const char* laneDisplayName(const ofxOceanodeTimelineLane& lane) {
    return isToggleLane(lane) ? "Toggle" : laneTypeName(lane.type);
}

int optionIndexForLaneType(ofxOceanodeTimelineLaneType type) {
    switch(type) {
        case ofxOceanodeTimelineLaneType::Number: return 7;
        case ofxOceanodeTimelineLaneType::Dropdown: return 8;
        case ofxOceanodeTimelineLaneType::Curve: return 1;
        case ofxOceanodeTimelineLaneType::PianoRoll: return 2;
        case ofxOceanodeTimelineLaneType::MultiValue: return 3;
        case ofxOceanodeTimelineLaneType::MultiSlider: return 4;
        case ofxOceanodeTimelineLaneType::MultiGate: return 5;
        case ofxOceanodeTimelineLaneType::DrumGrid: return kDrumGridOptionIndex;
        case ofxOceanodeTimelineLaneType::Lfo: return kLfoOptionIndex;
        case ofxOceanodeTimelineLaneType::Color: return kColorOptionIndex;
        case ofxOceanodeTimelineLaneType::MultiCurve: return kMultiCurveOptionIndex;
        default: return 0;
    }
}
int optionIndexForLane(const ofxOceanodeTimelineLane& lane) {
    return isToggleLane(lane) ? kToggleOptionIndex : optionIndexForLaneType(lane.type);
}
// A binding's default clip type: a single value's gate is a Toggle
int optionIndexForBinding(const ofxOceanodeTimelineParameterBinding& binding) {
    const bool vector = binding.valueType.find("vector") != std::string::npos;
    if(binding.laneType == ofxOceanodeTimelineLaneType::MultiGate && !vector) return kToggleOptionIndex;
    return optionIndexForLaneType(binding.laneType);
}

// The divider between a track's row and its docked clip editor: a line in
// the track's colour, with nothing above or under it. Where the row is
// resized from its bottom edge, this line is the handle (hot: the mouse is
// on it or drags it). indent, levels: the row's own indentation and the
// levels it is inside (see drawGutter), which continue through the line.
void drawEditorSeparator(const ofxOceanodeTimelineTrack& track, float contentWidth, bool hot = false, float indent = 0.0f,
                         const std::vector<ImU32>* levels = nullptr) {
    ImGui::Dummy(ImVec2(contentWidth, kEditorSeparatorHeight));
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    ImGui::SetCursorScreenPos(ImVec2(min.x, max.y));   // the first lane right under it, with no gap
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if(levels != nullptr) drawGutter(dl, min, max.y, indent, *levels);
    else indent = 0.0f;
    dl->AddRectFilled(ImVec2(min.x + indent, min.y), max,
                      hot ? IM_COL32(235, 235, 250, 255) : IM_COL32(track.color.r, track.color.g, track.color.b, 255));
}

using ofxOceanodeTimelineEditorUi::finishAbsoluteLayout;
using ofxOceanodeTimelineEditorUi::contextMenuSection;
using ofxOceanodeTimelineEditorUi::drawFoldArrow;
using ofxOceanodeTimelineEditorUi::foldButton;
using ofxOceanodeTimelineEditorUi::labelTextColor;
}

ofxOceanodeTimelineController::ofxOceanodeTimelineController(std::shared_ptr<ofxOceanodeContainer> _container)
: ofxOceanodeBaseController("Timeline"), container(std::move(_container)) {
    // Run before ofxImGui's mouse-capture filter, which can consume OS drops.
    fileDropListener = ofEvents().fileDragEvent.newListener(
        [this](ofDragInfo& info) { filesDropped(info); }, OF_EVENT_ORDER_BEFORE_APP - 1);
}

void ofxOceanodeTimelineController::bindNativeFileDrops() {
#ifdef TARGET_GLFW_WINDOW
    const auto* backend = ImGui::GetIO().BackendPlatformName;
    if(backend == nullptr || std::strstr(backend, "glfw") == nullptr) return;
    auto* window = static_cast<GLFWwindow*>(ImGui::GetWindowViewport()->PlatformHandle);
    if(window == nativeFileDropWindow) return;
    nativeFileDropBinding.reset();
    nativeFileDropWindow = window;
    if(window == nullptr) return;
    auto result = nativeDropWindows.emplace(window, NativeDropWindow{});
    auto& binding = result.first->second;
    if(result.second) {
        binding.context = ImGui::GetCurrentContext();
        binding.previous = glfwSetDropCallback(window, nativeAudioDrop);
#ifdef TARGET_OSX
        observeCocoaDrag(window, binding);
#endif
    }
    binding.targets[this] = [this](const std::vector<std::string>& files, float x, float y) {
        queueAudioDrop(files, x, y);
    };
    nativeFileDropBinding = std::shared_ptr<void>(this, [window](void* owner) {
        const auto entry = nativeDropWindows.find(window);
        if(entry == nativeDropWindows.end()) return;
        entry->second.targets.erase(owner);
        if(entry->second.targets.empty()) {
            if(dropWindowExists(window, entry->second.context))
                glfwSetDropCallback(window, entry->second.previous);
            nativeDropWindows.erase(entry);
        }
    });
#endif
}

void ofxOceanodeTimelineController::filesDropped(ofDragInfo& info) {
#ifdef TARGET_GLFW_WINDOW
    if(forwardingNativeDrop) return;
#endif
    if(ImGui::GetCurrentContext() == nullptr || !fileDropMainViewport) return;
    const auto origin = ImGui::GetMainViewport()->Pos;
    std::vector<std::string> files;
    for(const auto& file : info.files) files.push_back(file.string());
    queueAudioDrop(files, info.position.x + origin.x, info.position.y + origin.y);
}

// Dropped and browsed audio files; Wave clips from files; splits.
#include "ofxOceanodeTimelineControllerAudioFiles.inl"

double ofxOceanodeTimelineController::getContentEndBeat(const ofxOceanodeTimelineManager& timeline) const {
    // The timeline has no length of its own: it ends one content span past
    // its last clip, so there is always empty room to grow into. This is the
    // same span the widest zoom shows. An empty timeline counts as four bars.
    double lastClipBeat = 0.0;
    for(const auto& track : scope(timeline).tracks)
        for(const auto& clip : track.clips) lastClipBeat = std::max(lastClipBeat, clip.startBeat + clip.durationBeats);
    if(lastClipBeat <= 0.0) lastClipBeat = timeline.beatsPerBarOf(scope(timeline)) * 4.0;
    double endBeat = 2.0 * lastClipBeat;
    double loopStartBeat = 0.0, loopEndBeat = 0.0;
    if(shownLoop(timeline, loopStartBeat, loopEndBeat)) endBeat = std::max(endBeat, loopEndBeat);
    if(const auto* lane = shownBpmLane(timeline))
        for(const auto& point : *lane) endBeat = std::max(endBeat, point.beat);
    return endBeat;
}

ofxOceanodeTimelineEditorView ofxOceanodeTimelineController::editorView(
    const ofxOceanodeTimelineManager& timeline, float fallbackBpm, double endBeat) const {
    // A row of an unfolded macro timeline draws its own beats where they play.
    if(rowScope != nullptr)
        return {timeline, fallbackBpm, endBeat, snapEnabled, effectiveRulerSnapBeats, rowScope->map.offset, rowScope->map.ratio};
    return {timeline, fallbackBpm, endBeat, snapEnabled, effectiveRulerSnapBeats};
}

double ofxOceanodeTimelineController::snapBeat(double beat) const {
    return ofxOceanodeTimelineEditorView::snapBeat(beat, snapEnabled, effectiveRulerSnapBeats);
}

int ofxOceanodeTimelineController::rightEdgeToolWith(bool shift, bool command) const {
    if(!shift && !command) return endEditTool;
    // Shift is Trim's key and Cmd Stretch's (Shift wins when both are held).
    // The key of the selected tool would do what a plain drag already does:
    // it holds Repeat, the tool that key-less drag gave up.
    const int held = shift ? 1 : 2;
    return held == endEditTool ? 0 : held;
}

ofxOceanodeTimelineController::ClipDragMode ofxOceanodeTimelineController::rightEdgeDragMode() const {
    // On macOS Cmd is the second modifier. Ctrl is reserved by the
    // canvas/ImGui interaction layer and can turn a drag into a
    // context-menu gesture. ImGui deliberately maps macOS Cmd to its logical
    // Ctrl modifier (and physical Ctrl to Super). Using KeySuper here was
    // why Cmd+drag never selected Stretch.
    const auto& io = ImGui::GetIO();
    const bool commandDown = io.KeyCtrl || (io.KeyMods & ImGuiMod_Ctrl) != 0;
    // (Every kind of track, audio included: the three tools are the same.)
    const int tool = rightEdgeToolWith(io.KeyShift, commandDown);
    return tool == 1 ? ClipDragMode::Resize
         : tool == 2 ? ClipDragMode::Stretch : ClipDragMode::Repeat;
}

ofxOceanodeTimelineController::ClipDragMode ofxOceanodeTimelineController::leftEdgeDragMode() const {
    const auto& io = ImGui::GetIO();
    const bool commandDown = io.KeyCtrl || (io.KeyMods & ImGuiMod_Ctrl) != 0;
    // The same tool and keys as the right edge, mirrored: the end stays.
    const int tool = rightEdgeToolWith(io.KeyShift, commandDown);
    return tool == 1 ? ClipDragMode::TrimStart
         : tool == 2 ? ClipDragMode::StretchStart : ClipDragMode::RepeatStart;
}

// How far left a drag of a clip's start can take it: beat 0, or for a Wave
// clip's Trim where its file starts (a Trim shows no more than there is).
static double clipStartLowestBeat(const ofxOceanodeTimelineTrack* track, const ofxOceanodeTimelineClip& clip, bool repeat) {
    if(repeat || track == nullptr || !track->isWaveTrack || ofxOceanodeTimelineClipTime::showsRepeats(clip)) return 0.0;
    double before = clip.waveSourceStartBeat;
    if(clip.waveReverse) {
        if(!(clip.waveFileDurationBeats > 0.0)) return 0.0;
        before = clip.waveFileDurationBeats - clip.waveSourceStartBeat - clip.contentDurationBeats;
    }
    return std::max(0.0, clip.startBeat - std::max(0.0, before) * ofxOceanodeTimelineClipTime::effectiveStretch(clip));
}

ofxOceanodeTimelineController::ClipDragMode ofxOceanodeTimelineController::edgeDragShownFor(ClipDragMode mode,
                                                                                            const ofxOceanodeTimelineClip* clip) {
    if(clip == nullptr || !ofxOceanodeTimelineClipTime::showsRepeats(*clip)) return mode;
    return mode == ClipDragMode::Resize ? ClipDragMode::Repeat
         : mode == ClipDragMode::TrimStart ? ClipDragMode::RepeatStart : mode;
}

void ofxOceanodeTimelineController::showEdgeCursor(ClipDragMode mode) const {
    if(mode != ClipDragMode::Resize && mode != ClipDragMode::TrimStart && mode != ClipDragMode::StretchStart &&
       mode != ClipDragMode::Stretch && mode != ClipDragMode::Repeat && mode != ClipDragMode::RepeatStart) return;
    // The system's resize arrow cannot tell the three apart, so each is drawn
    // in its place: the clip's edge with arrows either side, a bracket round
    // the clip for trim, a spring for stretch, a loop for repeat.
    ImGui::SetMouseCursor(ImGuiMouseCursor_None);
    auto* dl = ImGui::GetForegroundDrawList();
    const ImVec2 p = ImGui::GetIO().MousePos;
    const bool trim = mode == ClipDragMode::Resize || mode == ClipDragMode::TrimStart;
    // Which side the clip is on: left of a right edge, right of a left one.
    const float clipSide = mode == ClipDragMode::TrimStart ? 1.0f : -1.0f;
    for(int pass = 0; pass < 2; ++pass) {
        const ImU32 color = pass == 0 ? IM_COL32(0, 0, 0, 220) : IM_COL32(255, 255, 255, 255);
        const float thickness = pass == 0 ? 3.5f : 1.5f;
        auto line = [&](float ax, float ay, float bx, float by) {
            dl->AddLine(ImVec2(p.x + ax, p.y + ay), ImVec2(p.x + bx, p.y + by), color, thickness);
        };
        line(0.0f, -9.0f, 0.0f, 9.0f);
        if(trim) {
            line(0.0f, -9.0f, 4.0f * clipSide, -9.0f);
            line(0.0f, 9.0f, 4.0f * clipSide, 9.0f);
        }
        for(const float side : {-1.0f, 1.0f}) {
            const float tip = 11.0f * side;
            if(mode == ClipDragMode::Stretch || mode == ClipDragMode::StretchStart) {
                // A spring from the edge to the arrowhead.
                float x = 2.5f * side;
                for(int i = 0; i < 4; ++i) {
                    const float next = x + 1.6f * side;
                    line(x, i == 0 ? 0.0f : (i % 2 ? -2.5f : 2.5f), next, i == 3 ? 0.0f : (i % 2 ? 2.5f : -2.5f));
                    x = next;
                }
                line(x, 0.0f, tip, 0.0f);
            } else {
                line(2.5f * side, 0.0f, tip, 0.0f);
            }
            line(tip, 0.0f, tip - 3.0f * side, -3.0f);
            line(tip, 0.0f, tip - 3.0f * side, 3.0f);
        }
        if(mode == ClipDragMode::Repeat || mode == ClipDragMode::RepeatStart) {
            // A loop arrow above the arrow that points away from the clip.
            const ImVec2 center(p.x + (mode == ClipDragMode::RepeatStart ? -8.0f : 8.0f), p.y - 8.0f);
            dl->PathArcTo(center, 3.5f, -IM_PI * 0.35f, IM_PI * 1.25f, 12);
            dl->PathStroke(color, 0, thickness);
            const ImVec2 end(center.x + 3.5f * std::cos(-IM_PI * 0.35f), center.y + 3.5f * std::sin(-IM_PI * 0.35f));
            dl->AddLine(end, ImVec2(end.x - 3.0f, end.y - 0.5f), color, thickness);
            dl->AddLine(end, ImVec2(end.x + 0.5f, end.y + 3.0f), color, thickness);
        }
    }
}

double ofxOceanodeTimelineController::editIncrement() const {
    return effectiveRulerSnapBeats > 0.0 ? effectiveRulerSnapBeats : 1.0 / kPPQ;
}

double ofxOceanodeTimelineController::displayGridBeats() const {
    return effectiveRulerSnapBeats > 0.0 ? effectiveRulerSnapBeats : 1.0;
}

float ofxOceanodeTimelineController::beatToPixels(const ofxOceanodeTimelineManager& timeline,
                                                  double beat, float fallbackBpm) const {
    return editorView(timeline, fallbackBpm, 1.0).beatToPixels(beat);
}

double ofxOceanodeTimelineController::pixelsToBeat(const ofxOceanodeTimelineManager& timeline,
                                                   float pixels, float fallbackBpm,
                                                   double endBeatHint) const {
    return editorView(timeline, fallbackBpm, endBeatHint).pixelsToBeat(pixels);
}

// Shared by every place a binding's blend mode can be changed: the
// per-binding row's own context menu, and the track-header menu (so the
// mode is reachable even while the track is collapsed and that row isn't
// drawn at all).
void ofxOceanodeTimelineController::drawBlendModeOptions(ofxOceanodeTimelineManager& timeline,
                                                         const std::string& trackId,
                                                         const ofxOceanodeTimelineParameterBinding& binding) {
    struct BlendModeOption {
        ofxOceanodeTimelineAutomationMode mode;
        const char* label;
        const char* hint;
    };
    static const BlendModeOption options[] = {
        {ofxOceanodeTimelineAutomationMode::Replace, "Replace",
         "Overrides any other binding driving this parameter"},
        {ofxOceanodeTimelineAutomationMode::Add, "Add",
         "Adds this binding's value to whatever else drives this parameter"},
        {ofxOceanodeTimelineAutomationMode::Multiply, "Multiply",
         "Multiplies this binding's value with whatever else drives this parameter"},
        {ofxOceanodeTimelineAutomationMode::Min, "Min",
         "Keeps the lowest value among all contributors"},
        {ofxOceanodeTimelineAutomationMode::Max, "Max",
         "Keeps the highest value among all contributors"},
    };
    for(const auto& option : options) {
        if(ImGui::MenuItem(option.label, nullptr, binding.mode == option.mode))
            timeline.setBindingMode(scope(timeline), trackId, binding.id, option.mode);
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s", option.hint);
    }
    ImGui::Separator();
    // Add/Multiply/Min/Max have no natural ceiling of their own -- several
    // bindings combining onto one parameter can drive it past its min/max
    // even though each contributor individually stayed in range. This lives
    // right below the blend modes because it's only ever relevant once one
    // of those non-Replace modes is actually in play. It only takes effect
    // via this parameter's first (non-bypassed) binding, the same one whose
    // value type/default already act as the shared source of truth for it.
    const ofxOceanodeTimelineParameterBinding* authoritative = nullptr;
    std::string authoritativeTrack;
    for(const auto& track : scope(timeline).tracks) {
        for(const auto& candidate : track.bindings) {
            if(candidate.parameterPath == binding.parameterPath && !candidate.bypass && authoritative == nullptr) {
                authoritative = &candidate;
                authoritativeTrack = track.id;
            }
        }
    }
    if(ImGui::MenuItem("Clamp final output to parameter range", nullptr,
                      authoritative != nullptr && authoritative->clampToParameterRange, authoritative != nullptr))
        timeline.setBindingClamp(scope(timeline), authoritativeTrack, authoritative->id, !authoritative->clampToParameterRange);
    if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Applies once to the final combined output, across all tracks driving this parameter.");
    ImGui::TextWrapped("Within a clip: this mode combines lanes. Overlapping clips: latest start wins. Across tracks: this mode combines the track's contribution with earlier tracks; the first contribution is the base.");
}

const std::vector<std::string>& ofxOceanodeTimelineController::patchTargetPaths() const {
    return patchTargets().paths;
}

const ofxOceanodeTimelineController::PatchTargetPaths& ofxOceanodeTimelineController::patchTargets() const {
    // What the timeline being edited can drive: the parameters of its own
    // canvas. For the main timeline that is the patch; for a macro's
    // timeline (shown on its own, or unfolded under a macro track) the nodes
    // inside that macro, then those of each canvas above it: targets outside
    // the macro, which the canvas they live in saves, never the macro.
    const auto& timeline = container->getTimelineManager();
    auto canvases = timeline.targetCanvases(scope(timeline));
    if(canvases.empty()) canvases.push_back(container.get());
    ofxOceanodeContainer* canvas = canvases.front();
    auto& cache = patchTargetPathsCache[canvas];
    // Walking every parameter of the canvas is too much for every frame an
    // editor is open. Reuse the list while the canvas has the same nodes with
    // the same parameter counts (cheap to check), and at most for two seconds
    // (renames, flags).
    const uint64_t now = ofGetElapsedTimeMillis();
    uint64_t fingerprint = 1469598103934665603ULL;
    for(auto* level : canvases) for(auto* node : level->getAllModules()) {
        fingerprint = (fingerprint ^ static_cast<uint64_t>(reinterpret_cast<uintptr_t>(node))) * 1099511628211ULL;
        if(node != nullptr) fingerprint = (fingerprint ^ node->getParameters().size()) * 1099511628211ULL;
    }
    if(cache.valid && fingerprint == cache.fingerprint && now - cache.time < 2000) return cache;
    cache.paths.clear();
    cache.groups.clear();
    for(auto* level : canvases) {
        std::set<std::string> paths;
        for(auto* node : level->getAllModules()) {
            if(node == nullptr) continue;
            for(auto& entry : node->getParameters()) {
                auto parameter = std::dynamic_pointer_cast<ofxOceanodeAbstractParameter>(entry);
                // (Paths from the patch's root, as bindClipTarget looks them up:
                // a macro's parameters carry its canvas in front.)
                if(parameter && timeline.isStepLaneCompatible(*parameter) &&
                   !(parameter->getFlags() & ofxOceanodeParameterFlags_ReadOnly))
                    paths.insert(container->getTimelineParameterPath(*parameter));
            }
        }
        // A heading per canvas, saying who saves a target taken from it.
        if(canvases.size() > 1 && !paths.empty()) {
            const std::string heading = level == canvas
                ? "Inside " + timeline.getMacroSequenceLabel(*level) + "  (saved with the macro)"
                : level == container.get() ? std::string("Main canvas  (saved with the project)")
                : timeline.getMacroSequenceLabel(*level) + "  (saved with that macro)";
            cache.groups.emplace_back(cache.paths.size(), heading);
        }
        cache.paths.insert(cache.paths.end(), paths.begin(), paths.end());
    }
    cache.time = now;
    cache.fingerprint = fingerprint;
    cache.valid = true;
    // Lists kept for canvases that are gone are dropped now and then.
    if(patchTargetPathsCache.size() > 16) {
        for(auto kept = patchTargetPathsCache.begin(); kept != patchTargetPathsCache.end();)
            kept = kept->first != canvas && now - kept->second.time > 10000 ? patchTargetPathsCache.erase(kept) : std::next(kept);
    }
    return cache;
}

void ofxOceanodeTimelineController::beginHistoryGesture(ofxOceanodeTimelineManager& timeline) {
    // This also runs before other windows, so parameter-menu actions such as
    // Add to Timeline are captured even while the timeline window is hidden.
    const auto& io = ImGui::GetIO();
    const bool historyKey = (io.KeyCtrl || io.KeySuper) && ImGui::IsKeyPressed(ImGuiKey_Z, false);
    if(!historyKey && (ImGui::IsMouseClicked(0) || ImGui::IsMouseClicked(1) ||
       ImGui::IsAnyItemActive() || ImGui::IsKeyPressed(ImGuiKey_Delete, false) ||
       ImGui::IsKeyPressed(ImGuiKey_Backspace, false) || ImGui::IsKeyPressed(ImGuiKey_S, false) ||
       ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) ||
       ImGui::IsKeyPressed(ImGuiKey_G, false) || ImGui::IsKeyPressed(ImGuiKey_M, false) ||
       ((io.KeyCtrl || io.KeySuper) && (ImGui::IsKeyPressed(ImGuiKey_V, false) || ImGui::IsKeyPressed(ImGuiKey_X, false) ||
                                       ImGui::IsKeyPressed(ImGuiKey_D, false))))) {
        // The global transport's settings, and each timeline open in the
        // editor or unfolded in it (each keeps its own history).
        timeline.beginGlobalEdit();
        for(auto* sequence : historySequences(timeline)) timeline.beginTimelineEdit(*sequence);
    }
}

std::vector<ofxOceanodeTimelineSequence*> ofxOceanodeTimelineController::historySequences(
    ofxOceanodeTimelineManager& timeline) const {
    std::vector<ofxOceanodeTimelineSequence*> sequences;
    auto add = [&](ofxOceanodeTimelineSequence* sequence) {
        if(sequence == nullptr || !timeline.isLiveSequence(*sequence)) return;
        if(std::find(sequences.begin(), sequences.end(), sequence) == sequences.end()) sequences.push_back(sequence);
    };
    add(shownSequence);
    add(editorRowScope.sequence);
    for(auto* sequence : unfoldedSequences) add(sequence);
    return sequences;
}

void ofxOceanodeTimelineController::finishHistoryGesture(ofxOceanodeTimelineManager& timeline) {
    if(!ImGui::IsMouseDown(0) && !ImGui::IsMouseDown(1) && !ImGui::IsAnyItemActive() &&
       !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) {
        // Which timeline each recorded step went to, so undo steps the last edited one.
        auto recorded = [&](ofxOceanodeTimelineSequence& sequence) {
            undoOrder.push_back(&sequence);
            redoOrder.clear();
            if(undoOrder.size() > 400) undoOrder.erase(undoOrder.begin());
        };
        // (nullptr in the order: the global transport's settings.)
        if(timeline.endGlobalEdit()) { undoOrder.push_back(nullptr); redoOrder.clear(); }
        for(auto* sequence : historySequences(timeline))
            if(timeline.endTimelineEdit(*sequence)) recorded(*sequence);
        // And an edit begun on a timeline the editor doesn't show (a take
        // recorded there, a box baked into its Harmony track): left open, it
        // would swallow every later edit there into one step.
        for(auto& [ref, sequence] : timeline.allTimelineSequences())
            if(sequence != nullptr && timeline.timelineEditOpen(*sequence) && timeline.endTimelineEdit(*sequence)) recorded(*sequence);
    }
}

void ofxOceanodeTimelineController::restoreHistory(ofxOceanodeTimelineManager& timeline, bool redo) {
    // Undo steps what was edited last: a timeline (the one the editor
    // shows, or one unfolded in it: each keeps its own history) or the
    // global transport's settings (nullptr in the order). Without a record,
    // the timeline shown, else the global settings.
    auto& from = redo ? redoOrder : undoOrder;
    auto& to = redo ? undoOrder : redoOrder;
    while(!from.empty() && from.back() != nullptr && !timeline.isLiveSequence(*from.back())) from.pop_back();
    ofxOceanodeTimelineSequence* target = from.empty() ? shownSequence : from.back();
    auto step = [&](ofxOceanodeTimelineSequence* sequence) {
        if(sequence == nullptr) return redo ? timeline.redoGlobalEdit() : timeline.undoGlobalEdit();
        return redo ? timeline.redoTimelineEdit(*sequence) : timeline.undoTimelineEdit(*sequence);
    };
    bool restored = step(target);
    if(!restored && from.empty() && target != nullptr) { target = nullptr; restored = step(nullptr); }
    if(!from.empty()) {
        from.pop_back();
        if(restored) to.push_back(target);
    }
    if(!restored) return;
    // Every editor may retain indices into the content that was replaced.
    // Keep the open clip but discard selections and unfinished gestures.
    innerDrag = {};
    laneEditors = {};
    bpmEditor = {};
    waveVolumeEditor = {};
    selectedClips.clear();
    selectedTracks.clear();
    clipDragMode = ClipDragMode::None;
    groupDragSnapshot.clear();
    markerDragId.clear();
    trackMarkerDragUid = -1;
    trackMarkerEditUid = -1;
    trackMarkerSelection.clear();
    trackMarkerRemoveUids.clear();
    requestNewTrackMarker = false;
    loopDragMode = LoopDragMode::None;
    pendingJump = false;
}

void ofxOceanodeTimelineController::resetEditorForPattern() {
    innerDrag = {};
    laneEditors = {};
    bpmEditor = {};
    waveVolumeEditor = {};
    selectedClips.clear();
    clipSelectAnchor = {};
    clipRangeSelectTo = {};
    clipDragMode = ClipDragMode::None;
    clipDragCommitted = false;
    groupDragSnapshot.clear();
    draggingClipId.clear();
}

void ofxOceanodeTimelineController::resetEditorForScope() {
    // Ids of tracks, clips and lanes belong to one sequence: nothing the
    // editor holds may carry over to another.
    laneEditors = {};
    bpmEditor = {};
    waveVolumeEditor = {};
    selectedClips.clear();
    selectedTracks.clear();
    clipSelectAnchor = {};
    clipRangeSelectTo = {};
    trackSelectAnchor.clear();
    clipDragMode = ClipDragMode::None;
    clipDragCommitted = false;
    draggingTrackId.clear();
    draggingClipId.clear();
    groupDragSnapshot.clear();
    trackHeaderDragId.clear();
    trackHeaderDragging = false;
    trackHeaderDragKeptSelection = false;
    markerDragId.clear();
    trackMarkerDragUid = -1;
    trackMarkerEditUid = -1;
    trackMarkerSelection.clear();
    trackMarkerRemoveUids.clear();
    requestNewTrackMarker = false;
    loopDragMode = LoopDragMode::None;
    pendingJump = false;
    editorState.clipEditorOpen = false;
    editorState.openTrackIds.clear();
    editorState.lastClipForTrack.clear();
    editorState.editorTrackId.clear();
    editorState.editorClipId.clear();
    editorState.editorLaneId.clear();
    editorRowScope = {};
    innerOpenRows.clear();
    innerDrag = {};
    innerMenuTrackId.clear();
    innerMenuClipId.clear();
}

void ofxOceanodeTimelineController::expandClipLanes(const ofxOceanodeTimelineTrack& track, const std::string& clipId) {
    for(const auto& clip : track.clips) {
        const bool expand = clip.id == clipId;
        for(const auto& lane : clip.lanes) {
            if(expand) editorState.collapsedLaneIds.erase(lane.id);
            else editorState.collapsedLaneIds.insert(lane.id);
        }
    }
}

void ofxOceanodeTimelineController::openInnerClipEditor(const RowScope& at, const std::string& trackId,
                                                        const std::string& clipId, const std::string& laneId) {
    editorRowScope = at;
    editorRowTrackId = trackId;
    editorRowClipId = clipId;
    editorRowOpenedFrame = ImGui::GetFrameCount();
    editorState.editorTrackId = trackId;
    editorState.editorClipId = clipId;
    editorState.editorLaneId = laneId;
    editorState.clipEditorOpen = true;
    editorAnchorBindingId.clear();
    laneEditors.clearSelection();
    if(at.sequence != nullptr) {
        // (Which of its lanes are folded is that timeline's own state.)
        const InnerLaneState laneState(*this, at.sequence);
        for(const auto& track : at.sequence->tracks)
            if(track.id == trackId) { expandClipLanes(track, clipId); break; }
    }
}

void ofxOceanodeTimelineController::enterMacroScope(ofxOceanodeTimelineManager& timeline,
                                                    ofxOceanodeContainer& macroContainer) {
    showCanvas(timeline, timeline.canvasIdOf(macroContainer));
}

void ofxOceanodeTimelineController::showCanvas(ofxOceanodeTimelineManager& timeline, const std::string& canvas) {
    const auto refs = timeline.timelinesOfCanvas(canvas);
    if(!refs.empty()) { enterTimelineScope(timeline, refs.front()); return; }
    if(timeline.canvasContainer(canvas) == nullptr) return;
    setShown(timeline, {canvas, std::string()}, nullptr); // its empty state
}

void ofxOceanodeTimelineController::dropDeadScopes(ofxOceanodeTimelineManager& timeline) {
    // The shown timeline, gone: its canvas (its first timeline, or none);
    // a macro of the breadcrumb, gone: the canvas above it.
    for(size_t depth = 0; depth < scopes.size(); ++depth) {
        auto* container = scopes[depth].container;
        if(container != nullptr && timeline.canvasContainer(container->getCanvasID()) == container) continue;
        leaveScopesTo(depth);
        break;
    }
    if(shownSequence != nullptr && !timeline.isLiveSequence(*shownSequence)) showCanvas(timeline, shownRef.canvas);
    else if(shownSequence == nullptr && !shownRef.timeline.empty()) showCanvas(timeline, shownRef.canvas);
    if(editorRowScope.sequence != nullptr && !timeline.isLiveSequence(*editorRowScope.sequence)) {
        editorRowScope = {};
        if(innerEditorOpen()) editorState.clipEditorOpen = false;
    }
}

void ofxOceanodeTimelineController::leaveScopesTo(size_t depth) {
    if(depth >= scopes.size()) return;
    // The canvas at that depth of the breadcrumb (the main canvas at 0).
    const std::string canvas = depth == 0 ? std::string() : scopes[depth - 1].container->getCanvasID();
    scopes.resize(depth);
    shownRef = {canvas, std::string()};
    shownSequence = nullptr;
    pendingCanvasToShow = canvas;
    pendingCanvasShowRequested = true;
    resetEditorForScope();
}

void ofxOceanodeTimelineController::drawTrackArrangeMenu(ofxOceanodeTimelineManager& timeline,
                                                         const ofxOceanodeTimelineTrack& track) {
    const auto& arrangement = scope(timeline);
    auto placeAmongSiblings = [&](const ofxOceanodeTimelineTrack& of, size_t& index, size_t& count) {
        index = 0; count = 0;
        for(const auto& other : scope(timeline).tracks) {
            if(other.parentId != of.parentId) continue;
            if(other.id == of.id) index = count;
            ++count;
        }
    };
    size_t index = 0, siblings = 0;
    placeAmongSiblings(track, index, siblings);
    if(ImGui::MenuItem("Move up", nullptr, false, index > 0))
        trackMoveRequests.push_back({track.id, track.parentId, index - 1});
    if(ImGui::MenuItem("Move down", nullptr, false, index + 1 < siblings))
        trackMoveRequests.push_back({track.id, track.parentId, index + 1});
    const bool anyFolder = std::any_of(scope(timeline).tracks.begin(), scope(timeline).tracks.end(), [&](const auto& other) {
        return other.isFolder && other.id != track.parentId && !arrangement.isWithin(other.id, track.id);
    });
    if(ImGui::BeginMenu("Move to folder", anyFolder)) {
        for(const auto& folder : scope(timeline).tracks) {
            // Not into itself, anything inside it, or where it already is.
            if(!folder.isFolder || folder.id == track.parentId || arrangement.isWithin(folder.id, track.id)) continue;
            const std::string label = std::string(static_cast<size_t>(arrangement.depthOf(folder)) * 2, ' ') + folder.name + "##" + folder.id;
            if(ImGui::MenuItem(label.c_str()))
                trackMoveRequests.push_back({track.id, folder.id, std::numeric_limits<size_t>::max()});
        }
        ImGui::EndMenu();
    }
    if(const auto* folder = arrangement.parentOf(track)) {
        if(ImGui::MenuItem("Move out of folder")) {
            size_t folderIndex = 0, folderSiblings = 0;
            placeAmongSiblings(*folder, folderIndex, folderSiblings);
            trackMoveRequests.push_back({track.id, folder->parentId, folderIndex + 1});
        }
    }
}

void ofxOceanodeTimelineController::drawSynthNavigation(ofxOceanodeTimelineManager& timeline,
                                                       const ofxOceanodeTimelineTrack& track,
                                                       const ofxOceanodeTimelineClip* clip) {
    std::set<std::string> bindingIds;
    if(clip == nullptr) {
        for(const auto& binding : track.bindings) bindingIds.insert(binding.id);
    } else {
        for(const auto& lane : clip->lanes) {
            bindingIds.insert(lane.bindingIds.begin(), lane.bindingIds.end());
            bindingIds.insert(lane.pianoPitchBindingId);
            bindingIds.insert(lane.pianoGateBindingId);
            bindingIds.insert(lane.pianoVelocityBindingId);
        }
    }
    struct SynthTarget { ofxOceanodeNodeModel* model; ofxOceanodeAbstractParameter* parameter; };
    std::vector<SynthTarget> targets;
    for(const auto& id : bindingIds) {
        const auto* binding = timeline.getBinding(scope(timeline), track.id, id);
        auto* parameter = binding == nullptr ? nullptr : timeline.resolverFor(scope(timeline)).find(binding->parameterPath);
        auto* model = parameter == nullptr ? nullptr : parameter->getNodeModel();
        ofxOceanodeTimelineInstrument instrument;
        if(model == nullptr || !model->getTimelineInstrument(instrument)) continue;
        if(std::none_of(targets.begin(), targets.end(), [&](const auto& target) { return target.model == model; }))
            targets.push_back({model, parameter});
    }
    if(targets.empty()) return;
    contextMenuSection("Synth");
    auto show = [&](const SynthTarget& target, bool window) {
        if(window) {
            target.model->showNodeWindow();
            pendingSynthWindowFocus = target.model->getWindowTitle();
            pendingSynthWindowFocusFrames = pendingSynthWindowFocus.empty() ? 0 : 30;
        } else container->showParameterInCanvas(*target.parameter);
    };
    for(bool window : {true, false}) {
        const char* label = window ? "Show synth in window" : "Show synth in canvas";
        if(targets.size() == 1) {
            const auto& target = targets.front();
            if(ImGui::MenuItem(label, nullptr, false, !window || target.model->canShowNodeWindow())) show(target, window);
        } else if(ImGui::BeginMenu(label)) {
            for(size_t i = 0; i < targets.size(); ++i) {
                const auto& target = targets[i];
                ImGui::PushID(static_cast<int>(i));
                if(ImGui::MenuItem(target.model->getParameterGroup().getName().c_str(), nullptr, false,
                                   !window || target.model->canShowNodeWindow())) show(target, window);
                ImGui::PopID();
            }
            ImGui::EndMenu();
        }
    }
}

void ofxOceanodeTimelineController::drawBeforeWindows() {
    {
        // Content the composition assistant replaced (notes, rows, clips):
        // before anything of this frame reads it (the floating piano roll and
        // drum grid are drawn from here), this editor forgets the indices and
        // gestures it held into it, as after an undo.
        static std::map<const ofxOceanodeTimelineController*, uint64_t> contentSeen;   // per window
        auto& seen = contentSeen[this];
        if(seen != ofxOceanodeTimelineAssistant::contentSerial()) {
            seen = ofxOceanodeTimelineAssistant::contentSerial();
            innerDrag = {};
            laneEditors = {};
            clipDragMode = ClipDragMode::None;
            groupDragSnapshot.clear();
        }
    }
    // Like MixerPro, wait for a newly opened synth to draw, then bring its tab forward.
    if(pendingSynthWindowFocusFrames > 0) {
        if(ImGui::FindWindowByName(pendingSynthWindowFocus.c_str())) {
            ImGui::SetWindowFocus(pendingSynthWindowFocus.c_str());
            pendingSynthWindowFocusFrames = 0;
        } else if(--pendingSynthWindowFocusFrames == 0) pendingSynthWindowFocus.clear();
    }
    if(container != nullptr) {
        auto& timeline = container->getTimelineManager();
        dropDeadScopes(timeline); // before any read of a scope's sequence
        // (The floating piano roll is the lane in focus while it is open.)
        laneEditors.updateMonitoring(timeline, editorSequence(timeline),
                                     pianoWindowOpen ? pianoWindowLaneId
                                     : editorState.clipEditorOpen ? editorState.editorLaneId : "");
        // The piano roll window: a window of its own, drawn whatever this
        // editor's window shows (it may be a tab beside it). Every editor's.
        // Its edits are this editor's undo steps: the gesture opens and
        // closes around it too (the timeline's draw may not run: a hidden tab).
        if(pianoWindowOpen) beginHistoryGesture(timeline);
        // The playhead as it is now, from the shown timeline's transport (the
        // timeline's window may be a hidden tab: nothing it last knew is current).
        // Wrapped in the timeline's loop as its window shows it (the transport's
        // own position runs on past the loop's end after the first pass).
        double playhead = pianoWindowBeat;
        if(pianoWindowOpen) {
            double shown = 0.0;
            if(timeline.timelinePlayheadBeat(scopeRef(), shown)) playhead = shown;
        }
        drawPianoRollWindow(timeline, pianoWindowEndBeat, playhead);
        if(pianoWindowOpen) finishHistoryGesture(timeline);
    }
    if(secondary() || container == nullptr) return;
    auto& timeline = container->getTimelineManager();
    // A window asked for (new, or to bring forward): focused once it has
    // drawn. Not while a dialog is open (a request's, such as Add to
    // Timeline: focusing a window closes the popups): once it is done.
    if(pendingWindowFocusFrames > 0 && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) {
        if(ImGui::FindWindowByName(pendingWindowFocus.c_str())) {
            ImGui::SetWindowFocus(pendingWindowFocus.c_str());
            pendingWindowFocusFrames = 0;
        } else if(--pendingWindowFocusFrames == 0) pendingWindowFocus.clear();
    }
    // "Edit Timeline" from a macro's node menu, a timeline to show after
    // "Add to Timeline": the window showing it comes forward, else one opens.
    if(auto* macro = timeline.consumeMacroScopeRequest()) {
        if(drawnAsEditor()) enterMacroScope(timeline, *macro);
        else {
            const std::string canvas = timeline.canvasIdOf(*macro);
            const auto refs = timeline.timelinesOfCanvas(canvas);
            showTimelineInWindow(timeline, refs.empty() ? ofxOceanodeTimelineManager::TimelineRef{canvas, std::string()} : refs.front());
        }
    }
    ofxOceanodeTimelineManager::TimelineRef requested;
    if(timeline.consumeTimelineScopeRequest(requested)) {
        if(drawnAsEditor()) { pendingScope = requested; pendingScopeRequested = true; }
        else showTimelineInWindow(timeline, requested);
    }
    requestTaker(timeline).drawPendingTrackPopup();
    // The timeline windows, each an editor of its own.
    for(auto& [id, editor] : windowEditors) editor->drawBeforeWindows();
    drawTimelineWindows();
}

// draw()'s work after the track rows: gestures across rows, and deferred edits.
#include "ofxOceanodeTimelineControllerRowEdits.inl"
#include "ofxOceanodeTimelineControllerClipDrags.inl"

void ofxOceanodeTimelineController::draw() {
    if(container == nullptr) return;
    editorScreenValid = false;
    editorScreenSpans.clear();
    auto& timeline = container->getTimelineManager();
    lastTimelineDrawFrame = ImGui::GetFrameCount();
    {
        // The composition assistant's context: the selection of the Timeline
        // window last focused (Assistant/ofxOceanodeTimelineAssistantSelection.h).
        auto& published = ofxOceanodeTimelineAssistant::publishedSelection();
        const auto ref = ofxOceanodeTimelineManager::normalizedRef(scopeRef());
        if(ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) || !published.valid || published.ref == ref) {
            published.ref = ref;
            published.valid = timeline.findTimeline(ref) != nullptr;
            published.trackIds = selectedTracks;
            published.clips = selectedClips;
        }
        // What the assistant changed: its undo steps join this window's undo
        // order (Cmd+Z reaches them), and editors forget indices into content it replaced.
        auto& steps = ofxOceanodeTimelineAssistant::recordedSteps();
        // (A step of a timeline deleted since is dropped: its address may be another's by now.)
        const auto liveTimelines = steps.empty() ? decltype(timeline.allTimelineSequences()){} : timeline.allTimelineSequences();
        auto stillThere = [&](const ofxOceanodeTimelineSequence* step) {
            return std::any_of(liveTimelines.begin(), liveTimelines.end(), [&](const auto& entry) { return entry.second == step; });
        };
        for(auto it = steps.begin(); it != steps.end();) {
            if(*it != nullptr && !stillThere(*it)) { it = steps.erase(it); continue; }
            if(*it != nullptr && *it != shownSequence) { ++it; continue; }
            undoOrder.push_back(const_cast<ofxOceanodeTimelineSequence*>(*it));
            redoOrder.clear();
            it = steps.erase(it);
        }
    }
    // The edit lock (the toolbar's padlock): clips, curves, tracks and
    // markers are read-only; transport, loop, scrolling and zoom are not.
    const bool editLocked = timeline.isEditLocked();
    // A horizontal swipe would also make ImGui scroll this whole window
    // sideways; only the clips area moves (handled further down), so the
    // window holds the horizontal wheel while hovered. ImGui hands the
    // ownership back each frame, so it lapses once the mouse leaves.
    if(ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows))
        ImGui::SetKeyOwner(ImGuiKey_MouseWheelX, ImGui::GetID("##timelineWheelX"));
    const auto& historyIO = ImGui::GetIO();
    if(!editLocked && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
       !historyIO.WantTextInput && !ImGui::IsAnyItemActive() &&
       !ImGui::IsMouseDown(0) && !ImGui::IsMouseDown(1) && !historyIO.KeyAlt &&
       !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) &&
       (historyIO.KeyCtrl || historyIO.KeySuper) && ImGui::IsKeyPressed(ImGuiKey_Z, false))
        restoreHistory(timeline, historyIO.KeyShift);
    // A macro opened from a clip of this window (its first timeline, or its
    // empty state); scopes of deleted macros close.
    if(auto* macro = pendingMacroScopeContainer) {
        pendingMacroScopeContainer = nullptr;
        enterMacroScope(timeline, *macro);
    }
    if(pendingScopeRequested) {
        pendingScopeRequested = false;
        enterTimelineScope(timeline, pendingScope);
    }
    if(pendingCanvasShowRequested) {
        // Back along the breadcrumb: that canvas's first timeline, or its empty state.
        pendingCanvasShowRequested = false;
        showCanvas(timeline, pendingCanvasToShow);
    }
    dropDeadScopes(timeline);
    // Nothing shown yet (a new window, a load): the canvas's first timeline
    // once it has one.
    if(shownSequence == nullptr && !timeline.timelinesOfCanvas(shownRef.canvas).empty()) showCanvas(timeline, shownRef.canvas);
    if(secondary()) {
        // A further window shows the timeline its entry names (again when
        // the entry changed under it: a preset load), and keeps the entry on
        // whichever one it shows once it could show it.
        for(const auto& window : timeline.getTimelineWindows()) {
            if(window.id != windowId) continue;
            const auto wanted = ofxOceanodeTimelineManager::normalizedRef(window.ref);
            if(!windowScopeApplied || !(wanted == appliedWindowRef)) {
                enterTimelineScope(timeline, wanted);
                windowScopeApplied = true;
                appliedWindowRef = wanted;
                windowScopeValid = ofxOceanodeTimelineManager::normalizedRef(scopeRef()) == wanted;
            } else if(windowScopeValid && !(ofxOceanodeTimelineManager::normalizedRef(scopeRef()) == wanted)) {
                timeline.setTimelineWindowRef(windowId, scopeRef());
                appliedWindowRef = ofxOceanodeTimelineManager::normalizedRef(scopeRef());
            }
        }
    }
    importDroppedAudio(timeline);
    drawWaveDropQuestion(timeline);   // a file dropped on a clip: replace its sample, or a new clip
    beginHistoryGesture(timeline);
    // The scope bar stays open: the shown timeline's transport is drawn on
    // its row below, after the name, before endScopeBar().
    const float scopeBarTop = beginScopeBar(timeline);
    // No timeline here yet: nothing to draw but the way to make one.
    if(!timeline.timelineExists(scopeRef())) {
        endScopeBar(timeline, scopeBarTop);
        drawEmptyState(timeline);
        finishHistoryGesture(timeline);
        return;
    }
    auto& viewState = timeline.getViewState();
    viewState.labelWidth = ofClamp(viewState.labelWidth, ofxOceanodeTimelineEditorUi::minLabelWidth,
                                   ofxOceanodeTimelineEditorUi::maxLabelWidth);
    ofxOceanodeTimelineEditorUi::labelWidth = viewState.labelWidth;
    float& pixelsPerSecond = viewState.pixelsPerSecond;
    float& timelineScrollX = viewState.scrollX;
    // The timeline shown plays on its transport: the global one, its own,
    // or (dependent) where the timeline placing it has it; its playhead is
    // off screen while it has none (no player yet).
    constexpr double kHiddenPlayheadBeat = -1.0e6;
    auto shownState = [&]() {
        const auto shown = scopeRef();
        auto shownTransport = timeline.transportFor(shown);
        auto state = shownTransport != nullptr ? shownTransport->getState() : container->getTransportState();
        if(!timeline.timelinePlayheadBeat(shown, state.beatPosition)) state.beatPosition = kHiddenPlayheadBeat;
        return state;
    };
    auto transportState = shownState();
    auto transport = container->getTransport();
    const bool externalClock = transport != nullptr && transport->hasExternalClock();
    // The grid division is the timeline's (saved with it; Drum Grid lanes may follow it).
    rulerSnapBeats = timeline.getMasterGridBeats();
    effectiveRulerSnapBeats = adaptiveSnapDivision(rulerSnapBeats,
                                                   timeline.beatsPerBarOf(scope(timeline)),
                                                   transportState.bpm,
                                                   pixelsPerSecond);

    if(transport != nullptr &&
       ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
       !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive() &&
       ImGui::IsKeyPressed(ImGuiKey_Space, false)) {
        // Space plays and pauses the timeline shown (quantized when it has
        // a transport of its own; the global one at once).
        const auto shown = scopeRef();
        if(auto shownTransport = timeline.transportFor(shown)) {
            if(shownTransport->getState().isPlaying) timeline.stopTimeline(shown, false);
            else timeline.playTimeline(shown);
        } else transport->togglePlay();
        transportState = shownState();
    }

    // S is deliberately a timeline-level shortcut rather than a text-field
    // shortcut: it cuts the selected clips (Wave or automation) the current
    // transport beat is inside there, and leaves both slices of each
    // independently editable.
    if(!editLocked && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
       !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive() &&
       !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) &&
       ImGui::IsKeyPressed(ImGuiKey_S, false) && !selectedClips.empty()) {
        const auto selected = *selectedClips.begin();
        splitClipsAt(timeline, selected.first, selected.second, transportState.beatPosition);
    }
    // M: a marker at the playhead, as the ruler menu's item says.
    if(!editLocked && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
       !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive() &&
       !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) &&
       !ImGui::GetIO().KeyCtrl && !ImGui::GetIO().KeySuper && !ImGui::GetIO().KeyAlt &&
       ImGui::IsKeyPressed(ImGuiKey_M, false))
        timeline.addMarker(snapBeat(transportState.beatPosition));
    // Alt+Z zooms to fit, like the toolbar's Fit button.
    if(ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
       !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive() &&
       !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) &&
       ImGui::GetIO().KeyAlt && !ImGui::GetIO().KeyCtrl && !ImGui::GetIO().KeySuper &&
       ImGui::IsKeyPressed(ImGuiKey_Z, false))
        requestZoomToFit = true;

    // ============ Scope bar transport and toolbar ============
    // The scope bar's row, after the timeline's name: transport, loop,
    // position, tempo, meter. Then the toolbar's row of grouped controls:
    // clock source, start options, grid and snap, right edge tool, view,
    // output timing, tracks. Groups are split by thin vertical rules;
    // transport and toggles are drawn as icons.
    // The scope bar's frame padding is the toolbar's, so one height fits both.
    const float toolbarHeight = ImGui::GetFrameHeight();
    enum class ToolIcon { Play, Pause, Stop, ToStart, Loop, Follow, Fit, FitLoop, Tap, Clock, Magnet, Metronome, Lock, Unlock, Record };
    auto drawIcon = [&](ImDrawList* dl, ToolIcon icon, ImVec2 c, float s, ImU32 col) {
        switch(icon) {
            case ToolIcon::Record:
                dl->AddCircleFilled(c, s * 0.36f, col);
                break;
            case ToolIcon::Play:
                dl->AddTriangleFilled(ImVec2(c.x - s * 0.35f, c.y - s * 0.45f), ImVec2(c.x - s * 0.35f, c.y + s * 0.45f),
                                      ImVec2(c.x + s * 0.45f, c.y), col);
                break;
            case ToolIcon::Pause:
                dl->AddRectFilled(ImVec2(c.x - s * 0.38f, c.y - s * 0.42f), ImVec2(c.x - s * 0.1f, c.y + s * 0.42f), col, 1.0f);
                dl->AddRectFilled(ImVec2(c.x + s * 0.1f, c.y - s * 0.42f), ImVec2(c.x + s * 0.38f, c.y + s * 0.42f), col, 1.0f);
                break;
            case ToolIcon::Stop:
                dl->AddRectFilled(ImVec2(c.x - s * 0.36f, c.y - s * 0.36f), ImVec2(c.x + s * 0.36f, c.y + s * 0.36f), col, 1.5f);
                break;
            case ToolIcon::ToStart:
                dl->AddRectFilled(ImVec2(c.x - s * 0.42f, c.y - s * 0.4f), ImVec2(c.x - s * 0.26f, c.y + s * 0.4f), col);
                dl->AddTriangleFilled(ImVec2(c.x + s * 0.42f, c.y - s * 0.42f), ImVec2(c.x + s * 0.42f, c.y + s * 0.42f),
                                      ImVec2(c.x - s * 0.22f, c.y), col);
                break;
            case ToolIcon::Loop: {
                const float r = s * 0.42f;
                dl->PathArcTo(c, r, 0.35f * 3.14159265f, 1.85f * 3.14159265f, 16);
                dl->PathStroke(col, 0, 1.8f);
                const ImVec2 tip(c.x + r * std::cos(0.35f * 3.14159265f), c.y + r * std::sin(0.35f * 3.14159265f));
                dl->AddTriangleFilled(ImVec2(tip.x + s * 0.2f, tip.y - s * 0.02f), ImVec2(tip.x - s * 0.12f, tip.y - s * 0.18f),
                                      ImVec2(tip.x - s * 0.02f, tip.y + s * 0.2f), col);
                break;
            }
            case ToolIcon::Follow: // playhead line with a chevron pulling it along
                dl->AddLine(ImVec2(c.x - s * 0.3f, c.y - s * 0.45f), ImVec2(c.x - s * 0.3f, c.y + s * 0.45f), col, 1.8f);
                dl->AddLine(ImVec2(c.x - s * 0.02f, c.y - s * 0.28f), ImVec2(c.x + s * 0.28f, c.y), col, 1.8f);
                dl->AddLine(ImVec2(c.x + s * 0.28f, c.y), ImVec2(c.x - s * 0.02f, c.y + s * 0.28f), col, 1.8f);
                break;
            case ToolIcon::Fit:       // four corners
            case ToolIcon::FitLoop: { // the same corners, around an L (the loop)
                const float o = s * 0.42f, l = s * 0.2f;
                for(int sx = -1; sx <= 1; sx += 2)
                    for(int sy = -1; sy <= 1; sy += 2) {
                        const ImVec2 k(c.x + sx * o, c.y + sy * o);
                        dl->AddLine(k, ImVec2(k.x - sx * l, k.y), col, 1.6f);
                        dl->AddLine(k, ImVec2(k.x, k.y - sy * l), col, 1.6f);
                    }
                if(icon == ToolIcon::FitLoop) {
                    const float h = s * 0.24f, stemX = c.x - s * 0.14f;
                    dl->PathLineTo(ImVec2(stemX, c.y - h));
                    dl->PathLineTo(ImVec2(stemX, c.y + h));
                    dl->PathLineTo(ImVec2(c.x + s * 0.16f, c.y + h));
                    dl->PathStroke(col, 0, 1.6f);
                }
                break;
            }
            case ToolIcon::Tap:
                ofxOceanodeTransportWidgets::drawTapIcon(dl, c, s, col);
                break;
            case ToolIcon::Magnet: { // horseshoe magnet, poles up
                const float r = s * 0.3f;
                const float legTop = c.y - s * 0.42f;
                const float bendY = c.y + s * 0.08f;
                dl->PathArcTo(ImVec2(c.x, bendY), r, 0.0f, 3.14159265f, 14);
                dl->PathStroke(col, 0, s * 0.2f);
                dl->AddLine(ImVec2(c.x - r, bendY), ImVec2(c.x - r, legTop), col, s * 0.2f);
                dl->AddLine(ImVec2(c.x + r, bendY), ImVec2(c.x + r, legTop), col, s * 0.2f);
                // Pole tips.
                const float tip = s * 0.14f;
                dl->AddRectFilled(ImVec2(c.x - r - s * 0.11f, legTop - tip * 0.3f), ImVec2(c.x - r + s * 0.11f, legTop + tip), col);
                dl->AddRectFilled(ImVec2(c.x + r - s * 0.11f, legTop - tip * 0.3f), ImVec2(c.x + r + s * 0.11f, legTop + tip), col);
                break;
            }
            case ToolIcon::Metronome:
                dl->AddQuad(ImVec2(c.x - s * 0.38f, c.y + s * 0.42f),
                            ImVec2(c.x + s * 0.38f, c.y + s * 0.42f),
                            ImVec2(c.x + s * 0.18f, c.y - s * 0.42f),
                            ImVec2(c.x - s * 0.18f, c.y - s * 0.42f), col, 1.5f);
                dl->AddLine(ImVec2(c.x, c.y + s * 0.25f), ImVec2(c.x + s * 0.32f, c.y - s * 0.35f), col, 1.8f);
                dl->AddCircleFilled(ImVec2(c.x + s * 0.23f, c.y - s * 0.18f), s * 0.09f, col);
                break;
            case ToolIcon::Clock:
                dl->AddCircle(c, s * 0.42f, col, 20, 1.6f);
                dl->AddLine(c, ImVec2(c.x, c.y - s * 0.28f), col, 1.6f);
                dl->AddLine(c, ImVec2(c.x + s * 0.2f, c.y + s * 0.08f), col, 1.6f);
                break;
            case ToolIcon::Lock:
            case ToolIcon::Unlock: { // padlock: closed, or its shackle swung open
                const float bodyTop = c.y - s * 0.04f;
                dl->AddRectFilled(ImVec2(c.x - s * 0.36f, bodyTop), ImVec2(c.x + s * 0.36f, c.y + s * 0.46f), col, 2.0f);
                const float r = s * 0.22f;
                const bool open = icon == ToolIcon::Unlock;
                // Open: the shackle is lifted, and its right leg is out of the body.
                const float archY = c.y - s * (open ? 0.34f : 0.2f);
                dl->PathLineTo(ImVec2(c.x - r, bodyTop));
                dl->PathArcTo(ImVec2(c.x, archY), r, 3.14159265f, 2.0f * 3.14159265f, 12);
                dl->PathLineTo(ImVec2(c.x + r, open ? archY + s * 0.1f : bodyTop));
                dl->PathStroke(col, 0, 1.8f);
                break;
            }
        }
    };
    // Square icon button. `on` tints it with `accent` (toggles, playing).
    // `swappedButtons` draws the ones left untinted light with a dark icon
    // (an independent timeline's own transport, told apart from the main one).
    bool swappedButtons = false;
    auto iconButton = [&](const char* id, ToolIcon icon, const char* tooltip, bool on = false,
                          ImU32 accent = IM_COL32(95, 150, 235, 255), bool enabled = true) {
        const ImVec2 size(toolbarHeight + 2.0f, toolbarHeight);
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        const bool pressed = ImGui::InvisibleButton(id, size) && enabled;
        const bool hovered = ImGui::IsItemHovered() && enabled;
        const bool held = ImGui::IsItemActive() && enabled;
        auto* dl = ImGui::GetWindowDrawList();
        const bool swapped = swappedButtons && !on;
        ImU32 bg = on ? accent
                 : swapped ? (held ? IM_COL32(170, 174, 184, 255) : hovered ? IM_COL32(200, 204, 213, 255) : IM_COL32(225, 228, 235, 255))
                 : ImGui::GetColorU32(held ? ImGuiCol_ButtonActive : hovered ? ImGuiCol_ButtonHovered : ImGuiCol_Button);
        if(on && hovered) bg = (accent & 0x00FFFFFF) | 0xE6000000;
        dl->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), bg, 3.0f);
        const ImU32 fg = !enabled ? IM_COL32(120, 120, 120, 160) : on || swapped ? IM_COL32(15, 18, 24, 255) : IM_COL32(225, 228, 235, 255);
        drawIcon(dl, icon, ImVec2(pos.x + size.x * 0.5f, pos.y + size.y * 0.5f), size.y * 0.52f, fg);
        if(tooltip != nullptr && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tooltip);
        return pressed;
    };
    // Text toggle button: lit, it takes the style's active colour (orange)
    // and a black label.
    auto toggleButton = [&](const char* label, bool on) {
        if(on) {
            const ImVec4 lit = ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive);
            ImGui::PushStyleColor(ImGuiCol_Button, lit);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, lit);
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.0f, 0.0f, 0.0f, 1.0f));
        }
        const bool pressed = ImGui::Button(label);
        if(on) ImGui::PopStyleColor(3);
        return pressed;
    };
    // Thin vertical rule between groups.
    auto groupSeparator = [&]() {
        ImGui::SameLine(0.0f, 9.0f);
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddLine(ImVec2(pos.x, pos.y + 2.0f), ImVec2(pos.x, pos.y + toolbarHeight - 2.0f),
                                            IM_COL32(255, 255, 255, 38), 1.0f);
        ImGui::Dummy(ImVec2(1.0f, toolbarHeight));
        ImGui::SameLine(0.0f, 9.0f);
    };
    // The toolbar drives the timeline shown: its own transport (free, or
    // the preview of a dependent one), else the global transport it is
    // linked to. `own`: a transport of its own, with its own tempo and loop.
    const auto shownRef = scopeRef();
    // Switched pattern since the last frame (here, its Song's router, an
    // undo): drop what the editor holds of the other pattern's clips.
    if(const int pattern = timeline.getPattern(shownRef); shownRef != patternSeenRef || pattern != patternSeen) {
        if(shownRef == patternSeenRef && patternSeen >= 0) resetEditorForPattern();
        patternSeenRef = shownRef;
        patternSeen = pattern;
    }
    const auto shownSource = timeline.clockSourceOf(shownRef);
    const bool dependent = shownSource == ofxOceanodeTimelineManager::ClockSource::Dependent;
    const auto shownTransport = timeline.transportFor(shownRef);
    const auto ownTransport = shownTransport != nullptr && shownTransport->isDerived() ? shownTransport : nullptr;
    const ofxOceanodeTimelinePlaySettings* ownPlay = timeline.playSettings(shownRef);
    const bool own = ownTransport != nullptr && ownPlay != nullptr;
    // A timeline linked to the global transport follows its meter too; one
    // on a transport of its own has its own.
    const bool ownMeter = own;
    const auto ownState = own ? ownTransport->getState() : ofxOceanodeTransportState();
    // A dependent timeline's host, for the captions.
    ofxOceanodeTimelineManager::TimelineRef hostRef;
    const std::string hostName = dependent && timeline.placedBy(shownRef, hostRef) ? timeline.timelineName(hostRef) : std::string();
    // The BPM field applies on Enter (typing alone changes nothing): a text
    // field (ImGui's number fields apply as you type), refreshed from the
    // tempo while it is not being edited.
    auto bpmInput = [&](const char* id, float& bpm, bool enabled = true) {
        const ImGuiID key = ImGui::GetID(id);
        auto& text = bpmFieldText[key];
        if(ImGui::GetActiveID() != key || !enabled) std::snprintf(text.data(), text.size(), "%.1f", bpm);
        ImGui::BeginDisabled(!enabled);
        ImGui::SetNextItemWidth(60.0f);
        const bool entered = ImGui::InputText(id, text.data(), text.size(),
                                              ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll |
                                              ImGuiInputTextFlags_CharsDecimal);
        ImGui::EndDisabled();
        ImGui::SameLine(0.0f, 3.0f);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("BPM");
        if(!entered || !enabled) return false;
        char* end = nullptr;
        const float typed = std::strtof(text.data(), &end);
        if(end == text.data() || !std::isfinite(typed)) return false;
        bpm = ofClamp(typed, 1.0f, 999.0f);
        return true;
    };
    // Tap tempo: the average of the last taps; a pause of 2 s starts over
    // (core's, shared with the menu bar's tap button).
    auto tapTempo = [&](float& bpm) {
        if(!iconButton("##tbTap", ToolIcon::Tap, "Tap tempo: tap on the beat")) return false;
        return ofxOceanodeTransportWidgets::tapTempo(tapTimes, ofGetElapsedTimef(), bpm);
    };
    // ---- Scope bar row: transport | loop | position | tempo | meter ----
    auto loopButton = [&]() {
        // The shown timeline's own loop, whatever its clock source (ownPlay
        // is its settings whichever transport it plays on). Linked to the
        // global transport, it wraps that transport's position in the loop
        // itself: the global transport runs on, unlooped, for everything
        // else following it.
        const bool localLoopAvailable = ownPlay != nullptr;
        bool loopEnabled = localLoopAvailable && ownPlay->loopEnabled;
        auto setLoop = [&](bool enabled, double start, double end) {
            if(ownPlay == nullptr) return;
            auto settings = *ownPlay;
            settings.loopEnabled = enabled;
            settings.loopStartBeat = start;
            settings.loopEndBeat = end;
            timeline.setPlaySettings(shownRef, settings);
        };
        double loopStart = localLoopAvailable ? ownPlay->loopStartBeat : 0.0;
        double loopEnd = localLoopAvailable ? ownPlay->loopEndBeat : 4.0;
        const char* loopTip = !localLoopAvailable ? "No timeline shown"
            : loopEnabled ? "Loop on (this timeline's own; the global transport itself never loops)\nRight-click: its start and end"
                          : "Loop off (this timeline's own; the global transport itself never loops)\nRight-click: its start and end";
        if(iconButton("##tbLoop", ToolIcon::Loop, loopTip,
                      loopEnabled && localLoopAvailable,
                      IM_COL32(120, 135, 240, 255), localLoopAvailable))
            setLoop(!loopEnabled, loopStart, loopEnd);
        // Its start and end, in beats: a right-click on the button.
        if(localLoopAvailable) ImGui::OpenPopupOnItemClick("##tbLoopRange", ImGuiPopupFlags_MouseButtonRight);
        if(ImGui::BeginPopup("##tbLoopRange")) {
            ImGui::TextDisabled("Loop range (beats)");
            ImGui::SetNextItemWidth(64.0f);
            if(ImGui::InputDouble("##loopStart", &loopStart, 0.0, 0.0, "%.3g"))
                setLoop(loopEnabled, snapBeat(loopStart), loopEnd);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Loop start (beats)");
            ImGui::SameLine(0.0f, 3.0f);
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("-");
            ImGui::SameLine(0.0f, 3.0f);
            ImGui::SetNextItemWidth(64.0f);
            if(ImGui::InputDouble("##loopEnd", &loopEnd, 0.0, 0.0, "%.3g"))
                setLoop(loopEnabled, loopStart, std::max(loopStart + 1.0 / kPPQ, snapBeat(loopEnd)));
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Loop end (beats)");
            ImGui::EndPopup();
        }
    };
    if(transport != nullptr) {
        // Following an external clock: position, play state and tempo come from it.
        const char* lockedTip = "Following an external clock";
        // The metronome clicks along the timeline shown, in its meter.
        auto metronomeButton = [&]() {
            const bool on = timeline.isMetronomeEnabled(shownRef);
            if(iconButton("##tbMetronome", ToolIcon::Metronome,
                          on ? "Metronome: on, along this timeline (accent on the first beat of each bar)"
                             : "Metronome: off (on: it clicks along this timeline, whatever its clock source)",
                          on, IM_COL32(240, 185, 80, 255)))
                timeline.setMetronomeEnabled(!on, shownRef);
        };
        // Record: armed tracks record what the keyboard plays while it plays.
        auto recordButton = [&]() {
            const bool on = timeline.isRecording();
            if(iconButton("##tbRecord", ToolIcon::Record,
                          on ? (timeline.anyTrackArmed() ? "Recording the armed tracks while it plays (click to stop: the takes go into their clips)"
                                                         : "Record is on, but no track is armed (the round button on an instrument track)")
                             : "Record: armed tracks record what the keyboard plays into a piano roll clip while it plays",
                          on, IM_COL32(230, 60, 55, 255)))
                timeline.setRecording(!on);
        };
        groupSeparator();
        if(own) {
            // Its own transport: Play and Stop land on its quantize instant.
            double pendingClock = 0.0;
            bool pendingStarts = false;
            const bool pending = ownTransport->nextPendingAction(pendingClock, pendingStarts);
            const bool stopping = ownState.isPlaying && pending && !pendingStarts;
            const bool armed = !ownState.isPlaying && pending && pendingStarts;
            swappedButtons = true;
            if(iconButton("##tbToStart", ToolIcon::ToStart, "Back to its start")) timeline.seekTimeline(shownRef, 0.0);
            ImGui::SameLine(0.0f, 2.0f);
            if(iconButton("##tbStop", ToolIcon::Stop, "Stop (back to its start, quantized)")) timeline.stopTimeline(shownRef, true);
            ImGui::SameLine(0.0f, 2.0f);
            if(iconButton("##tbPlay", ownState.isPlaying && !stopping ? ToolIcon::Pause : ToolIcon::Play,
                          pending ? (stopping ? "Stopping at its quantize instant (click to cancel)"
                                              : "Starting at its quantize instant (click to cancel)")
                                  : dependent ? (ownState.isPlaying ? "Pause the preview (Space)"
                                                                    : "Preview this timeline alone (Space): the timeline placing it stays as it is")
                                              : (ownState.isPlaying ? "Pause (Space)" : "Play (Space)"),
                          ownState.isPlaying || armed,
                          stopping || armed ? IM_COL32(230, 175, 70, 255) : IM_COL32(90, 205, 125, 255))) {
                if(pending) ownTransport->cancelPendingActions();
                else if(ownState.isPlaying) timeline.stopTimeline(shownRef, false);
                else timeline.playTimeline(shownRef);
            }
            swappedButtons = false;
            ImGui::SameLine(0.0f, 2.0f);
            recordButton();
            ImGui::SameLine(0.0f, 2.0f);
            metronomeButton();
        } else {
            // Linked to the global transport: these drive it.
            if(iconButton("##tbToStart", ToolIcon::ToStart, externalClock ? lockedTip : "Back to the start", false, 0, !externalClock))
                transport->seekToBeat(0.0);
            ImGui::SameLine(0.0f, 2.0f);
            if(iconButton("##tbStop", ToolIcon::Stop, externalClock ? lockedTip : "Stop (back to the start)", false, 0, !externalClock))
                transport->stop();
            ImGui::SameLine(0.0f, 2.0f);
            if(iconButton("##tbPlay", transportState.isPlaying ? ToolIcon::Pause : ToolIcon::Play,
                          externalClock ? lockedTip : (transportState.isPlaying ? "Pause (Space)" : "Play (Space)"),
                          transportState.isPlaying, IM_COL32(90, 205, 125, 255), !externalClock))
                transport->setIsPlaying(!transportState.isPlaying);
            ImGui::SameLine(0.0f, 2.0f);
            recordButton();
            ImGui::SameLine(0.0f, 2.0f);
            metronomeButton();
        }
        ImGui::SameLine(0.0f, 2.0f);
    } else groupSeparator();
    loopButton();
    if(transport != nullptr) {
        groupSeparator();
        {
            // Position readout: bar . beat . sixteenth, and the song time. The
            // widget is core's, drawn the same in the menu bar for the global
            // transport; here it shows the transport and meter of the timeline shown.
            const auto& shownState = own ? ownState : transportState;
            const double beatsPerBar = ownMeter
                ? ownPlay->timeSignatureNumerator * (4.0 / std::max(1, ownPlay->timeSignatureDenominator))
                : timeline.getBeatsPerBar();
            const double beat = std::max(0.0, shownState.beatPosition);
            const double seconds = own ? ownState.seconds : timeline.beatToSeconds(beat, transportState.bpm);
            ofxOceanodeTransportWidgets::positionReadout("##tbPosition", beat, beatsPerBar, seconds,
                                                         shownState.isPlaying, toolbarHeight);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Bar . beat . sixteenth    song time\nBeat %.3f", beat);
        }

        groupSeparator();
        if(dependent) {
            // Its tempo is the timeline placing it: shown, not changed here.
            float bpm = ownState.bpm;
            bpmInput("##tbBpmHost", bpm, false);
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Relative: it plays at the tempo of %s, the timeline placing it\n"
                                  "(through its clips' stretch), and previews alone at that tempo.", hostName.c_str());
            ImGui::SameLine(0.0f, 4.0f);
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(ImVec4(0.75f, 0.7f, 0.95f, 1.0f), "REL");
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Tempo from %s", hostName.c_str());
        } else if(own) {
            // Its own tempo: a fixed BPM, a ratio of the clock's, or its BPM lane.
            auto settings = *ownPlay;
            bool changed = false;
            const char* tempoModes[] = {"BPM", "x Clock", "Lane"};
            int tempoMode = settings.bpmAutomationEnabled ? 2 : settings.followClockTempo ? 1 : 0;
            ImGui::SetNextItemWidth(66.0f);
            if(ImGui::Combo("##tbTempoMode", &tempoMode, tempoModes, 3)) {
                settings.bpmAutomationEnabled = tempoMode == 2;
                settings.followClockTempo = tempoMode == 1;
                if(tempoMode == 2 && settings.bpmPoints.empty()) settings.bpmPoints.push_back({0.0, settings.bpm});
                if(tempoMode == 2) settings.bpmLaneVisible = true;
                changed = true;
            }
            if(ImGui::IsItemHovered())
                ImGui::SetTooltip("Its tempo.\nBPM: fixed. x Clock: the clock's tempo times a ratio. Lane: its BPM lane (below the ruler).");
            ImGui::SameLine(0.0f, 2.0f);
            if(tempoMode == 0) {
                float bpm = settings.bpm;
                if(bpmInput("##tbBpm", bpm)) { settings.bpm = bpm; changed = true; }
                if(ImGui::IsItemHovered()) ImGui::SetTooltip("Tempo: type it and press Enter");
                ImGui::SameLine(0.0f, 2.0f);
                if(tapTempo(settings.bpm)) changed = true;
            } else {
                ImGui::SetNextItemWidth(78.0f);
                if(tempoMode == 1) {
                    if(ImGui::DragFloat("##tbRatio", &settings.tempoRatio, 0.005f, 0.01f, 64.0f, "x %.3f")) changed = true;
                    if(ImGui::IsItemHovered()) ImGui::SetTooltip("The clock's tempo times this");
                } else {
                    if(ImGui::Button("Points...##tbTempoPoints", ImVec2(78.0f, 0.0f))) ImGui::OpenPopup("##tempoPointsPopup");
                    drawTempoPointsPopup(timeline, shownRef);
                    settings = *timeline.playSettings(shownRef); // the popup may have changed them
                }
                ImGui::SameLine(0.0f, 6.0f);
                ImGui::AlignTextToFramePadding();
                ImGui::TextDisabled("%.1f BPM", ownState.bpm);
                if(ImGui::IsItemHovered()) ImGui::SetTooltip("Its tempo now");
            }
            if(changed) timeline.setPlaySettings(shownRef, settings);
        } else {
            // The global tempo.
            float bpm = transportState.bpm;
            if(externalClock || timeline.isBpmAutomationEnabled()) {
                // Read-only: the tempo comes from the clock or the BPM lane.
                bpmInput("##tbBpmRead", bpm, false);
                ImGui::SameLine(0.0f, 4.0f);
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(externalClock ? ImVec4(0.45f, 0.95f, 0.5f, 1.0f) : ImVec4(0.95f, 0.75f, 0.35f, 1.0f),
                                   externalClock ? "EXT" : "LANE");
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip(externalClock ? "Tempo from the external clock" : "Tempo from the BPM lane");
            } else {
                if(bpmInput("##tbBpm", bpm)) container->setBpm(bpm);
                if(ImGui::IsItemHovered()) ImGui::SetTooltip("Global tempo: type it and press Enter");
                ImGui::SameLine(0.0f, 2.0f);
                if(tapTempo(bpm)) container->setBpm(bpm);
            }
        }

        groupSeparator();
        {
            // Meter: numerator is free (any meter is valid), the denominator is
            // a note value so getBeatsPerBar() always lands on a sane grid.
            int tsNumerator = ownMeter ? ownPlay->timeSignatureNumerator : timeline.getTimeSignatureNumerator();
            int tsDenominator = ownMeter ? ownPlay->timeSignatureDenominator : timeline.getTimeSignatureDenominator();
            auto setMeter = [&](int numerator, int denominator) {
                if(!ownMeter) { timeline.setTimeSignature(numerator, denominator); return; }
                auto settings = *ownPlay;
                settings.timeSignatureNumerator = numerator;
                settings.timeSignatureDenominator = denominator;
                timeline.setPlaySettings(shownRef, settings);
            };
            ImGui::SetNextItemWidth(28.0f);
            if(ImGui::DragInt("##timeSigNum", &tsNumerator, 0.1f, 1, 64))
                setMeter(tsNumerator, tsDenominator);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s", ownMeter ? "This timeline's time signature" : "The global time signature");
            ImGui::SameLine(0.0f, 3.0f);
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("/");
            ImGui::SameLine(0.0f, 3.0f);
            ImGui::SetNextItemWidth(30.0f);
            char tsDenomLabel[8];
            std::snprintf(tsDenomLabel, sizeof(tsDenomLabel), "%d", tsDenominator);
            if(ImGui::BeginCombo("##timeSigDenom", tsDenomLabel, ImGuiComboFlags_NoArrowButton)) {
                for(int option : {1, 2, 4, 8, 16, 32}) {
                    char optionLabel[8];
                    std::snprintf(optionLabel, sizeof(optionLabel), "%d", option);
                    if(ImGui::Selectable(optionLabel, option == tsDenominator))
                        setMeter(tsNumerator, option);
                }
                ImGui::EndCombo();
            }
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Time signature");
        }
        // Pattern: which set of clips the tracks hold (every pattern has the
        // same tracks). Shown from 1; the first is what a timeline always was.
        if(const int pattern = timeline.getPattern(shownRef); pattern >= 0) {
            groupSeparator();
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("Pattern");
            ImGui::SameLine(0.0f, 4.0f);
            int shownPattern = pattern + 1;
            ImGui::SetNextItemWidth(34.0f);
            if(ImGui::DragInt("##pattern", &shownPattern, 0.1f, 1, ofxOceanodeTimelineSequence::kMaxPatterns, "%d",
                              ImGuiSliderFlags_AlwaysClamp))
                timeline.setPattern(shownRef, shownPattern - 1);
            // Right-click: an arrangement of these patterns (a timeline placing this one).
            ImGui::OpenPopupOnItemClick("##patternMenu", ImGuiPopupFlags_MouseButtonRight);
            if(ImGui::BeginPopup("##patternMenu")) {
                if(ImGui::MenuItem("Make an arrangement of these patterns")) {
                    const auto song = timeline.makeArrangement(shownRef);
                    if(!song.timeline.empty()) timeline.openTimelineWindow(song);
                }
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("A new timeline placing this one: a clip per pattern it uses, in order.\n"
                                      "Move, copy and resize them to lay out the song; each clip's Pattern field picks its pattern.");
                ImGui::EndPopup();
            }
            if(ImGui::IsItemHovered()) {
                const auto* shownSequenceData = timeline.timelineFor(shownRef);
                const int last = shownSequenceData != nullptr ? shownSequenceData->lastUsedPattern() + 1 : 1;
                ImGui::SetTooltip("Pattern %d. Every pattern has the same tracks, each with clips of its own.\n"
                                  "Drag or double-click to type; switching keeps playing.\n"
                                  "Highest pattern with clips: %d. Copy clips in one pattern, paste in another:\n"
                                  "they land on the same tracks, at the same beats.", pattern + 1, last);
            }
        }
        // The project's channel count (channel tracks): only when an audio
        // addon builds them.
        if(ofxOceanodeTimelineAudioGraph::provider() != nullptr) {
            groupSeparator();
            int channels = timeline.getProjectChannels();
            ImGui::SetNextItemWidth(28.0f);
            // (The value before an edit: taken while nothing is being edited.)
            if(!ImGui::IsAnyItemActive()) projectChannelsAtEdit = channels;
            if(ImGui::DragInt("##projectChannels", &channels, 0.1f, 1, 64)) timeline.setProjectChannels(channels);
            // Done changing it, with channel tracks made: ask whether they follow.
            if(ImGui::IsItemDeactivatedAfterEdit() && timeline.getProjectChannels() != projectChannelsAtEdit &&
               timeline.hasChannelTracks()) {
                projectChannelsToApply = timeline.getProjectChannels();
                ImGui::OpenPopup("Project channels##applyProjectChannels");
            }
            if(ImGui::IsItemHovered())
                ImGui::SetTooltip("The project's channel count: how wide the Song mixer is made, and how many\n"
                                  "channels a new instrument plays on. Changed, it asks whether the tracks\n"
                                  "already made follow.");
            ImGui::SameLine(0.0f, 3.0f);
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("ch");
            if(ImGui::BeginPopupModal("Project channels##applyProjectChannels", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
                ImGui::Text("The project now has %d channel%s.", projectChannelsToApply, projectChannelsToApply == 1 ? "" : "s");
                ImGui::TextUnformatted("Apply it to every channel track's synth, effects and mixer?");
                ImGui::TextDisabled("New tracks use it either way. A channel count set by a cable stays as it is.");
                ImGui::Spacing();
                if(ImGui::Button("Apply to every track")) {
                    timeline.requestChannelWidth(projectChannelsToApply);
                    ImGui::CloseCurrentPopup();
                }
                ImGui::SameLine();
                if(ImGui::Button("I'll change them by hand") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
        }
    }
    endScopeBar(timeline, scopeBarTop);

    // Darker panel behind the toolbar: widgets draw on channel 1, the panel
    // is filled on channel 0 once its height is known.
    auto* toolbarDl = ImGui::GetWindowDrawList();
    toolbarDl->ChannelsSplit(2);
    toolbarDl->ChannelsSetCurrent(1);
    const float toolbarPad = 5.0f;
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + toolbarPad);
    const float toolbarTop = ImGui::GetCursorScreenPos().y - toolbarPad;
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 3.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 5.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f, 3.0f));
    // ---- Toolbar: edit lock | clock source | start options ----
    if(iconButton("##tbEditLock", editLocked ? ToolIcon::Lock : ToolIcon::Unlock,
                  editLocked ? "Locked: clips, curves, tracks and markers cannot be edited, in any timeline window.\n"
                               "Transport, loop, scrolling and zoom still work. Click to unlock."
                             : "Lock editing (for shows): clips, curves, tracks and markers become read-only,\n"
                               "in every timeline window. Transport, loop, scrolling and zoom keep working.\n"
                               "Kept across presets and restarts.",
                  editLocked, IM_COL32(235, 95, 95, 255)))
        timeline.setEditLocked(!editLocked);
    groupSeparator();
    ImGui::PushID("playerBar");
    drawPlayerBar(timeline, shownRef);
    ImGui::PopID();
    if(transport != nullptr) {
        if(own) {
            ImGui::SameLine(0.0f, 6.0f);
            static const char* quantizeLabels[] = {"Now", "Next beat", "Next bar"};
            int quantize = ownPlay->quantize;
            ImGui::SetNextItemWidth(84.0f);
            if(ImGui::Combo("##tbQuantize", &quantize, quantizeLabels, 3)) {
                auto settings = *ownPlay;
                settings.quantize = quantize;
                timeline.setPlaySettings(shownRef, settings);
            }
            if(ImGui::IsItemHovered())
                ImGui::SetTooltip("When Play and Stop take effect: at once, or on the next beat or bar\n"
                                  "of the global transport while it plays (else of the clock).");
            if(!dependent) {
                ImGui::SameLine(0.0f, 6.0f);
                if(toggleButton("AUTO##tbOwnPlayOnLoad", ownPlay->playOnLoad)) {
                    auto settings = *ownPlay;
                    settings.playOnLoad = !settings.playOnLoad;
                    timeline.setPlaySettings(shownRef, settings);
                }
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("Auto (play on load): it plays from its start (at its quantize) once the preset or its\n"
                                      "macro's preset loads, and each time its macro turns active. While the macro\n"
                                      "(or one around it) is inactive it waits, and it stops when the macro turns off.");
            }
        } else {
            ImGui::SameLine(0.0f, 6.0f);
            const bool playOnLoad = timeline.getPlayOnPresetLoad();
            if(toggleButton("AUTO##tbPlayOnLoad", playOnLoad)) timeline.setPlayOnPresetLoad(!playOnLoad);
            if(ImGui::IsItemHovered())
                ImGui::SetTooltip("Auto (play on preset load): when this preset is loaded, the global transport plays from the start.\n"
                                  "Saved with the preset (off by default).");
        }
    }

    // ---- Grid and snap | right edge tool | view | output timing | tracks ----
    groupSeparator();
    if(iconButton("##tbSnapToggle", ToolIcon::Magnet,
                  snapEnabled ? "Snap to grid: on (clips, markers, loop, playhead, notes)" : "Snap to grid: off",
                  snapEnabled, IM_COL32(235, 95, 95, 255)))
        snapEnabled = !snapEnabled;
    ImGui::SameLine(0.0f, 4.0f);
    {
        int rulerDivision = divisionIndexForBeats(rulerSnapBeats);
        ImGui::SetNextItemWidth(64.0f);
        if(ImGui::BeginCombo("##tbSnap", kDivisionOptions[rulerDivision].label)) {
            for(int i = 0; i < kDivisionOptionCount; ++i) {
                if(ImGui::Selectable(kDivisionOptions[i].label, i == rulerDivision)) {
                    rulerSnapBeats = kDivisionOptions[i].beats;
                    timeline.setMasterGridBeats(rulerSnapBeats);
                    effectiveRulerSnapBeats = adaptiveSnapDivision(rulerSnapBeats,
                                                                   timeline.beatsPerBarOf(scope(timeline)),
                                                                   transportState.bpm,
                                                                   pixelsPerSecond);
                }
            }
            ImGui::EndCombo();
        }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Grid and snap division");
    }
    ImGui::SameLine(0.0f, 4.0f);
    {
        const char* edgeTools[] = {"Repeat", "Trim", "Stretch"};
        ImGui::SetNextItemWidth(78.0f);
        ImGui::Combo("##tbEdgeTool", &endEditTool, edgeTools, 3);
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("Edge tool: what dragging either edge of a clip does, on every kind of track (audio too).\n"
                              "  Trim: hides or shows content at that edge, at the same speed. Nothing is lost.\n"
                              "    (A clip that shows repeats keeps them: Trim shows more or fewer of them.)\n"
                              "  Repeat: loops the content, adding or removing repeats at that edge.\n"
                              "  Stretch: fits the content into the new length (audio changes speed).\n"
                              "The other two stay on the keys: Shift+drag: %s; Cmd/Ctrl+drag: %s.\n"
                              "The opposite edge stays where it is. Also used by Timeline length fields.",
                              edgeTools[rightEdgeToolWith(true, false)], edgeTools[rightEdgeToolWith(false, true)]);
    }

    groupSeparator();
    {
        // Zoom to the loop region: only while the shown timeline's loop is on.
        const bool loopOn = ownPlay != nullptr && ownPlay->loopEnabled;
        if(iconButton("##tbFitLoop", ToolIcon::FitLoop,
                      loopOn ? "Zoom to fit the loop region" : "Zoom to fit the loop region (Loop is off)",
                      false, IM_COL32(95, 150, 235, 255), loopOn))
            requestZoomToLoop = true;
        ImGui::SameLine(0.0f, 4.0f);
        if(iconButton("##tbFit", ToolIcon::Fit, "Zoom to fit every clip and marker")) requestZoomToFit = true;
        ImGui::SameLine(0.0f, 4.0f);
        if(iconButton("##tbFollow", ToolIcon::Follow, followPlayhead ? "Follow playhead: on" : "Follow playhead: off",
                      followPlayhead, IM_COL32(240, 185, 80, 255)))
            followPlayhead = !followPlayhead;
        // The BPM lane: the global tempo's for a timeline linked to the
        // global transport, its own for a free one; none for a dependent one.
        ImGui::SameLine(0.0f, 6.0f);
        {
            const bool laneVisible = !dependent && (own ? ownPlay->bpmLaneVisible : timeline.isBpmLaneVisible());
            ImGui::BeginDisabled(dependent);
            if(toggleButton("BPM Lane##tbBpmLane", laneVisible)) {
                if(own) {
                    auto settings = *ownPlay;
                    settings.bpmLaneVisible = !laneVisible;
                    timeline.setPlaySettings(shownRef, settings);
                } else timeline.setBpmLaneVisible(!laneVisible);
            }
            ImGui::EndDisabled();
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip(dependent ? "A relative timeline follows its host's tempo: no BPM lane of its own."
                                  : own ? "Show or hide this timeline's BPM lane (its tempo over time, when enabled).\nHidden, it still plays."
                                        : "Show or hide the global BPM lane (the global tempo over time, when enabled).\nHidden, it still plays.");
        }
        ImGui::SameLine(0.0f, 6.0f);
        // Timestamped events: discrete lanes (steps, notes, gates, multi-value
        // blocks) are handed to a backend that can execute them at an exact
        // instant, a lookahead ahead of the playhead. Off sends everything on
        // the frame that crosses it. Its longest lookahead is in the "..." menu.
        const bool timeStamped = timeline.isSchedulingEnabled();
        if(iconButton("##tbTimeStamped", ToolIcon::Clock,
                      "Timestamped: send steps, notes and gates to SuperCollider with their exact time\n"
                      "(timetagged OSC bundles) instead of on the GUI frame that crosses them.\n"
                      "Curves and parameters without a timestamping backend are unaffected.",
                      timeStamped, IM_COL32(90, 205, 205, 255)))
            timeline.setSchedulingEnabled(!timeStamped);
    }

    groupSeparator();
    ImGui::BeginDisabled(editLocked); // the buttons that edit: + Track, Paste
    // The one place a track is made from, whatever its type. Its menu is
    // drawn after the toolbar's own style is popped (drawAddTrackMenu).
    if(ImGui::Button("+ Track")) ImGui::OpenPopup("##addTrackMenu");
    if(ImGui::IsItemHovered())
        ImGui::SetTooltip("New track: wave, timeline, macro morphing, markers, global or folder.\n"
                          "It goes after the selected track, or last when none is selected.");
    {
        const auto& copiedNow = timeline.trackClipboard();
        if(copiedNow.kind != ofxOceanodeTimelineManager::TrackClipboard::Kind::None && shownSequence != nullptr) {
            ImGui::SameLine();
            if(ImGui::Button("Paste##pasteCopied")) pasteAtSelection(timeline, transportState.beatPosition);
            if(ImGui::IsItemHovered()) {
                const bool clips = copiedNow.kind == ofxOceanodeTimelineManager::TrackClipboard::Kind::Clips;
                const std::string what = ofToString(copiedNow.count) + (clips ? " clip" : " track") + (copiedNow.count == 1 ? "" : "s");
                ImGui::SetTooltip(clips ? "Paste the %s copied (Cmd+V): onto the selected track at the playhead,\n"
                                          "or onto a new track when none is selected."
                                        : "Paste the %s copied (Cmd+V): after the selected track, or at the end.",
                                  what.c_str());
            }
        }
    }
    ImGui::EndDisabled();
    ImGui::PopStyleVar(3);
    {
        // Stop just short of the next row (the style's item spacing below the rows).
        const float bottom = ImGui::GetItemRectMax().y + std::max(1.0f, ImGui::GetStyle().ItemSpacing.y - 1.0f);
        const float left = ImGui::GetWindowPos().x;
        const float right = left + ImGui::GetWindowWidth();
        toolbarDl->ChannelsSetCurrent(0);
        toolbarDl->AddRectFilled(ImVec2(left, toolbarTop), ImVec2(right, bottom), IM_COL32(17, 18, 21, 255));
        toolbarDl->AddLine(ImVec2(left, bottom), ImVec2(right, bottom), IM_COL32(0, 0, 0, 200), 1.0f);
        toolbarDl->ChannelsMerge();
    }
    // (After the toolbar's background, which is sized from its last button.)
    drawAddTrackMenu(timeline, transportState.beatPosition);

    // Stale entries can accumulate in selectedClips if their clip was
    // removed some other way (e.g. loading a different preset) without
    // going through this controller's own delete paths below -- filter
    // them out here, once per frame, before anything reads the selection.
    for(auto it = selectedClips.begin(); it != selectedClips.end();) {
        if(timeline.getClip(scope(timeline), it->first, it->second) == nullptr) it = selectedClips.erase(it);
        else ++it;
    }
    for(auto it = selectedTracks.begin(); it != selectedTracks.end();) {
        if(timeline.getTrack(scope(timeline), *it) == nullptr) it = selectedTracks.erase(it);
        else ++it;
    }
    // Delete acts on the timeline selection, but only while the Timeline
    // window owns keyboard focus and no text/widget is editing. Defer the
    // actual removals until after the track iteration below, just like the
    // context-menu delete path, because removing a clip can reallocate its
    // track's clip vector.
    // Selected markers of a Marker Track go with whatever else Delete
    // removes: a box can select them together with clips.
    if(!editLocked && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
       !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive() &&
       !trackMarkerSelection.empty() && !lastClickInEditor &&
       (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false))) {
        trackMarkerRemoveTrackId = trackMarkerSelTrackId;
        trackMarkerRemoveUids.assign(trackMarkerSelection.begin(), trackMarkerSelection.end());
    }
    // Selected Global Track keyframes come first: Delete removes them, not
    // the clip they are in (which a click on one of them selects too).
    if(!editLocked && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
       !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive() &&
       !globalKeySelection.empty() && !lastClickInEditor &&
       (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false))) {
        globalKeyEditScope = globalKeySelScope;
        globalKeyEditTrackId = globalKeySelTrackId;
        globalKeyEditClipId = globalKeySelClipId;
        globalKeyRemoveIndexes.clear();
        for(const int index : globalKeySelection)
            if(index >= 0) globalKeyRemoveIndexes.push_back(static_cast<size_t>(index));
    } else
    if(!editLocked && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
       !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive() &&
       !selectedClips.empty() && !lastClickInEditor && // in the editor, Delete edits the clip's content
       !(editorState.clipEditorOpen && laneEditors.hasNoteSelection(editorState.editorLaneId)) &&
       !(editorState.clipEditorOpen && laneEditors.hasCurvePointSelection(editorState.editorLaneId)) && // Delete removes the selected curve points instead
       !(editorState.clipEditorOpen && laneEditors.hasLfoPointSelection(editorState.editorLaneId)) && // Delete removes the selected LFO control point instead

       (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false))) {
        keyboardClipDeletionRequests.assign(selectedClips.begin(), selectedClips.end());
        selectedClips.clear();
    }
    // Cmd+C / Cmd+V: the selected clips (else tracks), to any timeline's
    // selection; Cmd+A, every clip (and chord). Like Delete, only while the arrangement has the keyboard:
    // the clip editor's piano roll copies its notes with the same keys.
    {
        const auto& keys = ImGui::GetIO();
        // (Over the clip editor the keys are its own: a piano roll pastes notes at the mouse.)
        const bool overEditor = std::any_of(editorScreenSpans.begin(), editorScreenSpans.end(), [&](const auto& span) {
            return keys.MousePos.y >= span.first && keys.MousePos.y <= span.second;
        });
        if((keys.KeyCtrl || keys.KeySuper) && !keys.KeyShift && !keys.KeyAlt && !overEditor &&
           ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
           !keys.WantTextInput && !ImGui::IsAnyItemActive() && !lastClickInEditor &&
           !(editorState.clipEditorOpen && laneEditors.hasNoteSelection(editorState.editorLaneId))) {
            // Selected Global Track keyframes are copied before the clip
            // they are in; copied ones are pasted at the playhead, into the
            // clip keyframes were last selected in (else the shown
            // timeline's Global Track, its clip nearest the playhead).
            // The Harmony track's selected chords, when on the shown timeline's track.
            const bool chordsSelected = scope(timeline).harmony.shown && !harmonySelection.empty() &&
                                        harmonySelectionOf == &scope(timeline).harmony;
            if(ImGui::IsKeyPressed(ImGuiKey_A, false)) {
                // Cmd+A: every clip of the shown timeline (and every chord of
                // its Harmony track, when shown). What else was selected goes,
                // so Delete or a drag acts on what is highlighted.
                selectedTracks.clear();
                selectedClips.clear();
                globalKeySelection.clear();
                globalKeySelAnchor = -1;
                trackMarkerSelection.clear();
                for(const auto& track : scope(timeline).tracks)
                    for(const auto& clip : track.clips) selectedClips.insert({track.id, clip.id});
                harmonySelectAllRequested = scope(timeline).harmony.shown;
            } else if(ImGui::IsKeyPressed(ImGuiKey_C, false)) {
                // Chords alone: they are what Cmd+V pastes next (else clips, as before).
                harmonyCopyRequested = chordsSelected;
                harmonyPasteNext = chordsSelected && selectedClips.empty() && globalKeySelection.empty();
                if(harmonyPasteNext) {
                    // (The Harmony row copies them: harmonyCopyRequested.)
                } else if(!globalKeySelection.empty()) {
                    const RowScopeGuard copying(*this, globalKeySelScope.sequence != nullptr ? &globalKeySelScope : nullptr);
                    std::vector<size_t> indexes;
                    for(const int index : globalKeySelection)
                        if(index >= 0) indexes.push_back(static_cast<size_t>(index));
                    timeline.copyGlobalKeyframes(scope(timeline), globalKeySelTrackId, globalKeySelClipId, indexes);
                } else copySelection(timeline);
            } else if(!editLocked && ImGui::IsKeyPressed(ImGuiKey_V, false)) {
                if(harmonyPasteNext && !harmonyClipboard.empty() && scope(timeline).harmony.shown) {
                    harmonyPasteRequested = true;
                } else if(timeline.copiedGlobalKeyframeCount() > 0) {
                    const double playhead = std::max(0.0, transportState.beatPosition);
                    const bool live = globalKeySelScope.sequence == nullptr || timeline.isLiveSequence(*globalKeySelScope.sequence);
                    bool known = false;
                    if(live && !globalKeySelClipId.empty()) {
                        const RowScopeGuard at(*this, globalKeySelScope.sequence != nullptr ? &globalKeySelScope : nullptr);
                        known = timeline.getClip(scope(timeline), globalKeySelTrackId, globalKeySelClipId) != nullptr;
                    }
                    if(known) {
                        requestGlobalKeyframe = true;
                        globalKeyPaste = true;
                        globalKeyScope = globalKeySelScope;
                        globalKeyTrackId = globalKeySelTrackId;
                        globalKeyClipId = globalKeySelClipId;
                        // (A clip of an unfolded row: in its timeline's own beats.)
                        globalKeyBeat = globalKeySelScope.sequence != nullptr
                            ? std::max(0.0, globalKeySelScope.map.toSequence(playhead)) : playhead;
                    } else if(const auto* globalTrack = ofxOceanodeTimelineManager::globalTrackOf(scope(timeline))) {
                        const ofxOceanodeTimelineClip* nearestClip = nullptr;
                        double nearest = std::numeric_limits<double>::max();
                        for(const auto& candidate : globalTrack->clips) {
                            const double end = candidate.startBeat + candidate.durationBeats;
                            const double distance = playhead < candidate.startBeat ? candidate.startBeat - playhead
                                                  : playhead > end ? playhead - end : 0.0;
                            if(distance < nearest) { nearest = distance; nearestClip = &candidate; }
                        }
                        if(nearestClip != nullptr) {
                            requestGlobalKeyframe = true;
                            globalKeyPaste = true;
                            globalKeyScope = {};
                            globalKeyTrackId = globalTrack->id;
                            globalKeyClipId = nearestClip->id;
                            globalKeyBeat = playhead;
                        }
                    }
                } else pasteAtSelection(timeline, transportState.beatPosition);
            } else if(!editLocked && ImGui::IsKeyPressed(ImGuiKey_D, false) && !selectedClips.empty()) {
                // Cmd+D: the selected clips again, right after the span they
                // cover (from the earliest start to the latest end), each on
                // its own track; the copies are then what is selected, so
                // Cmd+D again goes on repeating them.
                double first = std::numeric_limits<double>::max(), last = 0.0;
                for(const auto& [trackId, clipId] : selectedClips)
                    if(const auto* clip = timeline.getClip(scope(timeline), trackId, clipId)) {
                        first = std::min(first, clip->startBeat);
                        last = std::max(last, clip->startBeat + clip->durationBeats);
                    }
                if(last > first) {
                    std::set<std::pair<std::string, std::string>> copies;
                    const auto originals = selectedClips;
                    for(const auto& [trackId, clipId] : originals) {
                        const auto* clip = timeline.getClip(scope(timeline), trackId, clipId);
                        if(clip == nullptr) continue;
                        const std::string copy = timeline.duplicateClip(scope(timeline), trackId, clipId, trackId,
                                                                        clip->startBeat + (last - first));
                        if(!copy.empty()) copies.insert({trackId, copy});
                    }
                    if(!copies.empty()) {
                        selectedTracks.clear();
                        selectedClips = std::move(copies);
                        clipSelectAnchor = *selectedClips.begin();
                    }
                }
            }
        }
    }
    // Escape: nothing selected any more (clips, tracks, markers, keyframes, chords, an editor's notes and points).
    if(ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
       !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive() &&
       !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) &&
       ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        selectedClips.clear();
        selectedTracks.clear();
        innerSelectedTracks.clear();
        trackMarkerSelection.clear();
        globalKeySelection.clear();
        globalKeySelAnchor = -1;
        harmonySelection.clear();
        laneEditors.clearSelection();   // an open editor's notes and points too
    }
    // Grouping/ungrouping is reachable two ways, per the request that
    // prompted this: a toolbar button here for whatever is currently
    // Shift+click-selected, and (see drawClipMenu below) a right-click
    // menu item on the clip itself.
    if(!editLocked && selectedClips.size() >= 2) {
        ImGui::SameLine();
        const std::string label = "Group clips (" + ofToString(selectedClips.size()) + ")##groupSelectedClips";
        if(ImGui::Button(label.c_str())) {
            timeline.groupClips(scope(timeline), std::vector<std::pair<std::string, std::string>>(
                selectedClips.begin(), selectedClips.end()));
            // Selection is left as-is (not cleared) -- the clips just
            // grouped are exactly what's still highlighted, which is the
            // most useful confirmation that the group now contains them.
        }
    } else if(!editLocked && selectedClips.size() == 1 && timeline.getGroupForClip(scope(timeline), selectedClips.begin()->first, selectedClips.begin()->second) != nullptr) {
        ImGui::SameLine();
        if(ImGui::Button("Ungroup clips##ungroupSelectedClip")) {
            timeline.ungroupClip(scope(timeline), selectedClips.begin()->first, selectedClips.begin()->second);
        }
    }

    if(targetInspectorOpen) {
        ImGui::BeginDisabled(editLocked);
        drawTargetInspector(timeline);
        ImGui::EndDisabled();
    }

    const double endBeat = getContentEndBeat(timeline);
    const float availableWidth = std::max(320.0f, ImGui::GetContentRegionAvail().x);
    const float visibleWidth = std::max(1.0f, availableWidth - kLabelWidth);
    double lastClipBeat = 0.0;
    for(const auto& track : scope(timeline).tracks)
        for(const auto& clip : track.clips) lastClipBeat = std::max(lastClipBeat, clip.startBeat + clip.durationBeats);
    if(lastClipBeat <= 0.0) lastClipBeat = timeline.beatsPerBarOf(scope(timeline)) * 4.0;
    // The widest view contains the content from beat zero, followed by the
    // same span of empty timeline. Markers, loops and the playhead do not
    // extend this clip-based zoom limit.
    const double maximumViewSeconds = std::max(0.001, 2.0 * timeline.beatToSeconds(lastClipBeat, transportState.bpm));
    const float minimumZoomScale = std::max(kMinPixelsPerSecond, static_cast<float>(visibleWidth / maximumViewSeconds));
    const float maximumZoomScale = std::max(kMaxPixelsPerSecond, minimumZoomScale);
    // A timeline shown for the first time since it was loaded opens fitted,
    // whatever zoom its file kept.
    if(const uint64_t stamp = scope(timeline).loadStamp; stamp > fittedLoadStamp) {
        fittedLoadStamp = stamp;
        requestZoomToFit = true;
    }
    if(requestZoomToFit) {
        requestZoomToFit = false;
        zoomAnchorUntil = 0.0;
        double lastBeat = 0.0;
        for(const auto& fitTrack : scope(timeline).tracks)
            for(const auto& fitClip : fitTrack.clips)
                lastBeat = std::max(lastBeat, fitClip.startBeat + fitClip.durationBeats);
        for(const auto& marker : timeline.getMarkers()) lastBeat = std::max(lastBeat, marker.beat);
        if(lastBeat <= 0.0) lastBeat = timeline.beatsPerBarOf(scope(timeline)) * 4.0;
        const double seconds = std::max(0.001, timeline.beatToSeconds(lastBeat, transportState.bpm));
        const float usable = std::max(40.0f, availableWidth - kLabelWidth - 24.0f);
        pixelsPerSecond = ofClamp(static_cast<float>(usable / seconds), minimumZoomScale, maximumZoomScale);
        timelineScrollX = 0.0f;
    }
    if(requestZoomToLoop) {
        // The loop region across the visible width, with the margin Fit
        // leaves split between its two ends. A loop longer than the widest
        // clip-based view still fits: this zooms out past that limit.
        requestZoomToLoop = false;
        double loopStartBeat = 0.0, loopEndBeat = 0.0;
        if(shownLoop(timeline, loopStartBeat, loopEndBeat) && loopEndBeat > loopStartBeat) {
            zoomAnchorUntil = 0.0;
            const double startSeconds = timeline.beatToSeconds(loopStartBeat, transportState.bpm);
            const double seconds = std::max(0.001, timeline.beatToSeconds(loopEndBeat, transportState.bpm) - startSeconds);
            const float usable = std::max(40.0f, availableWidth - kLabelWidth - 24.0f);
            pixelsPerSecond = ofClamp(static_cast<float>(usable / seconds), kMinPixelsPerSecond, maximumZoomScale);
            // Centred, when the closest zoom leaves it narrower than the view.
            const float loopWidth = static_cast<float>(seconds * pixelsPerSecond);
            timelineScrollX = std::max(0.0f, static_cast<float>(startSeconds * pixelsPerSecond) - (visibleWidth - loopWidth) * 0.5f);
        }
    }
    const float scrollbarHeight = ImGui::GetStyle().ScrollbarSize;
    // The track graph's strip, under the scrollbar: while one
    // instrument track is selected.
    channelPanelTrack.clear();
    if(selectedTracks.size() == 1)
        if(const auto* selected = timeline.getTrack(scope(timeline), *selectedTracks.begin()))
            if(((selected->isChannelTrack() || !selected->noteGroups.empty()) && trackInstrumentNode(timeline, *selected) != nullptr) ||
               (selected->isMixerTrack() && timeline.mixerOf(*selected) != nullptr))
                channelPanelTrack = selected->id;
    // The keyboard plays the selected instrument track (while none is armed):
    // the one in the window last focused.
    const bool timelineFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if(timelineFocused) timeline.setLiveTrack(scopeRef(), channelPanelTrack);
    // Its strip outlined in the mixer; a strip clicked there selects its track.
    {
        const std::string selected = selectedTracks.size() == 1 ? *selectedTracks.begin() : std::string();
        const std::string clicked = timeline.syncStripSelection(scope(timeline), selected, timelineFocused);
        if(!clicked.empty() && clicked != selected) {
            selectedClips.clear();
            selectedTracks = {clicked};
        }
    }
    // (The Dialogue row selected instead of a track: its panel takes that place.)
    if(!selectedTracks.empty() || !scope(timeline).turns.shown) dialogueSelected = false;
    const float channelPanelReserve = !channelPanelTrack.empty() ? channelPanelHeight() : dialogueSelected ? dialoguePanelHeight() : 0.0f;
    const ImVec2 timelineAreaMin = ImGui::GetCursorScreenPos();
    const ImVec2 timelineAreaMax(timelineAreaMin.x + availableWidth,
                                timelineAreaMin.y + ImGui::GetContentRegionAvail().y - scrollbarHeight - channelPanelReserve);
    bool zoomedThisFrame = false;
    auto zoomAt = [&](float scale, float anchorX) {
        const float oldScale = std::max(kMinPixelsPerSecond, pixelsPerSecond);
        // An old/saved view may already be wider than the new limit. Zooming
        // in still preserves its anchor; only zooming out applies the floor.
        const float newScale = ofClamp(scale, scale < pixelsPerSecond ? minimumZoomScale : kMinPixelsPerSecond,
                                      maximumZoomScale);
        if(newScale == pixelsPerSecond) {
            if(scale <= minimumZoomScale) timelineScrollX = 0.0f;
            return;
        }
        const double seconds = (timelineScrollX + anchorX) / oldScale;
        pixelsPerSecond = newScale;
        timelineScrollX = std::max(0.0f, static_cast<float>(seconds * newScale - anchorX));
        if(newScale == minimumZoomScale && scale < oldScale) timelineScrollX = 0.0f;
        zoomAnchorViewportX = kLabelWidth + anchorX;
        zoomAnchorUntil = ImGui::GetTime() + 0.7;
        zoomedThisFrame = true;
    };
    auto playheadViewX = [&]() {
        return static_cast<float>(timeline.beatToSeconds(transportState.beatPosition,
                                                         transportState.bpm) * pixelsPerSecond) - timelineScrollX;
    };
    auto playheadInView = [&]() { return playheadViewX() >= 0.0f && playheadViewX() <= visibleWidth; };
    // Zoom around the playhead while it is in view, else the view's centre.
    auto playheadAnchor = [&]() { return playheadInView() ? playheadViewX() : visibleWidth * 0.5f; };
    // Resolve zoom before either child draws: ruler, clips and scrollbar all
    // use the new scale and its scroll limits in the very same frame.
    const auto& wheelIO = ImGui::GetIO();
    // Only the clips and the rulers above them take the wheel, not the
    // track column on their left.
    const bool timelineHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows) &&
        hoverRect(ImVec2(timelineAreaMin.x + kLabelWidth, timelineAreaMin.y), timelineAreaMax);
    const bool wheelMoved = std::abs(wheelIO.MouseWheel) > 0.001f || std::abs(wheelIO.MouseWheelH) > 0.001f;
    // Shift + vertical swipe scrolls the tracks, applied in the viewport below.
    float wheelScrollY = 0.0f;
    // (Not over a piano roll's keyboard, or its notes with Alt: that wheel zooms its keys.)
    if(timelineHovered && !ImGui::IsAnyItemActive() && wheelMoved && !pianoPitchWheelClaimed() &&
       ImGui::GetFrameCount() - harmonyWheelFrame > 1) {
        // A pause between wheel events ends the gesture (macOS momentum
        // keeps sending them, so it stays on the locked axis).
        if(ImGui::GetTime() - lastWheelTime > kWheelGestureGap) {
            wheelAxis = WheelAxis::None;
            wheelAxisTravel = ImVec2(0.0f, 0.0f);
        }
        lastWheelTime = ImGui::GetTime();
        if(wheelAxis == WheelAxis::None) {
            // Wait for a little travel, then take the axis it mostly moved
            // along; a mouse wheel notch decides at once.
            wheelAxisTravel.x += std::abs(wheelIO.MouseWheelH);
            wheelAxisTravel.y += std::abs(wheelIO.MouseWheel);
            if(wheelAxisTravel.x + wheelAxisTravel.y >= kWheelAxisLockTravel)
                wheelAxis = wheelAxisTravel.y >= wheelAxisTravel.x ? WheelAxis::Vertical : WheelAxis::Horizontal;
        }
        // Vertical zooms at the mouse; with Shift it scrolls the tracks up
        // and down instead, with Cmd it brings the playhead to the middle of
        // the view and zooms there. Horizontal scrolls the time.
        const float anchorX = wheelIO.MousePos.x - timelineAreaMin.x - kLabelWidth;
        const float zoomScale = pixelsPerSecond * static_cast<float>(std::pow(1.12f, wheelIO.MouseWheel));
        if(wheelAxis == WheelAxis::Vertical && std::abs(wheelIO.MouseWheel) > 0.001f) {
            if(wheelIO.KeyShift) wheelScrollY = wheelIO.MouseWheel;
            else if(wheelIO.KeyCtrl || wheelIO.KeySuper) {
                timelineScrollX += playheadViewX() - visibleWidth * 0.5f;
                zoomAt(zoomScale, playheadViewX());
            }
            else zoomAt(zoomScale, anchorX);
        }
        if(wheelAxis == WheelAxis::Horizontal)
            timelineScrollX -= wheelIO.MouseWheelH * 55.0f;
    }
    const float timelineWidth = std::max(visibleWidth, beatToPixels(timeline, endBeat, transportState.bpm));
    const float contentWidth = kLabelWidth + timelineWidth;
    const float maxTimelineScrollX = std::max(0.0f, timelineWidth - visibleWidth);
    auto beatOffset = [&](double beat) { return beatToPixels(timeline, beat, transportState.bpm); };
    auto beatAtOffset = [&](float pixels) { return pixelsToBeat(timeline, pixels, transportState.bpm, endBeat); };
    // A clip drag (an edge with any tool, or the clip itself) near a side of
    // the view scrolls it that way, so the drag can go on past what is shown:
    // slowly just inside the border, faster towards it and beyond it. Only
    // once the mouse has gone that way from where it pressed: a handle
    // grabbed next to a border and dragged inwards scrolls nothing.
    const bool clipDragHeld = ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
        ((clipDragMode != ClipDragMode::None && clipDragCommitted) ||
         (innerDrag.mode != ClipDragMode::None && innerDrag.committed));
    float dragScrollStep = 0.0f;
    if(clipDragHeld) {
        const float zone = std::min(48.0f, visibleWidth * 0.2f);
        const float viewLeft = timelineAreaMin.x + kLabelWidth, viewRight = viewLeft + visibleWidth;
        const float mouseX = ImGui::GetIO().MousePos.x;
        const float pressX = clipDragMode != ClipDragMode::None ? clipDragStartMouseX : innerDrag.pressX;
        // How far into a border's zone: 0 where it starts, 1 on the border,
        // up to 2 past it.
        float depth = 0.0f, direction = 0.0f;
        if(mouseX > viewRight - zone && mouseX > pressX) { depth = (mouseX - (viewRight - zone)) / zone; direction = 1.0f; }
        else if(mouseX < viewLeft + zone && mouseX < pressX) { depth = ((viewLeft + zone) - mouseX) / zone; direction = -1.0f; }
        if(direction != 0.0f) {
            depth = std::min(depth, 2.0f);
            // Pixels per second, in whole pixels a frame (so text stays sharp).
            const float speed = 40.0f + 560.0f * depth * depth;
            dragScrollCarry += direction * speed * std::min(ImGui::GetIO().DeltaTime, 0.1f);
            dragScrollStep = std::trunc(dragScrollCarry);
            dragScrollCarry -= dragScrollStep;
        } else dragScrollCarry = 0.0f;
    } else dragScrollCarry = 0.0f;
    // Follow playhead: it runs to the view's centre, then stays there while
    // the clips scroll under it, frame by frame (whole pixels, so text stays
    // sharp). Out of view (a seek, a loop wrap), it is brought to the centre.
    // Give a manual zoom time to settle first. (A drag's scroll comes first:
    // following the playhead waits for it.)
    if(dragScrollStep != 0.0f) timelineScrollX += dragScrollStep;
    else if(followPlayhead && transportState.isPlaying && transportState.beatPosition > kHiddenPlayheadBeat + 1.0 &&
       !zoomedThisFrame && ImGui::GetTime() >= zoomAnchorUntil) {
        const float playheadX = beatOffset(transportState.beatPosition);
        const float center = visibleWidth * 0.5f;
        if(playheadX > timelineScrollX + center || playheadX < timelineScrollX)
            timelineScrollX = std::round(playheadX - center);
    }
    timelineScrollX = ofClamp(timelineScrollX, 0.0f, maxTimelineScrollX);
    // A drag reads the mouse against where beat 0 was on screen: that moves
    // with the view, whatever scrolled it (this, the wheel, the scrollbar).
    if(clipDragHeld) {
        const float scrolled = timelineScrollX - dragScrollXSeen;
        dragTimelineOriginX -= scrolled;
        innerDrag.originX -= scrolled;
    }
    dragScrollXSeen = timelineScrollX;
    auto drawZoomAnchor = [&]() {
        if(ImGui::GetTime() >= zoomAnchorUntil) return;
        const float x = ImGui::GetWindowPos().x + zoomAnchorViewportX;
        const float top = ImGui::GetWindowPos().y, bottom = top + ImGui::GetWindowSize().y;
        ImGui::GetWindowDrawList()->AddLine(ImVec2(x, top), ImVec2(x, bottom), IM_COL32(245, 195, 90, 160));
    };

    // The ruler (seconds / beats) lives in its own non-scrolling strip so it stays
    // pinned at the top while the tracks below scroll vertically.
    ImGui::BeginChild("##TimelineRulerStrip", ImVec2(0, rulerHeight()), false,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    effectiveRulerSnapBeats = adaptiveSnapDivision(rulerSnapBeats,
                                                   timeline.beatsPerBarOf(scope(timeline)),
                                                   transportState.bpm,
                                                   pixelsPerSecond);
    drawRuler(timeline, kLabelWidth, timelineWidth, endBeat, transportState.beatPosition, transportState.bpm);
    drawZoomAnchor();
    {
        // Drag the ruler's column divider to resize the pinned left column.
        // Applied from the next frame, so every row of this one stays aligned.
        // The handle is inside the left column, short of the border: nothing
        // of it is over the ruler's time zone, where a loop in point at beat
        // 0 (or a marker there) is grabbed right at that border.
        // (The gap is wider than the reach of a loop point's grab, which at
        // beat 0 extends that far into the column: see drawRuler.)
        constexpr float kColumnHandleWidth = 9.0f, kColumnHandleGap = 12.0f;
        const ImVec2 rulerPos = ImGui::GetWindowPos();
        ImGui::SetCursorScreenPos(ImVec2(rulerPos.x + kLabelWidth - kColumnHandleGap - kColumnHandleWidth, rulerPos.y));
        ImGui::InvisibleButton("##labelWidthHandle", ImVec2(kColumnHandleWidth, rulerHeight()));
        const bool hovered = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
        if(ImGui::IsItemActivated()) labelWidthDragStart = viewState.labelWidth;
        if(active) viewState.labelWidth = ofClamp(labelWidthDragStart + ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0.0f).x,
                                                  ofxOceanodeTimelineEditorUi::minLabelWidth, ofxOceanodeTimelineEditorUi::maxLabelWidth);
        if(hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
            viewState.labelWidth = ofxOceanodeTimelineEditorUi::defaultLabelWidth;
        if(hovered || active) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            if(!active) ImGui::SetTooltip("Drag to resize the left column. Double-click: default width.");
        }
        const float x = rulerPos.x + kLabelWidth - 0.5f;
        ImGui::GetWindowDrawList()->AddLine(ImVec2(x, rulerPos.y), ImVec2(x, rulerPos.y + rulerHeight()),
            active ? IM_COL32(245, 195, 90, 230) : hovered ? IM_COL32(200, 200, 210, 200) : IM_COL32(90, 90, 98, 200),
            active || hovered ? 2.0f : 1.0f);
        // Grip dots so the handle can be found without hovering: where it is grabbed.
        const float gripX = rulerPos.x + kLabelWidth - kColumnHandleGap - kColumnHandleWidth * 0.5f;
        for(int dot = -1; dot <= 1; ++dot)
            ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(gripX, rulerPos.y + rulerHeight() * 0.5f + dot * 5.0f), 1.5f,
                                                        IM_COL32(170, 170, 180, hovered || active ? 255 : 160));
    }
    ImGui::EndChild();

    ImGui::BeginChild("##TimelineViewport", ImVec2(0, -(scrollbarHeight + channelPanelReserve)), false,
                      ImGuiWindowFlags_NoScrollWithMouse);
    const float zoneLeft = ImGui::GetWindowPos().x + kLabelWidth;
    const auto dropWindowPos = ImGui::GetWindowPos();
    const auto dropWindowSize = ImGui::GetWindowSize();
    fileDropBounds.set(zoneLeft, dropWindowPos.y,
        std::max(0.0f, dropWindowSize.x - kLabelWidth - ImGui::GetStyle().ScrollbarSize),
        dropWindowSize.y);
    fileDropMainViewport = ImGui::GetWindowViewport() == ImGui::GetMainViewport();
    bindNativeFileDrops();
    if(ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && !ImGui::IsAnyItemActive() &&
       wheelIO.MousePos.x < zoneLeft && std::abs(wheelIO.MouseWheel) > 0.001f && !pianoPitchWheelClaimed())
        wheelScrollY = wheelIO.MouseWheel;
    if(wheelScrollY != 0.0f)
        ImGui::SetScrollY(std::max(0.0f, ImGui::GetScrollY() - wheelScrollY * 55.0f));
    // The wheel gesture may have changed the scale this frame. Refresh the
    // derived snap before handling timeline input.
    effectiveRulerSnapBeats = adaptiveSnapDivision(rulerSnapBeats,
                                                   timeline.beatsPerBarOf(scope(timeline)),
                                                   transportState.bpm,
                                                   pixelsPerSecond);
    fileDropOriginX = zoneLeft - timelineScrollX;
    fileDropBpm = transportState.bpm;
    fileDropEndBeat = endBeat;
    // Locked: the tracks, clips and editors below are drawn read-only (the
    // wheel and the scrollbars, handled above, still move the view).
    auto viewportLock = std::make_unique<ReadOnlyInputGuard>(editLocked);
    if(auto lane = shownBpmLaneTarget(timeline); lane.points != nullptr && *lane.visible)
        bpmEditor.draw(lane, editorView(timeline, transportState.bpm, endBeat), contentWidth, transportState.beatPosition);
    harmonyRowClicked = false;
    if(scope(timeline).harmony.shown)
        drawHarmonyRow(timeline, editorView(timeline, transportState.bpm, endBeat), contentWidth, transportState.beatPosition,
                       transportState.isPlaying);
    if(scope(timeline).turns.shown)
        drawDialogueRow(timeline, editorView(timeline, transportState.bpm, endBeat), contentWidth, transportState.beatPosition);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    // Reset once per frame, before any track's handleClip can set it --
    // unlike the per-track clipInteractionClaimedThisFrame below, this one
    // has to survive across every track's iteration so the "clicked empty
    // space" deselect check after the loop knows whether *any* clip on
    // *any* track already claimed this frame's click.
    anyClipInteractionClaimedThisFrame = false;
    bool emptyTrackAreaClickedThisFrame = false;
    // (A click on the Harmony track keeps the selected track: its chords play on it.)
    bool trackPadClickedThisFrame = harmonyRowClicked;
    clipScreenRects.clear(); // refilled by drawClip below, for box selection
    trackMarkerScreenRects.clear(); // refilled by the Marker Track's row, for the same box
    clipDropRows.clear();    // refilled per clip row below, for Cmd+drag duplicate

    // Clip chance knob drag: 150 px of travel covers 0..100% (Shift: 4x finer).
    if(!chanceDragClipId.empty()) {
        if(ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            const float pixelsPerUnit = ImGui::GetIO().KeyShift ? 600.0f : 150.0f;
            const float chance = ofClamp(chanceDragStartValue + (chanceDragStartMouseY - ImGui::GetIO().MousePos.y) / pixelsPerUnit, 0.0f, 1.0f);
            const RowScopeGuard dragging(*this, chanceDragScope.sequence != nullptr ? &chanceDragScope : nullptr);
            timeline.setClipChance(scope(timeline), chanceDragTrackId, chanceDragClipId, std::round(chance * 100.0f) / 100.0f);
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
            ImGui::SetTooltip("Clip chance: %d%%", static_cast<int>(std::round(chance * 100.0f)));
        } else {
            chanceDragClipId.clear();
            chanceDragTrackId.clear();
            chanceDragScope = {};
        }
    }
    // Gain knob drag: 150 px of travel covers the knob (Shift: 4x finer).
    if(!gainDragClipId.empty()) {
        auto* clip = timeline.getClip(scope(timeline), gainDragTrackId, gainDragClipId);
        if(clip != nullptr && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            const float pixelsPerUnit = ImGui::GetIO().KeyShift ? 600.0f : 150.0f;
            const float gain = waveGainAtTravel(gainDragStartTravel + (gainDragStartMouseY - ImGui::GetIO().MousePos.y) / pixelsPerUnit);
            clip->waveGain = std::round(gain * 100.0f) / 100.0f;
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
            ImGui::SetTooltip("Clip gain: %s", waveGainText(clip->waveGain).c_str());
        } else {
            gainDragClipId.clear();
            gainDragTrackId.clear();
        }
    }
    // Fade handle drag: the fade ends where the mouse is, on the grid; its
    // bend follows the mouse along the fade and gets sharper upward.
    if(!fadeDragClipId.empty()) {
        auto* clip = timeline.getClip(scope(timeline), fadeDragTrackId, fadeDragClipId);
        if(clip != nullptr && ImGui::IsMouseDown(ImGuiMouseButton_Left) && fadeTensionDrag) {
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            auto& tension = fadeDragOut ? clip->waveFadeOutTension : clip->waveFadeInTension;
            // A fade out's curve runs from its silent end, at the clip's right.
            const float along = (mouse.x - fadeTensionDragStart.x) / fadeTensionDragWidth * (fadeDragOut ? -1.0f : 1.0f);
            tension.inflection = ofClamp(fadeTensionDragInitial.inflection + along, 0.01f, 0.99f);
            const float steepnessDelta = -(mouse.y - fadeTensionDragStart.y) / std::max(1.0f, fadeTensionDragHeight / 3.0f);
            tension.steepness = ofClamp(fadeTensionDragInitial.steepness * std::exp(steepnessDelta * 0.5f), 0.1f, 10.0f);
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
            ImGui::SetTooltip("Fade %s curve: bend at %d%%, steepness %.2f", fadeDragOut ? "out" : "in",
                              static_cast<int>(std::round(tension.inflection * 100.0f)), tension.steepness);
        } else if(clip != nullptr && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            const double raw = beatAtOffset(ImGui::GetIO().MousePos.x - fadeDragOriginX);
            const double beat = ImGui::GetIO().KeyShift ? raw : snapBeat(raw);
            const double end = clip->startBeat + clip->durationBeats;
            timeline.setWaveClipFades(scope(timeline), fadeDragTrackId, fadeDragClipId,
                fadeDragOut ? clip->waveFadeInBeats : beat - clip->startBeat,
                fadeDragOut ? end - beat : clip->waveFadeOutBeats);
            const double beats = fadeDragOut ? clip->waveFadeOutBeats : clip->waveFadeInBeats;
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            ImGui::SetTooltip("Fade %s: %.2f beats (%.2f s)", fadeDragOut ? "out" : "in", beats,
                              beats * 60.0 / std::max(1.0f, transportState.bpm));
        } else {
            fadeDragClipId.clear();
            fadeDragTrackId.clear();
            fadeTensionDrag = false;
        }
    }

    trackHeaderRows.clear();
    const auto& arrangement = scope(timeline);
    auto rememberTrackEditor = [&]() {
        if(innerEditorOpen()) return;
        if(editorState.clipEditorOpen) {
            editorState.openTrackIds.insert(editorState.editorTrackId);
            editorState.lastClipForTrack[editorState.editorTrackId] = editorState.editorClipId;
        } else editorState.openTrackIds.erase(editorState.editorTrackId);
    };
    rememberTrackEditor();
    for(auto it = editorState.openTrackIds.begin(); it != editorState.openTrackIds.end();) {
        if(timeline.getTrack(scope(timeline), *it) == nullptr) it = editorState.openTrackIds.erase(it);
        else ++it;
    }
    // A press on a header pad may become a drag (reorder / into a folder).
    auto beginHeaderDrag = [&](const ofxOceanodeTimelineTrack& pressed) {
        trackHeaderDragId = pressed.id;
        trackHeaderDragStart = ImGui::GetIO().MousePos;
        trackHeaderDragging = false;
        trackHeaderDragKeptSelection = false;
    };
    // A press on a track's or a folder's pad selects it: alone, added to or
    // taken from the others (Cmd/Ctrl held), or with every track shown from
    // the last one clicked to it (Shift held). On one of several
    // selected tracks it keeps them all, so a drag moves them together; a
    // click without a drag then selects it alone (on release, see the
    // header drag).
    auto pressHeaderPad = [&](const ofxOceanodeTimelineTrack& pressed) {
        const auto& io = ImGui::GetIO();
        bool keptSelection = false;
        const auto& tracks = scope(timeline).tracks;
        auto indexOf = [&](const std::string& id) {
            const auto found = std::find_if(tracks.begin(), tracks.end(), [&](const auto& each) { return each.id == id; });
            return found == tracks.end() ? -1 : static_cast<int>(found - tracks.begin());
        };
        // (Inside a collapsed folder: not shown, so not in a range.)
        auto shown = [&](const ofxOceanodeTimelineTrack& each) {
            for(const auto* parent = timeline.getTrack(scope(timeline), each.parentId); parent != nullptr;
                parent = timeline.getTrack(scope(timeline), parent->parentId))
                if(parent->collapsed) return false;
            return true;
        };
        const int from = trackSelectAnchor.empty() ? -1 : indexOf(trackSelectAnchor);
        const int to = indexOf(pressed.id);
        if(io.KeyShift && from >= 0 && to >= 0) {
            // (The rows are drawn in the order of the list: tracks and folders.)
            for(int index = std::min(from, to); index <= std::max(from, to); ++index)
                if(shown(tracks[static_cast<size_t>(index)])) selectedTracks.insert(tracks[static_cast<size_t>(index)].id);
        } else if(io.KeyShift || io.KeyCtrl || io.KeySuper) {
            if(selectedTracks.count(pressed.id)) selectedTracks.erase(pressed.id);
            else selectedTracks.insert(pressed.id);
            trackSelectAnchor = pressed.id;
        } else if(selectedTracks.size() > 1 && selectedTracks.count(pressed.id)) {
            keptSelection = true;
            trackSelectAnchor = pressed.id;
        } else {
            selectedTracks = {pressed.id};
            trackSelectAnchor = pressed.id;
        }
        beginHeaderDrag(pressed);
        trackHeaderDragKeptSelection = keptSelection;
    };
    // ---- Pad layout, the same for a track, a folder and a row of an
    // unfolded macro ----
    // First row, at the top of the pad. From the left: fold arrow, colour,
    // name, then (a track's) settings and + buttons. Against the right
    // edge: M and S. A second row under it is for what only one kind of
    // track has, against the right edge too.
    struct PadRow {
        float arrowX = 0.0f, swatchX = 0.0f, nameX = 0.0f; // from the left
        float muteX = 0.0f, right = 0.0f;                  // M (S follows it), and where S ends
        float y = 0.0f, secondY = 0.0f;                    // top of each row's text and buttons
        bool hasSecondRow = false;                         // the pad is tall enough for it
        ImVec2 swatchSize;                                 // as big as the S button
    };
    auto padRow = [&](const ImVec2& rowMin, const ImVec2& rowMax, float indent) {
        const auto& style = ImGui::GetStyle();
        const float fontSize = ImGui::GetFontSize();
        PadRow row;
        row.swatchSize = ImVec2(ImGui::CalcTextSize("S").x + style.FramePadding.x * 2.0f, fontSize);
        row.arrowX = rowMin.x + indent + 5.0f;
        row.swatchX = rowMin.x + indent + kPadArrowSlot;
        row.nameX = row.swatchX + row.swatchSize.x + style.ItemSpacing.x;
        row.right = rowMin.x + kLabelWidth - kPadRightMargin;
        row.muteX = row.right - smallButtonReserve("M") - smallButtonReserve("S") + style.ItemSpacing.x;
        // Never lower than centred, in a pad too short for the top margin.
        row.y = rowMin.y + std::min(kPadRowTop, std::max(0.0f, (rowMax.y - rowMin.y - fontSize) * 0.5f));
        row.secondY = row.y + fontSize + kPadRowGap;
        row.hasSecondRow = row.secondY + fontSize <= rowMax.y - 1.0f;
        return row;
    };
    auto overPadSwatch = [&](const PadRow& row) {
        return ImGui::IsMouseHoveringRect(ImVec2(row.swatchX, row.y),
                                          ImVec2(row.swatchX + row.swatchSize.x, row.y + row.swatchSize.y));
    };
    // The colour swatch of a pad's first row: a click opens a picker on it.
    // True (with the colour picked) while the picker changes it.
    // A ColorButton with its own picker popup: ColorEdit4 with a local
    // temporary swatch was easy to click past and appeared non-persistent.
    auto padColorSwatch = [&](const std::string& id, const ofColor& current, const PadRow& row, ofColor& picked) {
        const std::string popupId = "##trackColorPopup" + id;
        const ImVec4 color(current.r / 255.0f, current.g / 255.0f, current.b / 255.0f, current.a / 255.0f);
        ImGui::SetCursorScreenPos(ImVec2(row.swatchX, row.y));
        ImGui::SetNextItemAllowOverlap();
        if(ImGui::ColorButton(("##trackColorButton" + id).c_str(), color, ImGuiColorEditFlags_NoTooltip, row.swatchSize))
            ImGui::OpenPopup(popupId.c_str());
        bool changed = false;
        if(ImGui::BeginPopup(popupId.c_str())) {
            float rgba[4] = {color.x, color.y, color.z, color.w};
            if(ImGui::ColorPicker4("##picker", rgba, ImGuiColorEditFlags_AlphaBar)) {
                auto channel = [](float value) { return static_cast<unsigned char>(ofClamp(value * 255.0f, 0.0f, 255.0f)); };
                picked = ofColor(channel(rgba[0]), channel(rgba[1]), channel(rgba[2]), channel(rgba[3]));
                changed = true;
            }
            ImGui::EndPopup();
        }
        return changed;
    };
    // ---- A Global Track clip's keyframes: on its own track, and wherever a
    // macro clip plays its timeline (a row of an unfolded macro track, a
    // macro clip's preview) ----
    // map: where the clip's timeline plays on the one shown (the identity for
    // a clip of the timeline shown); originX: screen x of beat 0.
    auto globalKeyCycles = [&](const ofxOceanodeTimelineClip& clip) {
        return clip.repeatContent
            ? std::max(1, static_cast<int>(std::ceil(clip.durationBeats / std::max(1e-6, cycleDuration(clip))))) : 1;
    };
    // Whether a keyframe of a Global Track plays at a beat of its timeline:
    // "+ Key" there overwrites it.
    auto globalKeyAtBeat = [&](const ofxOceanodeTimelineTrack& keyTrack, double beat) {
        for(const auto& keyClip : keyTrack.clips) {
            const double clipEnd = keyClip.startBeat + keyClip.durationBeats;
            if(keyClip.globalKeyframes.empty() || beat < keyClip.startBeat - 1e-6 || beat > clipEnd + 1e-6) continue;
            // Only the repeats around the beat.
            const int cycles = globalKeyCycles(keyClip);
            const int around = static_cast<int>(std::floor((beat - keyClip.startBeat) / std::max(1e-6, cycleDuration(keyClip))));
            for(int cycle = std::max(0, around - 1); cycle <= around + 1 && cycle < cycles; ++cycle)
                for(const auto& keyframe : keyClip.globalKeyframes)
                    if(std::abs(sourceToTimelineBeat(keyClip, keyframe.beat, cycle) - beat) < 1.0 / 960.0) return true;
        }
        return false;
    };
    // "+ Key" while the playhead is on a keyframe: filled with the track's
    // colour, its label black or white, whichever reads on it. Four style
    // colours, popped by the caller.
    auto pushKeyAtPlayheadStyle = [&](const ofColor& c) {
        auto towardsWhite = [&](float amount) {
            auto channel = [&](unsigned char value) { return static_cast<int>(value + (255.0f - value) * amount); };
            return IM_COL32(channel(c.r), channel(c.g), channel(c.b), 255);
        };
        const float luminance = 0.299f * c.r + 0.587f * c.g + 0.114f * c.b;
        ImGui::PushStyleColor(ImGuiCol_Button, towardsWhite(0.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, towardsWhite(0.2f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, towardsWhite(0.35f));
        ImGui::PushStyleColor(ImGuiCol_Text, luminance > 150.0f ? IM_COL32(20, 20, 25, 255) : IM_COL32(245, 245, 250, 255));
    };
    // The selected keyframes of a clip (null: none). at: the placement of
    // the unfolded row the clip is on (null: a clip of the timeline shown).
    auto globalKeySelectionIn = [&](const ofxOceanodeTimelineSequence* sequence, const std::string& trackId,
                                    const std::string& clipId) -> const std::set<int>* {
        return !globalKeySelection.empty() && globalKeySelScope.sequence == sequence && globalKeySelTrackId == trackId &&
               globalKeySelClipId == clipId ? &globalKeySelection : nullptr;
    };
    // A click on keyframe `key`: alone, toggled among the others, (a
    // right-click) alone unless it is one of those selected, or with every
    // keyframe from the last one clicked in that clip to it.
    enum class GlobalKeySelect { Only, Toggle, Keep, Range };
    auto selectGlobalKey = [&](const RowScope* at, const std::string& trackId, const std::string& clipId, int key,
                               GlobalKeySelect how) {
        const auto* sequence = at != nullptr ? at->sequence : nullptr;
        if(globalKeySelScope.sequence != sequence || globalKeySelTrackId != trackId || globalKeySelClipId != clipId) {
            globalKeySelection.clear();
            globalKeySelAnchor = -1;
            globalKeySelScope = at != nullptr ? *at : RowScope{};
            globalKeySelTrackId = trackId;
            globalKeySelClipId = clipId;
        }
        if(how == GlobalKeySelect::Range && globalKeySelAnchor >= 0) {
            // (Keyframes are kept in beat order: the indexes between are the keyframes between.)
            for(int index = std::min(globalKeySelAnchor, key); index <= std::max(globalKeySelAnchor, key); ++index)
                globalKeySelection.insert(index);
            globalKeySelectedThisFrame = true;
            return;
        }
        globalKeySelAnchor = key;
        if(how == GlobalKeySelect::Toggle || how == GlobalKeySelect::Range) {
            if(globalKeySelection.count(key)) globalKeySelection.erase(key);
            else globalKeySelection.insert(key);
        } else if(how == GlobalKeySelect::Only || !globalKeySelection.count(key)) {
            globalKeySelection = {key};
        }
        globalKeySelectedThisFrame = true;
    };
    // The valid ones, for the clip's menu.
    auto selectedGlobalKeysOf = [&](const ofxOceanodeTimelineSequence* sequence, const std::string& trackId,
                                    const ofxOceanodeTimelineClip& clip) {
        std::vector<size_t> keys;
        if(const auto* selection = globalKeySelectionIn(sequence, trackId, clip.id))
            for(const int index : *selection)
                if(index >= 0 && index < static_cast<int>(clip.globalKeyframes.size())) keys.push_back(static_cast<size_t>(index));
        return keys;
    };
    // Drawn inside [left, right] of the band [top, bottom] (clipped from
    // clipTop): a line and a diamond each, where they play, and the easing
    // between two of them with its handle. compact (a macro clip's preview):
    // a line each, nothing else.
    auto drawGlobalKeys = [&](const ofxOceanodeTimelineClip& clip, const ofxOceanodeTimelineTimeMap& map, float originX,
                              float left, float right, float clipTop, float top, float bottom, ImU32 curveInk,
                              int firstCycle, int lastCycle, int draggedKey, int draggedEase, bool compact,
                              const std::set<int>* selected = nullptr) {
        const float radius = ofClamp((bottom - top) * 0.3f, 3.0f, 6.0f);
        const int cycles = globalKeyCycles(clip);
        const double clipEnd = clip.startBeat + clip.durationBeats;
        auto xOf = [&](double beat) { return originX + beatOffset(map.toTimeline(beat)); };
        dl->PushClipRect(ImVec2(left, clipTop), ImVec2(right, bottom), true);
        // Keyframes alternate between the bottom and the top of the
        // row, only so the curve between two of them shows the easing
        // of that transition: the levels mean nothing else.
        const float low = bottom - radius - 1.0f, high = std::min(low, top + radius + 1.0f);
        auto levelY = [&](size_t index) { return index % 2 == 0 ? low : high; };
        const size_t keyCount = clip.globalKeyframes.size();
        for(int cycle = firstCycle; cycle < cycles && cycle <= lastCycle; ++cycle) {
            for(size_t index = 0; index < keyCount; ++index) {
                const auto& keyframe = clip.globalKeyframes[index];
                const double beat = sourceToTimelineBeat(clip, keyframe.beat, cycle);
                const float x = xOf(beat);
                if(index + 1 < keyCount && !compact) {
                    const float xa = x, xb = xOf(sourceToTimelineBeat(clip, clip.globalKeyframes[index + 1].beat, cycle));
                    if(xb > xa + 1.0f && xb >= left && xa <= right && beat >= clip.startBeat - 1e-6 && beat <= clipEnd + 1e-6) {
                        // Only the part on screen, a point every few pixels.
                        const float width = xb - xa;
                        const float from = ofClamp((left - xa) / width, 0.0f, 1.0f), to = ofClamp((right - xa) / width, 0.0f, 1.0f);
                        const int steps = ofClamp(static_cast<int>((to - from) * width / 3.0f), 2, 256);
                        const float ya = levelY(index), yb = levelY(index + 1);
                        auto pointAt = [&](float t) {
                            const float shaped = ofxOceanodeTimelineCurve::sigmoidFlex(t, keyframe.ease.inflection, keyframe.ease.steepness);
                            return ImVec2(xa + width * t, ya + (yb - ya) * shaped);
                        };
                        ImVec2 previous = pointAt(from);
                        for(int step = 1; step <= steps; ++step) {
                            const ImVec2 point = pointAt(from + (to - from) * step / steps);
                            dl->AddLine(previous, point, curveInk, 1.5f);
                            previous = point;
                        }
                        // Its handle, where the transition is half way.
                        if(width >= 16.0f) {
                            const ImVec2 handle(xa + width * ofClamp(keyframe.ease.inflection, 0.01f, 0.99f), (low + high) * 0.5f);
                            const bool neutral = std::abs(keyframe.ease.inflection - 0.5f) < 1e-4f && std::abs(keyframe.ease.steepness - 1.0f) < 1e-4f;
                            const bool dragged = static_cast<int>(index) == draggedEase;
                            dl->AddCircleFilled(handle, 3.5f, dragged ? IM_COL32(255, 255, 255, 255)
                                                             : neutral ? IM_COL32(20, 20, 20, 230) : curveInk);
                            dl->AddCircle(handle, 3.5f, neutral ? curveInk : IM_COL32(20, 20, 20, 230), 0, 1.0f);
                        }
                    }
                }
                if(beat < clip.startBeat - 1e-6 || beat > clipEnd + 1e-6) continue;
                if(x < left - radius || x > right + radius) continue;
                if(compact) {
                    dl->AddLine(ImVec2(x, top), ImVec2(x, bottom), curveInk, 1.0f);
                    continue;
                }
                const ImU32 ink = static_cast<int>(index) == draggedKey ? IM_COL32(255, 255, 255, 255) : curveInk;
                const float y = levelY(index);
                dl->AddLine(ImVec2(x, top), ImVec2(x, bottom), IM_COL32(255, 255, 255, 60), 1.0f);
                dl->AddQuadFilled(ImVec2(x, y - radius), ImVec2(x + radius, y), ImVec2(x, y + radius),
                                  ImVec2(x - radius, y), ink);
                dl->AddQuad(ImVec2(x, y - radius), ImVec2(x + radius, y), ImVec2(x, y + radius),
                            ImVec2(x - radius, y), IM_COL32(20, 20, 20, 220), 1.0f);
                if(selected != nullptr && selected->count(static_cast<int>(index)) > 0) {
                    // A selected one: a white frame around its diamond, its line brighter.
                    const float ring = radius + 2.5f;
                    dl->AddLine(ImVec2(x, top), ImVec2(x, bottom), IM_COL32(255, 255, 255, 150), 1.0f);
                    dl->AddQuad(ImVec2(x, y - ring), ImVec2(x + ring, y), ImVec2(x, y + ring),
                                ImVec2(x - ring, y), IM_COL32(255, 255, 255, 255), 2.0f);
                }
            }
        }
        dl->PopClipRect();
    };
    // What of them is under the mouse, among those drawn inside [left, right].
    struct GlobalKeyHit {
        int key = -1;           // the keyframe
        double beat = 0.0;      // where it plays, on the timeline shown
        int ease = -1;          // else the transition whose easing handle it is
        float easeWidth = 1.0f; // that transition's width on screen
    };
    auto hitGlobalKeys = [&](const ofxOceanodeTimelineClip& clip, const ofxOceanodeTimelineTimeMap& map, float originX,
                             float left, float right, float top, float bottom) {
        GlobalKeyHit hit;
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const int cycles = std::min(globalKeyCycles(clip), 4096);
        auto xOf = [&](double sourceBeat, int cycle) {
            return originX + beatOffset(map.toTimeline(sourceToTimelineBeat(clip, sourceBeat, cycle)));
        };
        float nearest = 7.0f;
        for(int cycle = 0; cycle < cycles; ++cycle)
            for(size_t index = 0; index < clip.globalKeyframes.size(); ++index) {
                const float x = xOf(clip.globalKeyframes[index].beat, cycle);
                if(x < left - 1.0f || x > right + 1.0f) continue;
                const float distance = std::abs(mouse.x - x);
                if(distance < nearest) {
                    nearest = distance;
                    hit.key = static_cast<int>(index);
                    hit.beat = map.toTimeline(sourceToTimelineBeat(clip, clip.globalKeyframes[index].beat, cycle));
                }
            }
        if(hit.key >= 0 || clip.globalKeyframes.size() < 2) return hit;
        // A transition's easing handle (or Alt anywhere on the
        // transition, as on a Curve lane's segment).
        const float radius = ofClamp((bottom - top) * 0.3f, 3.0f, 6.0f);
        const float low = bottom - radius - 1.0f, high = std::min(low, top + radius + 1.0f);
        const float handleY = (low + high) * 0.5f;
        for(int cycle = 0; cycle < cycles && hit.ease < 0; ++cycle)
            for(size_t index = 0; index + 1 < clip.globalKeyframes.size(); ++index) {
                const auto& keyframe = clip.globalKeyframes[index];
                const float xa = xOf(keyframe.beat, cycle);
                const float xb = xOf(clip.globalKeyframes[index + 1].beat, cycle);
                if(xb - xa < 16.0f) continue;
                const float handleX = xa + (xb - xa) * ofClamp(keyframe.ease.inflection, 0.01f, 0.99f);
                const bool onHandle = std::abs(mouse.x - handleX) <= 7.0f && std::abs(mouse.y - handleY) <= 7.0f;
                const bool withAlt = ImGui::GetIO().KeyAlt && mouse.x > xa && mouse.x < xb;
                if(!onHandle && !withAlt) continue;
                hit.ease = static_cast<int>(index);
                hit.easeWidth = xb - xa;
                break;
            }
        return hit;
    };
    // Its tooltip, and a left click on it (canClick: nothing else took it):
    // drag a keyframe to move it, double-click to go there; drag an easing
    // handle to shape it, double-click for linear. at: the placement of the
    // unfolded row the clip is on (null: a clip of the timeline shown).
    // Hovered: nothing else on the clip answers the mouse, but a right-click.
    enum class GlobalKeyGesture { None, Hovered, Clicked };
    auto handleGlobalKeys = [&](const RowScope* at, const std::string& trackId, const ofxOceanodeTimelineClip& clip,
                                const GlobalKeyHit& hit, float originX, bool canClick) {
        if(hit.key < 0 && hit.ease < 0) return GlobalKeyGesture::None;
        const bool clicked = canClick && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
        if(clicked) {
            globalKeyEditScope = at != nullptr ? *at : RowScope{};
            globalKeyEditTrackId = trackId;
            globalKeyEditClipId = clip.id;
        }
        if(hit.key >= 0) {
            const auto& keyframe = clip.globalKeyframes[static_cast<size_t>(hit.key)];
            ImGui::SetTooltip("Keyframe %d of %zu: %zu parameters\nDrag to move. Double-click: playhead here.\n"
                              "Click to select, Cmd/Ctrl-click to add or remove, Shift-click for a range:\nthe selected ones drag together. Right-click: copy, paste, delete.",
                              hit.key + 1, clip.globalKeyframes.size(), keyframe.values ? keyframe.values->size() : size_t(0));
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            if(!clicked) return GlobalKeyGesture::Hovered;
            // Cmd/Ctrl: in or out of the selection; Shift: every one from
            // the last clicked to it. Nothing else.
            const auto& io = ImGui::GetIO();
            if(io.KeyShift || io.KeyCtrl || io.KeySuper) {
                selectGlobalKey(at, trackId, clip.id, hit.key, io.KeyShift ? GlobalKeySelect::Range : GlobalKeySelect::Toggle);
                return GlobalKeyGesture::Clicked;
            }
            // One of several selected: they stay selected, to be dragged
            // together (a click without a drag selects it alone, on release).
            selectGlobalKey(at, trackId, clip.id, hit.key, GlobalKeySelect::Keep);
            if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) seekShownTimeline(timeline, hit.beat);
            else {
                globalKeyDragIndex = hit.key;
                globalKeyDragOriginX = originX;
                globalKeyDragMoved = false;
            }
            return GlobalKeyGesture::Clicked;
        }
        const auto& ease = clip.globalKeyframes[static_cast<size_t>(hit.ease)].ease;
        ImGui::SetTooltip("Easing from keyframe %d to %d (bend at %d%%, steepness %.2f)\n"
                          "Drag sideways: where it bends. Up / down: how sharply.\nDouble-click: linear.",
                          hit.ease + 1, hit.ease + 2, static_cast<int>(std::round(ease.inflection * 100.0f)), ease.steepness);
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        if(!clicked) return GlobalKeyGesture::Hovered;
        if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) globalEaseResetIndex = hit.ease;
        else {
            globalEaseDragIndex = hit.ease;
            globalEaseDragStart = ImGui::GetIO().MousePos;
            globalEaseDragWidth = hit.easeWidth;
            globalEaseDragInitial = ease;
        }
        return GlobalKeyGesture::Clicked;
    };

    // ---- A Wave clip's waveform: on its own track, and wherever a macro
    // clip plays its timeline ----
    // Its envelope (see drawWaveClipWaveform) in the band [top, bottom],
    // inside [left, right]; map and originX as for a Global Track's
    // keyframes. A wave clip plays its sound once over its length, so the
    // cycles are not used.
    auto drawWaveform = [&](const ofxOceanodeTimelineClip& clip, const ofxOceanodeTimelineTimeMap& map, float originX,
                            float left, float right, float top, float bottom, ImU32 ink, int, int) {
        drawWaveClipWaveform(dl, clip, transportState.bpm, originX + beatOffset(map.toTimeline(clip.startBeat)),
                             originX + beatOffset(map.toTimeline(clip.startBeat + clip.durationBeats)),
                             left, right, top + 1.0f, bottom - 1.0f, ink);
    };

    // A clip of a macro timeline where a placement plays it, inside
    // [left, right] of the row [y1, y2] (originX: screen x of beat 0): its
    // lanes previewed in bands (a Global Track's clip: its keyframes; a Wave
    // clip: its waveform); a macro inside, or a muted clip, as a bar.
    // With chrome (an unfolded row) it is drawn as a clip, name included.
    // onlyLaneId (a parameter's row): that lane alone.
    // Returns its screen span, empty when it is not in [left, right].
    auto drawPlacedClip = [&](ofxOceanodeTimelineSequence& shown, const ofxOceanodeTimelineTrack& innerTrack,
                              const ofxOceanodeTimelineClip& innerClip, const ofxOceanodeTimelineTimeMap& map,
                              float originX, float left, float right, float y1, float y2, bool chrome,
                              bool highlighted, const std::string& onlyLaneId = std::string()) -> std::pair<float, float> {
        // The inner clip as this placement plays it, in beats of the timeline shown.
        ofxOceanodeTimelineClip placed = ofxOceanodeTimelineClipTime::contentOffset(innerClip) > 0.0 ? timeline.clipAsPlayed(innerClip) : innerClip;
        placed.startBeat = map.toTimeline(innerClip.startBeat);
        placed.durationBeats = innerClip.durationBeats * map.ratio;
        if(placed.repeatContent) placed.contentStretch = ofxOceanodeTimelineClipTime::stretch(innerClip) * map.ratio;
        const double placedEnd = placed.startBeat + placed.durationBeats;
        const float x1 = std::max(left, originX + beatOffset(placed.startBeat));
        const float x2 = std::min(right, originX + beatOffset(placedEnd));
        if(x2 <= x1 || placedEnd <= beatAtOffset(left - originX) || placed.startBeat >= beatAtOffset(right - originX)) return {0.0f, 0.0f};
        // Only the repeats on screen (as for any clip).
        int innerFirst = 0, innerLast = 0;
        if(placed.repeatContent) {
            const double innerCycle = std::max(1e-6, cycleDuration(placed));
            innerFirst = std::max(0, static_cast<int>(std::floor((beatAtOffset(x1 - originX) - placed.startBeat) / innerCycle)));
            innerLast = static_cast<int>(std::min(1e9, std::ceil((beatAtOffset(x2 - originX) - placed.startBeat) / innerCycle)));
        }
        const auto previewView = editorView(timeline, transportState.bpm, endBeat);
        const auto& color = innerTrack.color;
        dl->PushClipRect(ImVec2(x1, y1), ImVec2(x2, y2), true);
        float contentTop = y1;
        if(chrome) {
            // A title band over a plot area half as bright, and the chance
            // knob in its corner. The clip is its track's colour, 25% darker,
            // whatever its state: the one being edited or dragged gets an
            // outline (below), never a washed-out fill.
            const ImU32 clipFill = IM_COL32(static_cast<int>(color.r * 0.75f), static_cast<int>(color.g * 0.75f),
                                            static_cast<int>(color.b * 0.75f), innerClip.muted ? 45 : 255);
            dl->AddRectFilled(ImVec2(x1 + 1.0f, y1), ImVec2(x2 - 1.0f, y2), clipFill);
            if(y2 - y1 >= 30.0f && x2 - x1 > 30.0f) {
                contentTop = std::min(y2, y1 + 6.0f + ImGui::GetTextLineHeight());
                dl->AddRectFilled(ImVec2(x1 + 1.0f, contentTop), ImVec2(x2 - 1.0f, y2), IM_COL32(0, 0, 0, 128));
                ImVec2 knobCenter;
                float knobRadius = 0.0f;
                const bool knob = !innerTrack.isMacroTrack() && !innerTrack.isMorphTrack &&
                                  chanceKnob(x1, x2, y1 - 3.0f, y2 + 3.0f, knobCenter, knobRadius);
                std::string label = innerClip.name + (innerClip.muted ? " [Muted]" : "");
                if(innerClip.chance < 1.0f && !innerTrack.isMorphTrack)
                    label += " " + ofToString(static_cast<int>(std::round(innerClip.chance * 100.0f))) + "%";
                dl->PushClipRect(ImVec2(x1, y1), ImVec2(knob ? knobCenter.x - knobRadius - 3.0f : x2, contentTop), true);
                // Its name: dark on a light band, light on a dark one (a muted clip's band is the row showing through).
                dl->AddText(ImVec2(x1 + 5.0f, y1 + 3.0f),
                            readableTextColor(blendOver(clipFill, mutedTrackColor(color, 0.09f))), label.c_str());
                dl->PopClipRect();
                if(knob) drawChanceKnob(dl, innerClip.chance, chanceDragScope.sequence == &shown &&
                                        chanceDragTrackId == innerTrack.id && chanceDragClipId == innerClip.id, knobCenter, knobRadius);
            }
        } else {
            dl->AddRectFilled(ImVec2(x1, y1), ImVec2(x2, y2), IM_COL32(color.r, color.g, color.b, 70));
        }
        if(innerTrack.isGlobalTrack && (chrome || !innerClip.muted)) {
            // Its keyframes, where this placement plays them (the clip's own
            // beats through the map: a rotated clip's keyframes wrap with it).
            if(innerClip.globalKeyframes.empty()) {
                if(chrome && y2 - contentTop >= ImGui::GetTextLineHeight())
                    dl->AddText(ImVec2(x1 + 6.0f, (contentTop + y2 - ImGui::GetTextLineHeight()) * 0.5f), IM_COL32(255, 255, 255, 120),
                                "No keyframes yet: + Key stores the macro at the playhead");
            } else {
                const bool editingHere = globalKeyEditScope.sequence == &shown && globalKeyEditTrackId == innerTrack.id &&
                    globalKeyEditClipId == innerClip.id;
                drawGlobalKeys(innerClip, map, originX, x1, x2, contentTop, contentTop, y2, IM_COL32(color.r, color.g, color.b, 255),
                               innerFirst, innerLast, editingHere ? globalKeyDragIndex : -1,
                               editingHere ? globalEaseDragIndex : -1, !chrome,
                               globalKeySelectionIn(&shown, innerTrack.id, innerClip.id));
            }
        } else if(innerTrack.isWaveTrack && !innerClip.muted) {
            // Its waveform, where this placement plays it.
            drawWaveform(innerClip, map, originX, x1, x2, contentTop, y2, IM_COL32(color.r, color.g, color.b, chrome ? 230 : 200),
                         innerFirst, innerLast);
        } else if(innerTrack.isMacroTrack() || innerTrack.isMorphTrack || innerClip.muted) {
            // A macro inside, or a morphing source: a bar (its own content is a click away).
            dl->AddRectFilled(ImVec2(x1, contentTop), ImVec2(x2, y2),
                IM_COL32(color.r, color.g, color.b, innerClip.muted ? 50 : 160));
        } else {
            // Its lanes in bands, as many as fit (at least the first).
            std::vector<const ofxOceanodeTimelineLane*> shownLanes;
            for(const auto& lane : placed.lanes)
                if(!lane.muted && lane.type != ofxOceanodeTimelineLaneType::Wave &&
                   (onlyLaneId.empty() || lane.id == onlyLaneId)) shownLanes.push_back(&lane);
            const size_t bands = std::min(shownLanes.size(),
                static_cast<size_t>(std::max(1.0f, std::floor((y2 - contentTop) / 10.0f))));
            for(size_t b = 0; b < bands; ++b) {
                const float bandHeight = (y2 - contentTop) / bands;
                const ofxOceanodeTimelineClipPreview preview{timeline, *container, shown, innerTrack, placed,
                    shownLanes[b], previewView, ImVec2(originX, contentTop + b * bandHeight),
                    ImVec2(right, contentTop + (b + 1) * bandHeight), x1, x2, innerFirst, innerLast};
                laneEditors.forType(shownLanes[b]->type).drawPreview(preview);
            }
        }
        // The clip being edited or dragged: a light outline around it.
        if(chrome && highlighted)
            dl->AddRect(ImVec2(x1 + 1.5f, y1 + 0.5f), ImVec2(x2 - 1.5f, y2 - 0.5f), IM_COL32(255, 255, 255, 220), 0.0f, 0, 1.5f);
        dl->PopClipRect();
        return {x1, x2};
    };

    // ---- Unfolded macro tracks: the macro's tracks as rows under it ----
    // Each row shows its track's clips wherever this macro track's clips
    // play the macro's timeline (every repeat, through tempo, offset and
    // reverse), and edits them there: the macro's timeline is shared, so an
    // edit shows in every placement. outer: the placements of the sequence
    // the macro track is in (one, the identity, for the timeline shown);
    // level: how many unfolded macro tracks it is inside; tab: where its
    // rows' pads start; group: the macro track ids from the outermost.
    struct RowPlacement {
        RowScope at;
        double from = 0.0, to = 0.0;      // beats of the timeline shown
        bool reversed = false;            // plays mirrored: shown, not edited
        // Plays another pattern than the one its timeline shows (0-based):
        // shown dimmed, not edited (reversed is set too); a click shows it.
        int otherPattern = -1;
        bool muted = false;
        ofxOceanodeTimelineSequence* shown = nullptr;
    };
    const float windowRight = ImGui::GetWindowPos().x + ImGui::GetWindowWidth();
    const float unfoldedOriginX = zoneLeft - timelineScrollX;
    unfoldedSequencesDrawn.clear();
    bool innerEditorDocked = false;
    // The lane state kept for timelines that are gone.
    for(auto kept = innerLaneStates.begin(); kept != innerLaneStates.end();)
        kept = kept->first != activeLaneState && !timeline.isLiveSequence(*kept->first) ? innerLaneStates.erase(kept) : std::next(kept);
    // Selected tracks of unfolded timelines that are gone.
    for(auto selected = innerSelectedTracks.begin(); selected != innerSelectedTracks.end();) {
        auto* sequence = const_cast<ofxOceanodeTimelineSequence*>(selected->first);
        const bool gone = !timeline.isLiveSequence(*sequence) || timeline.getTrack(*sequence, selected->second) == nullptr;
        selected = gone ? innerSelectedTracks.erase(selected) : std::next(selected);
    }
    // Open rows whose timeline or track is gone.
    innerOpenRows.erase(std::remove_if(innerOpenRows.begin(), innerOpenRows.end(), [&](const InnerOpenRow& open) {
        return open.at.sequence == nullptr || !timeline.isLiveSequence(*open.at.sequence) ||
               timeline.getTrack(*open.at.sequence, open.trackId) == nullptr;
    }), innerOpenRows.end());
    // A row of an unfolded timeline dragged from its bottom edge: its new
    // height, set before this frame's rows are laid out.
    constexpr float kMinUnfoldedRowHeight = 24.0f;
    if(innerResize.sequence != nullptr) {
        if(!ImGui::IsMouseDown(ImGuiMouseButton_Left) || !timeline.isLiveSequence(*innerResize.sequence)) {
            innerResize = {};
        } else {
            const float dragged = innerResize.startHeight + ImGui::GetIO().MousePos.y - innerResize.startY;
            if(auto* editTrack = timeline.getTrack(*innerResize.sequence, innerResize.trackId))
                editTrack->unfoldedRowHeight = ofClamp(dragged, kMinUnfoldedRowHeight, kMaxTrackHeight);
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
        }
    }
    // The separator at the bottom edge of such a track's row: drag it to
    // resize the row, double-click it for the default height. True while the
    // mouse is on it or drags it: the row leaves that strip to it.
    // docksBelow: the clip editor is docked under the row, so the line
    // between them (drawEditorSeparator, which shows it hot) is the handle.
    // The line is drawn over the clips only: the left column (the headers
    // and the colour bars of their indentation) stays clean. While it is
    // hot it reaches the row's own header, from its indent.
    auto rowResizeEdge = [&](ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                             const ImVec2& rowMin, const ImVec2& rowMax, bool docksBelow, float indent) {
        const bool active = innerResize.sequence == &sequence && innerResize.trackId == trackId;
        const ImVec2 zoneMin(rowMin.x, rowMax.y - (docksBelow ? kTrackResizeHandleHeight * 0.5f : kTrackResizeHandleHeight));
        const ImVec2 zoneMax(rowMax.x, rowMax.y + (docksBelow ? kEditorSeparatorHeight : 0.0f));
        const bool hovered = innerResize.sequence == nullptr && innerDrag.mode == ClipDragMode::None &&
            clipDragMode == ClipDragMode::None && trackResizeId.empty() && rowResizeTrackId.empty() &&
            !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) && hoverRect(zoneMin, zoneMax);
        if(!docksBelow) {
            if(hovered || active)
                dl->AddLine(ImVec2(rowMin.x + indent, rowMax.y - 1.0f), ImVec2(rowMax.x, rowMax.y - 1.0f), IM_COL32(220, 220, 245, 220), 2.0f);
            else
                dl->AddLine(ImVec2(rowMin.x + kLabelWidth, rowMax.y - 0.5f), ImVec2(rowMax.x, rowMax.y - 0.5f), IM_COL32(0, 0, 0, 150), 1.0f);
        }
        if(hovered || active) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
        if(hovered && !ImGui::IsAnyItemActive()) ImGui::SetTooltip("Drag to resize this row. Double-click for its default height.");
        if(hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !anyClipInteractionClaimedThisFrame) {
            anyClipInteractionClaimedThisFrame = true;
            if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                if(auto* editTrack = timeline.getTrack(sequence, trackId)) editTrack->unfoldedRowHeight = 0.0f;
                innerResize = {};
            } else {
                innerResize.sequence = &sequence;
                innerResize.trackId = trackId;
                innerResize.startY = ImGui::GetIO().MousePos.y;
                innerResize.startHeight = rowMax.y - rowMin.y;
            }
        }
        return hovered || active;
    };
    std::function<void(const ofxOceanodeTimelineTrack&, ofxOceanodeTimelineSequence&, const std::vector<RowPlacement>&,
                       const RowPlacement*, int, float, const std::string&, const std::vector<ImU32>&)> drawUnfoldedRows;
    // outerAtPlayhead: the one of those placements the playhead is in (null:
    // none, wherever the window is scrolled to). outerLevels: the header
    // colours of the levels the macro track is inside, then its own (see
    // drawGutter): the strips its rows' indentation starts with.
    drawUnfoldedRows = [&](const ofxOceanodeTimelineTrack& macroTrack, ofxOceanodeTimelineSequence& outer,
                           const std::vector<RowPlacement>& outerPlacements, const RowPlacement* outerAtPlayhead,
                           int level, float tab, const std::string& outerGroup, const std::vector<ImU32>& outerLevels) {
        // The timeline the track places (a macro's, or another of a canvas),
        // then (a macro placed as a whole) the timelines of that macro its
        // clips carry: the rows of each, under the track.
        if(level > 16) return;
        // (A Macro Morphing Track: the timelines of its sources that are live
        // now, each under its source's name, placed by that source's clips.)
        std::vector<ofxOceanodeTimelineSequence*> carried;
        std::vector<std::string> carriedSources;
        if(macroTrack.isMorphTrack) {
            for(const auto& live : timeline.morphLiveTimelines(outer, macroTrack)) {
                carried.push_back(live.first);
                carriedSources.push_back(live.second);
            }
        } else carried = timeline.carriedTimelines(outer, macroTrack);
        const float macroBlockTop = ImGui::GetCursorScreenPos().y;   // just under the macro track's own row
        for(size_t carriedIndex = 0; carriedIndex < carried.size(); ++carriedIndex) {
            auto* inner = carried[carriedIndex];
            ofxOceanodeTimelineManager::TimelineRef innerRef;
            auto* macroContainer = timeline.refOf(*inner, innerRef) ? timeline.canvasContainer(innerRef.canvas) : nullptr;
            if(macroContainer == nullptr) continue;
            // A carried timeline's rows are keyed by it too (track ids repeat between timelines).
            // (A source's by its id: its canvas is another one each time it loads.)
            const std::string morphSource = macroTrack.isMorphTrack ? carriedSources[carriedIndex] : std::string();
            const std::string group = macroTrack.isMorphTrack ? outerGroup + "/" + morphSource + ":" + innerRef.timeline
                                    : carriedIndex == 0 ? outerGroup : outerGroup + "/" + innerRef.timeline;
            unfoldedSequencesDrawn.push_back(inner);
            const std::string macroLabel = !macroTrack.isMorphTrack ? timeline.timelineName(innerRef)
                : timeline.morphSourceName(outer, morphSource) + (timeline.morphSourceDirty(outer, morphSource) ? " *" : "");
            const double visibleFrom = beatAtOffset(zoneLeft - unfoldedOriginX);
            const double visibleTo = beatAtOffset(windowRight - unfoldedOriginX);
            // Reversed clips show the mirrored timeline (made once a frame).
            // Where the macro track's clips play this timeline inside `outers`,
            // among the repeats overlapping [fromBeat, toBeat] of the timeline shown.
            auto placementsOf = [&](const std::vector<RowPlacement>& outers, double fromBeat, double toBeat) {
                std::vector<RowPlacement> found;
                for(const auto& outerPlacement : outers) {
                    if(outerPlacement.reversed) continue; // what plays inside a mirror is not unfolded
                    const auto& outerMap = outerPlacement.at.map;
                    for(const auto& clip : macroTrack.clips) {
                        if(macroTrack.isMorphTrack && clip.morphSource != morphSource) continue;   // another source's clip
                        // Its pattern (of the timeline it places), when not the one shown.
                        const int pattern = carriedIndex == 0 && clip.placedPattern >= 0 && clip.placedPattern != inner->pattern
                            ? clip.placedPattern : -1;
                        ofxOceanodeTimelineSequence* shown = &patternTimeline(timeline, *inner, pattern, clip.reversed);
                        double mirrorShift = 0.0;
                        if(clip.reversed) mirrorShift = timeline.macroTimelineLength(*inner, pattern) - sourceDuration(clip);
                        for(const auto& placement : macroClipPlacements(clip, mirrorShift, outerMap.toSequence(fromBeat),
                                                                        outerMap.toSequence(toBeat))) {
                            RowPlacement row;
                            row.at = {inner, macroContainer, outerMap.then(placement.map),
                                      outerPlacement.at.key + "/" + macroTrack.id + ":" + clip.id + "#" +
                                      ofToString(placement.repeat) + "." + ofToString(placement.segment)};
                            row.from = std::max(outerPlacement.from, outerMap.toTimeline(placement.from));
                            row.to = std::min(outerPlacement.to, outerMap.toTimeline(placement.to));
                            if(row.to <= row.from + 1e-9) continue;
                            row.reversed = clip.reversed || pattern >= 0;
                            row.otherPattern = pattern;
                            row.muted = outerPlacement.muted || clip.muted || macroTrack.muted;
                            row.shown = shown;
                            found.push_back(std::move(row));
                        }
                    }
                }
                return found;
            };
            const std::vector<RowPlacement> placements = placementsOf(outerPlacements, visibleFrom, visibleTo);
            // Where each macro clip starts and ends: a dashed hairline down
            // this timeline's rows and their lanes, drawn over them once they
            // are all in. The timelines stack, so the lines run from under
            // the macro track's header to its last row or lane.
            struct AtScopeEnd { std::function<void()> run; ~AtScopeEnd() { run(); } };
            const AtScopeEnd spanEdges{[&, blockTop = ImGui::GetCursorScreenPos().y]() {
                const float blockBottom = ImGui::GetCursorScreenPos().y;
                if(blockBottom <= blockTop) return;
                const ImU32 edge = IM_COL32(macroTrack.color.r, macroTrack.color.g, macroTrack.color.b, 150);
                // (One device pixel wide.)
                const float hair = 1.0f / std::max(1.0f, ImGui::GetIO().DisplayFramebufferScale.x);
                constexpr float kDash = 4.0f, kPeriod = 8.0f;
                std::vector<float> drawn;   // (a repeat ends where the next starts: one line)
                dl->PushClipRect(ImVec2(zoneLeft, blockTop), ImVec2(windowRight, blockBottom), true);
                for(const auto& placement : placements) {
                    for(const double beat : {placement.from, placement.to}) {
                        const float x = std::round(unfoldedOriginX + beatOffset(beat));
                        if(x < zoneLeft || x > windowRight || std::find(drawn.begin(), drawn.end(), x) != drawn.end()) continue;
                        drawn.push_back(x);
                        // (Dashes counted from the macro track's first row: they
                        // carry on from one timeline's rows to the next.)
                        const float phase = std::fmod(blockTop - macroBlockTop, kPeriod);
                        for(float y = blockTop - phase; y < blockBottom; y += kPeriod) {
                            const float y0 = std::max(y, blockTop), y1 = std::min(y + kDash, blockBottom);
                            if(y1 > y0) dl->AddRectFilled(ImVec2(x, y0), ImVec2(x + hair, y1), edge);
                        }
                    }
                }
                dl->PopClipRect();
            }};
            // The placement the playhead is in, on screen or not (none: no
            // clip plays this timeline there): where "+ Key" stores a keyframe.
            const double playheadBeat = transportState.beatPosition;
            std::optional<RowPlacement> atPlayhead;
            if(outerAtPlayhead != nullptr)
                for(auto& placement : placementsOf({*outerAtPlayhead}, playheadBeat, playheadBeat))
                    if(playheadBeat >= placement.from - 1e-9 && playheadBeat < placement.to) {
                        atPlayhead = std::move(placement);
                        break;
                    }
            const bool playheadEditable = atPlayhead.has_value() && !atPlayhead->reversed;
            const float rowHeight = std::max(kCollapsedHeight, ofClamp(viewState.trackHeight, kMinTrackHeight, kMaxTrackHeight) * 0.75f);
            // A summary row's clip area: a band where each macro clip plays
            // the timeline (inset from the row's edges, bandAlpha strong)
            // and, withTracks, what it holds: a thin row per track (only
            // those inside folderId, when given), as in a macro clip's preview.
            auto drawSummary = [&](const ImVec2& rowMin, const ImVec2& rowMax, float inset, int bandAlpha, bool withTracks,
                                   const std::string& folderId) {
                auto summarized = [&](const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTrack& candidate) {
                    return !candidate.isFolder && (folderId.empty() || sequence.isWithin(candidate.id, folderId));
                };
                dl->PushClipRect(ImVec2(zoneLeft, rowMin.y), rowMax, true);
                const float thinTop = rowMin.y + 5.0f;
                for(const auto& placement : placements) {
                    const float left = std::max(zoneLeft, unfoldedOriginX + beatOffset(placement.from));
                    const float right = std::min(rowMax.x, unfoldedOriginX + beatOffset(placement.to));
                    if(right <= left) continue;
                    dl->AddRectFilled(ImVec2(left, rowMin.y + inset), ImVec2(std::max(left + 1.0f, right - (inset > 0.0f ? 1.0f : 0.0f)), rowMax.y - inset),
                                      IM_COL32(macroTrack.color.r, macroTrack.color.g, macroTrack.color.b, placement.muted ? bandAlpha / 3 : bandAlpha));
                    if(!withTracks) continue;
                    size_t thinCount = 0;
                    for(const auto& shownTrack : placement.shown->tracks) if(summarized(*placement.shown, shownTrack)) ++thinCount;
                    if(thinCount == 0) continue;
                    const float thinHeight = std::max(1.0f, std::max(4.0f, rowMax.y - 5.0f - thinTop) / thinCount);
                    size_t thinRow = 0;
                    for(const auto& shownTrack : placement.shown->tracks) {
                        if(!summarized(*placement.shown, shownTrack)) continue;
                        const float y1 = thinTop + thinRow * thinHeight, y2 = y1 + std::max(1.0f, thinHeight - 1.0f);
                        ++thinRow;
                        for(const auto& shownClip : shownTrack.clips)
                            drawPlacedClip(*placement.shown, shownTrack, shownClip, placement.at.map, unfoldedOriginX,
                                           left, right, y1, y2, false, false);
                    }
                }
                const float playheadX = unfoldedOriginX + beatOffset(playheadBeat);
                if(playheadX >= zoneLeft && playheadX <= rowMax.x) dl->AddLine(ImVec2(playheadX, rowMin.y), ImVec2(playheadX, rowMax.y), kPlayhead, 2);
                dl->PopClipRect();
            };
            // What is under this timeline's row is one level further in: that
            // row's header colour follows the outer ones.
            std::vector<ImU32> timelineLevels = outerLevels;
            timelineLevels.push_back(mutedTrackColor(macroTrack.color, 0.34f, 0.5f));
            // The levels of one of its rows: then the timeline's own folders around it.
            auto rowLevelsOf = [&](const ofxOceanodeTimelineTrack& rowTrack) {
                std::vector<ImU32> levels;
                for(const auto* parent = inner->parentOf(rowTrack); parent != nullptr; parent = inner->parentOf(*parent))
                    levels.insert(levels.begin(), mutedTrackColor(parent->color, 0.34f, 0.5f));
                levels.insert(levels.begin(), timelineLevels.begin(), timelineLevels.end());
                return levels;
            };
            // ---- The timeline's own row: the macro track holds the timelines
            // its clips play (the one placed, then those carried), each with
            // its tracks under it, folded away or not ----
            const bool timelineFolded = std::find(macroTrack.macroFoldedTimelines.begin(), macroTrack.macroFoldedTimelines.end(),
                                                  innerRef.timeline) != macroTrack.macroFoldedTimelines.end();
            auto foldTimeline = [&](bool folded) {
                auto* editTrack = timeline.getTrack(outer, macroTrack.id);
                if(editTrack == nullptr) return;
                auto& foldedIds = editTrack->macroFoldedTimelines;
                foldedIds.erase(std::remove(foldedIds.begin(), foldedIds.end(), innerRef.timeline), foldedIds.end());
                if(folded) foldedIds.push_back(innerRef.timeline);
            };
            // Rows of its tracks are tabbed in one more step, under it.
            const float rowTab = tab + kUnfoldedIndent;
            {
                size_t trackCount = 0;
                for(const auto& counted : inner->tracks) if(!counted.isFolder) ++trackCount;
                ImGui::SetCursorPos(ImVec2(0, ImGui::GetCursorPosY()));
                ImGui::Dummy(ImVec2(contentWidth, kRowHeight));
                const ImVec2 rowMin = ImGui::GetItemRectMin(), rowMax = ImGui::GetItemRectMax();
                ImGui::SetCursorScreenPos(ImVec2(rowMin.x, rowMax.y));   // its first row right under it, with no gap
                const float indent = std::min(kLabelWidth - 140.0f, tab);
                const ImVec2 padMax(rowMin.x + kLabelWidth, rowMax.y);
                dl->AddRectFilled(rowMin, rowMax, mutedTrackColor(macroTrack.color, 0.10f));
                drawGutter(dl, rowMin, rowMax.y, indent, outerLevels);
                dl->AddRectFilled(ImVec2(rowMin.x + indent, rowMin.y), padMax, mutedTrackColor(macroTrack.color, 0.34f, 0.5f));
                const PadRow pad = padRow(rowMin, rowMax, indent);
                drawFoldArrow(dl, ImVec2(pad.arrowX, pad.y), !timelineFolded);
                const std::string label = macroLabel + "  (" + ofToString(trackCount) + ")";
                dl->PushClipRect(ImVec2(pad.swatchX, rowMin.y), ImVec2(pad.right, rowMax.y), true);
                dl->AddText(ImVec2(pad.swatchX, pad.y), IM_COL32(235, 235, 235, 255), label.c_str());
                dl->PopClipRect();
                const ImVec2 mouse = ImGui::GetIO().MousePos;
                if(hoverRect(rowMin, padMax)) {
                    if(!ImGui::IsAnyItemActive())
                        ImGui::SetTooltip("%s", (macroLabel + "\nA timeline of this macro: the track's clips play it." +
                            "\nClick the arrow to fold its tracks. Double-click to open it on its own.").c_str());
                    const bool overArrow = mouse.x < rowMin.x + indent + kPadArrowSlot;
                    if(ImGui::IsMouseClicked(ImGuiMouseButton_Left) && overArrow) foldTimeline(!timelineFolded);
                    else if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !overArrow) {
                        // Into that timeline (next frame: never mid-iteration).
                        pendingScope = innerRef;
                        pendingScopeRequested = true;
                    }
                }
                // Where the macro clips play it; folded, what it holds as well.
                drawSummary(rowMin, rowMax, 3.0f, 56, timelineFolded, std::string());
                // A click on a folded timeline's summary unfolds it.
                if(timelineFolded && mouse.x >= zoneLeft && hoverRect(ImVec2(zoneLeft, rowMin.y), rowMax) &&
                   ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !anyClipInteractionClaimedThisFrame) {
                    anyClipInteractionClaimedThisFrame = true;
                    foldTimeline(false);
                }
            }
            if(timelineFolded) continue;
            for(size_t trackIndex = 0; trackIndex < inner->tracks.size(); ++trackIndex) {
                const auto& innerTrack = inner->tracks[trackIndex];
                bool insideCollapsed = false;
                for(const auto* parent = inner->parentOf(innerTrack); parent != nullptr && !insideCollapsed; parent = inner->parentOf(*parent))
                    insideCollapsed = parent->collapsed;
                if(insideCollapsed) continue;
                if(innerTrack.isFolder) {
                    // ---- A folder of the timeline: its pad, then a summary of
                    // what is inside. Folding it is the timeline's own state:
                    // the folder is folded wherever that timeline shows. ----
                    const std::string rowId = group + "/" + innerTrack.id;
                    const float indent = std::min(kLabelWidth - 140.0f, rowTab + inner->depthOf(innerTrack) * kFolderIndent);
                    // Its own height once its bottom edge was dragged, like a track's row here.
                    const float folderRowHeight = innerTrack.unfoldedRowHeight > 0.0f
                        ? ofClamp(innerTrack.unfoldedRowHeight, kMinUnfoldedRowHeight, kMaxTrackHeight) : kCollapsedHeight;
                    ImGui::SetCursorPos(ImVec2(0, ImGui::GetCursorPosY()));
                    ImGui::Dummy(ImVec2(contentWidth, folderRowHeight));
                    const ImVec2 rowMin = ImGui::GetItemRectMin(), rowMax = ImGui::GetItemRectMax();
                    const ImVec2 padMax(rowMin.x + kLabelWidth, rowMax.y);
                    dl->AddRectFilled(rowMin, rowMax, mutedTrackColor(innerTrack.color, 0.10f));
                    drawGutter(dl, rowMin, rowMax.y, indent, rowLevelsOf(innerTrack));
                    dl->AddRectFilled(ImVec2(rowMin.x + indent, rowMin.y), padMax, mutedTrackColor(innerTrack.color, 0.34f, 0.5f));
                    const bool overResize = rowResizeEdge(*inner, innerTrack.id, rowMin, rowMax, false, indent);
                    const PadRow pad = padRow(rowMin, rowMax, indent);
                    drawFoldArrow(dl, ImVec2(pad.arrowX, pad.y), !innerTrack.collapsed);
                    size_t inside = 0;
                    for(const auto& other : inner->tracks)
                        if(!other.isFolder && inner->isWithin(other.id, innerTrack.id)) ++inside;
                    const std::string label = innerTrack.name + "  (" + ofToString(inside) + ")";
                    const ImVec2 folderPadMax(std::max(pad.nameX, pad.muteX - ImGui::GetStyle().ItemSpacing.x), rowMax.y);
                    dl->PushClipRect(ImVec2(pad.nameX, rowMin.y), folderPadMax, true);
                    dl->AddText(ImVec2(pad.nameX, pad.y), IM_COL32(235, 235, 235, 255), label.c_str());
                    dl->PopClipRect();
                    auto foldFolder = [&](bool collapsed) {
                        if(auto* editFolder = timeline.getTrack(*inner, innerTrack.id)) editFolder->collapsed = collapsed;
                    };
                    if(hoverRect(rowMin, folderPadMax) && !overPadSwatch(pad) && !overResize) {
                        if(!ImGui::IsAnyItemActive())
                            ImGui::SetTooltip("%s", (innerTrack.name + "  (" + macroLabel + ")\nA folder of that timeline: mute and solo apply to everything inside." +
                                "\nClick the arrow to fold it (it folds wherever that timeline shows). Double-click to rename.").c_str());
                        const bool overArrowSlot = ImGui::GetIO().MousePos.x < rowMin.x + indent + kPadArrowSlot;
                        if(overArrowSlot) {
                            if(ImGui::IsMouseClicked(ImGuiMouseButton_Left)) foldFolder(!innerTrack.collapsed);
                        } else if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                            // Renamed like a track of that timeline (the same dialog).
                            innerRenameSequence = inner;
                            innerRenameTrackId = innerTrack.id;
                            std::strncpy(innerRenameName, innerTrack.name.c_str(), sizeof(innerRenameName) - 1);
                            innerRenameName[sizeof(innerRenameName) - 1] = '\0';
                            requestInnerRename = true;
                        }
                    }
                    ofColor pickedColor;
                    if(padColorSwatch(rowId, innerTrack.color, pad, pickedColor))
                        setTrackColor(timeline, *inner, innerTrack.id, pickedColor);
                    ImGui::SetCursorScreenPos(ImVec2(pad.muteX, pad.y));
                    if(playbackToggle("innerMute" + rowId, "M", innerTrack.muted, "Mute everything in this folder of the macro's timeline"))
                        timeline.setTrackMuted(*inner, innerTrack.id, !innerTrack.muted);
                    ImGui::SameLine();
                    if(playbackToggle("innerSolo" + rowId, "S", innerTrack.solo, "Solo this folder within the macro's timeline"))
                        timeline.setTrackSolo(*inner, innerTrack.id, !innerTrack.solo);
                    ImGui::SetCursorScreenPos(ImVec2(rowMin.x, rowMax.y));
                    drawSummary(rowMin, rowMax, 0.0f, 26, true, innerTrack.id);
                    // A click on a folded folder's summary unfolds it.
                    if(innerTrack.collapsed && ImGui::GetIO().MousePos.x >= zoneLeft && hoverRect(ImVec2(zoneLeft, rowMin.y), rowMax) &&
                       ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !anyClipInteractionClaimedThisFrame) {
                        anyClipInteractionClaimedThisFrame = true;
                        foldFolder(false);
                    }
                    continue;
                }
                const std::string rowId = group + "/" + innerTrack.id;
                // Tabbed in under its timeline's row (and within the timeline's own folders).
                const float indent = std::min(kLabelWidth - 140.0f, rowTab + inner->depthOf(innerTrack) * kFolderIndent);
                // Its own height once its bottom edge was dragged.
                const float trackRowHeight = innerTrack.unfoldedRowHeight > 0.0f
                    ? ofClamp(innerTrack.unfoldedRowHeight, kMinUnfoldedRowHeight, kMaxTrackHeight) : rowHeight;
                ImGui::SetCursorPos(ImVec2(0, ImGui::GetCursorPosY()));
                ImGui::Dummy(ImVec2(contentWidth, trackRowHeight));
                const ImVec2 rowMin = ImGui::GetItemRectMin(), rowMax = ImGui::GetItemRectMax();
                const ImVec2 padMax(rowMin.x + kLabelWidth, rowMax.y);
                dl->AddRectFilled(rowMin, rowMax, mutedTrackColor(innerTrack.color, 0.09f));
                const std::vector<ImU32> rowLevels = rowLevelsOf(innerTrack);
                drawGutter(dl, rowMin, rowMax.y, indent, rowLevels);
                // What is under this row (its lanes, a macro track's timelines): one level further in.
                std::vector<ImU32> insideLevels = rowLevels;
                insideLevels.push_back(mutedTrackColor(innerTrack.color, 0.22f, 0.36f));
                dl->AddRectFilled(ImVec2(rowMin.x + indent, rowMin.y), padMax, mutedTrackColor(innerTrack.color, 0.22f, 0.36f));
                // (The levels read from the indentation alone: no tree lines.)
                const PadRow pad = padRow(rowMin, rowMax, indent);
                // The clip editor is open on a clip of this row.
                const bool editorOnRow = innerEditorOpen() && editorRowScope.sequence == inner && editorRowGroup == group &&
                    editorRowTrackId == innerTrack.id;
                // The row shows its lanes: it stays open while other rows are
                // opened, edited and folded (the focus, editorOnRow, is on one).
                auto findOpenRow = [&]() -> InnerOpenRow* {
                    for(auto& open : innerOpenRows)
                        if(open.at.sequence == inner && open.group == group && open.trackId == innerTrack.id) return &open;
                    return nullptr;
                };
                if(editorOnRow && findOpenRow() == nullptr) innerOpenRows.push_back({editorRowScope, group, innerTrack.id});
                const bool rowOpen = findOpenRow() != nullptr;
                auto closeRow = [&]() {
                    innerOpenRows.erase(std::remove_if(innerOpenRows.begin(), innerOpenRows.end(), [&](const InnerOpenRow& open) {
                        return open.at.sequence == inner && open.group == group && open.trackId == innerTrack.id;
                    }), innerOpenRows.end());
                    if(editorOnRow) editorState.clipEditorOpen = false;
                };
                // (With its lanes docked under the row, the line between them is the handle.)
                const bool overResize = rowResizeEdge(*inner, innerTrack.id, rowMin, rowMax, rowOpen, indent);
                // A Global Track's keyframe buttons, where its own track has
                // them: on the pad's second row, else before M and S.
                constexpr float kKeyNavGap = 2.0f;
                const float padSpacing = ImGui::GetStyle().ItemSpacing.x;
                auto padButtonWidth = [&](const char* label) { return smallButtonReserve(label) - padSpacing; };
                const float keysWidth = !innerTrack.isGlobalTrack ? 0.0f
                    : padButtonWidth("<") + kKeyNavGap + padButtonWidth("+ Key") + kKeyNavGap + padButtonWidth(">");
                const float keysY = pad.hasSecondRow ? pad.secondY : pad.y;
                const float keysX = (pad.hasSecondRow ? pad.right : pad.muteX - padSpacing) - keysWidth;
                const bool overKeys = innerTrack.isGlobalTrack &&
                    ImGui::IsMouseHoveringRect(ImVec2(keysX, keysY), ImVec2(keysX + keysWidth, keysY + ImGui::GetFontSize()));
                // Where a macro clip plays this timeline forward: the first on
                // screen (none: nothing of the row can be edited from here).
                const RowPlacement* forwardPlacement = nullptr;
                for(const auto& placement : placements)
                    if(forwardPlacement == nullptr && !placement.reversed) forwardPlacement = &placement;
                // The clip the + button and the settings act on: the one being
                // edited on this row, else the track's first with lanes.
                const ofxOceanodeTimelineClip* padClip = nullptr;
                for(const auto& candidate : innerTrack.clips) {
                    if(editorOnRow && candidate.id == editorRowClipId) { padClip = &candidate; break; }
                    if(!candidate.lanes.empty() && (padClip == nullptr || candidate.startBeat < padClip->startBeat)) padClip = &candidate;
                }
                // As on a track's own pad: the clip settings and, for a track
                // with lanes, a + for another lane in that clip (or a new clip
                // on the track). Here they sit before M and S.
                const bool addLaneButton = !innerTrack.isWaveTrack && !innerTrack.isGlobalTrack && !innerTrack.isMacroTrack() &&
                    !innerTrack.isMorphTrack &&   // (its clips have no lanes)
                    padClip != nullptr && !padClip->lanes.empty() && (editorOnRow || forwardPlacement != nullptr);
                // The row's arrow: a macro track unfolds its timelines; any
                // other track with lanes opens and closes its clip editor (its
                // lanes, under the row), as the arrow of a track's own pad does.
                const bool editorArrow = !innerTrack.isMacroTrack() && (rowOpen || addLaneButton);
                if(innerTrack.isMacroTrack()) drawFoldArrow(dl, ImVec2(pad.arrowX, pad.y), innerTrack.macroUnfolded);
                else if(editorArrow) drawFoldArrow(dl, ImVec2(pad.arrowX, pad.y), rowOpen);
                // (A Macro Morphing Track's opens its menu: there with no clip too.)
                const bool settingsButton = (!innerTrack.clips.empty() || innerTrack.isMorphTrack) &&
                                            !(innerTrack.isGlobalTrack && !pad.hasSecondRow);
                const float addLaneX = pad.muteX - padSpacing - padButtonWidth("+");
                const float settingsX = (addLaneButton ? addLaneX : pad.muteX) - padSpacing - padButtonWidth("   ");
                const float nameRight = innerTrack.isGlobalTrack && !pad.hasSecondRow ? keysX
                    : settingsButton ? settingsX : addLaneButton ? addLaneX : pad.muteX;
                const ImVec2 padHoverMax(std::max(pad.nameX, nameRight - padSpacing), rowMax.y);
                dl->PushClipRect(ImVec2(pad.nameX, rowMin.y), padHoverMax, true);
                dl->AddText(ImVec2(pad.nameX, pad.y), IM_COL32(225, 225, 225, 255), innerTrack.name.c_str());
                dl->PopClipRect();
                // Selected, as a track of the timeline shown is: its pad lit, an outline around its row.
                const auto selectionKey = std::make_pair(static_cast<const ofxOceanodeTimelineSequence*>(inner), innerTrack.id);
                if(innerSelectedTracks.count(selectionKey) > 0) {
                    dl->AddRectFilled(ImVec2(rowMin.x + indent, rowMin.y), padMax, IM_COL32(120, 170, 255, 35));
                    dl->AddRect(ImVec2(rowMin.x + indent + 1.0f, rowMin.y + 1.0f), ImVec2(rowMax.x - 1.0f, rowMax.y - 1.0f),
                                IM_COL32(150, 190, 255, 255), 0.0f, 0, 2.0f);
                }
                const std::string trackMenuId = "##innerTrackMenu" + rowId;
                auto requestRename = [&]() {
                    innerRenameSequence = inner;
                    innerRenameTrackId = innerTrack.id;
                    std::strncpy(innerRenameName, innerTrack.name.c_str(), sizeof(innerRenameName) - 1);
                    innerRenameName[sizeof(innerRenameName) - 1] = '\0';
                    requestInnerRename = true;
                };
                if(hoverRect(rowMin, padHoverMax) && !overPadSwatch(pad) && !overKeys && !overResize) {
                    if(!ImGui::IsAnyItemActive())
                        ImGui::SetTooltip("%s", (innerTrack.name + "  (" + macroLabel + ")\nA track of that timeline, edited in place: every clip placing it follows." +
                            (innerTrack.isMacroTrack() ? std::string("\nClick the arrow to unfold it.")
                             : editorArrow ? std::string(rowOpen ? "\nClick the arrow to fold its lanes away." : "\nClick the arrow to show its lanes and edit them.")
                             : std::string()) +
                            "\nClick to select it (Shift or Cmd/Ctrl-click: several). Double-click to rename.\nRight-click for track actions.").c_str());
                    const bool overArrowSlot = ImGui::GetIO().MousePos.x < rowMin.x + indent + kPadArrowSlot;
                    if(!overArrowSlot && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                        // Select it: on its own, or (a modifier held) with the others of unfolded timelines.
                        trackPadClickedThisFrame = true;
                        selectedClips.clear();
                        selectedTracks.clear();
                        const auto& io = ImGui::GetIO();
                        if(io.KeyShift || io.KeyCtrl || io.KeySuper) {
                            if(innerSelectedTracks.count(selectionKey) > 0) innerSelectedTracks.erase(selectionKey);
                            else innerSelectedTracks.insert(selectionKey);
                        } else {
                            innerSelectedTracks = {selectionKey};
                        }
                        if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) requestRename();
                    }
                    if(ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
                        trackPadClickedThisFrame = true;
                        selectedClips.clear();
                        selectedTracks.clear();
                        if(innerSelectedTracks.count(selectionKey) == 0) innerSelectedTracks = {selectionKey};
                        ImGui::OpenPopup(trackMenuId.c_str());
                    }
                    if(ImGui::IsMouseClicked(ImGuiMouseButton_Left) && overArrowSlot) {
                        if(innerTrack.isMacroTrack()) {
                            if(auto* editTrack = timeline.getTrack(*inner, innerTrack.id)) editTrack->macroUnfolded = !innerTrack.macroUnfolded;
                        } else if(rowOpen) {
                            anyClipInteractionClaimedThisFrame = true;
                            closeRow();
                        } else if(editorArrow) {
                            // On the track's first clip with lanes, where a macro clip plays it forward.
                            anyClipInteractionClaimedThisFrame = true;
                            openInnerClipEditor(forwardPlacement->at, innerTrack.id, padClip->id, padClip->lanes.front().id);
                            editorRowGroup = group;
                        }
                    }
                }
                ofColor pickedColor;
                if(padColorSwatch(rowId, innerTrack.color, pad, pickedColor))
                    setTrackColor(timeline, *inner, innerTrack.id, pickedColor);
                if(!innerTrack.isMarkerTrack) {   // (markers play nothing: no M or S)
                    ImGui::SetCursorScreenPos(ImVec2(pad.muteX, pad.y));
                    if(playbackToggle("innerMute" + rowId, "M", innerTrack.muted, "Mute this track of the macro's timeline"))
                        timeline.setTrackMuted(*inner, innerTrack.id, !innerTrack.muted);
                    ImGui::SameLine();
                    if(playbackToggle("innerSolo" + rowId, "S", innerTrack.solo, "Solo within the macro's timeline"))
                        timeline.setTrackSolo(*inner, innerTrack.id, !innerTrack.solo);
                }
                if(settingsButton) {
                    ImGui::SetCursorScreenPos(ImVec2(settingsX, pad.y));
                    const bool settingsClicked = ImGui::SmallButton(("   ##innerClipSettings" + rowId).c_str());
                    const auto settingsMin = ImGui::GetItemRectMin(), settingsMax = ImGui::GetItemRectMax();
                    const ImVec2 settingsCenter((settingsMin.x + settingsMax.x) * 0.5f, (settingsMin.y + settingsMax.y) * 0.5f);
                    for(int line = -1; line <= 1; ++line)
                        dl->AddLine(ImVec2(settingsCenter.x - 4.0f, settingsCenter.y + line * 3.0f),
                                    ImVec2(settingsCenter.x + 4.0f, settingsCenter.y + line * 3.0f), labelTextColor);
                    if(settingsClicked && innerTrack.isMorphTrack) {
                        // As on the track's own pad: its menu (a clip's source
                        // is a double-click on the clip).
                        anyClipInteractionClaimedThisFrame = true;
                        trackPadClickedThisFrame = true;
                        selectedClips.clear();
                        selectedTracks.clear();
                        if(innerSelectedTracks.count(selectionKey) == 0) innerSelectedTracks = {selectionKey};
                        ImGui::OpenPopup(trackMenuId.c_str());
                    } else if(settingsClicked) {
                        anyClipInteractionClaimedThisFrame = true;
                        clipSettingsOpen = true;
                        clipSettingsFocus = true;
                        clipSettingsRef = scopeRef();
                        // In the timeline's own beats, where a macro clip plays it.
                        clipSettingsScope = forwardPlacement != nullptr ? forwardPlacement->at : RowScope{inner, macroContainer, {}, group};
                        clipSettingsTrackId = innerTrack.id;
                        clipSettingsClipId = padClip != nullptr ? padClip->id : innerTrack.clips.front().id;
                        clipSettingsAnchor = ImVec2(settingsMax.x + 12.0f, settingsMin.y);
                    }
                    if(ImGui::IsItemHovered())
                        ImGui::SetTooltip(innerTrack.isMorphTrack ? "The track's menu: routers, sources" : "Clip settings shared by all lanes");
                }
                if(addLaneButton) {
                    ImGui::SetCursorScreenPos(ImVec2(addLaneX, pad.y));
                    ImGui::PushStyleColor(ImGuiCol_Text, labelTextColor);
                    const bool addLane = ImGui::SmallButton(("+##innerAddLane" + rowId).c_str());
                    ImGui::PopStyleColor();
                    if(addLane) {
                        anyClipInteractionClaimedThisFrame = true;
                        addLanePopupAnchor = ImVec2(ImGui::GetItemRectMax().x + 20.0f,
                                                    (ImGui::GetItemRectMin().y + ImGui::GetItemRectMax().y) * 0.5f);
                        // (Its editor opens first, as on a track's own pad.)
                        if(!editorOnRow) {
                            openInnerClipEditor(forwardPlacement->at, innerTrack.id, padClip->id, padClip->lanes.front().id);
                            editorRowGroup = group;
                        }
                        requestAddLanePopup = true;   // opened by the clip editor docked under this row
                    }
                    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Add another lane to %s, or a new clip on this track", padClip->name.c_str());
                }
                if(innerTrack.isGlobalTrack) {
                    int step = 0;
                    ImGui::PushStyleColor(ImGuiCol_Text, labelTextColor);
                    ImGui::SetCursorScreenPos(ImVec2(keysX, keysY));
                    if(ImGui::SmallButton(("<##innerPrevGlobalKey" + rowId).c_str())) step = -1;
                    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Playhead to the previous keyframe");
                    ImGui::SameLine(0.0f, kKeyNavGap);
                    // (Where the playhead plays the timeline, in its own beats.)
                    const bool keyAtPlayhead = playheadEditable &&
                        globalKeyAtBeat(innerTrack, std::max(0.0, atPlayhead->at.map.toSequence(playheadBeat)));
                    if(keyAtPlayhead) pushKeyAtPlayheadStyle(innerTrack.color);
                    const bool addKey = ImGui::SmallButton(("+ Key##innerAddGlobalKey" + rowId).c_str());
                    if(keyAtPlayhead) ImGui::PopStyleColor(4);
                    if(addKey) {
                        anyClipInteractionClaimedThisFrame = true;
                        if(playheadEditable) {
                            // In the timeline's own beats, where the playhead plays it.
                            requestGlobalKeyframe = true;
                            globalKeyPaste = false;
                            globalKeyScope = atPlayhead->at;
                            globalKeyTrackId = innerTrack.id;
                            globalKeyClipId.clear();
                            globalKeyBeat = std::max(0.0, atPlayhead->at.map.toSequence(playheadBeat));
                        }
                    }
                    if(ImGui::IsItemHovered()) {
                        if(playheadEditable)
                            ImGui::SetTooltip("Add keyframe: store every parameter of %s's canvas where the\n"
                                              "playhead plays this timeline. A keyframe already there is\n"
                                              "overwritten, and every clip placing the timeline follows.%s", macroLabel.c_str(),
                                              keyAtPlayhead ? "\nThe playhead is on a keyframe: this overwrites it." : "");
                        else
                            ImGui::SetTooltip(atPlayhead.has_value()
                                ? "The clip under the playhead plays this timeline reversed:\nadd keyframes where a clip plays it forward."
                                : "No clip plays this timeline at the playhead:\nmove the playhead onto one to add a keyframe.");
                    }
                    ImGui::SameLine(0.0f, kKeyNavGap);
                    if(ImGui::SmallButton((">##innerNextGlobalKey" + rowId).c_str())) step = 1;
                    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Playhead to the next keyframe");
                    ImGui::PopStyleColor();
                    if(step != 0) {
                        // Among every repeat of every clip playing it, on screen or not.
                        anyClipInteractionClaimedThisFrame = true;
                        double target = 0.0;
                        bool found = false;
                        for(const auto& placement : placementsOf(outerPlacements, 0.0, 1e9)) {
                            for(const auto& keyTrack : placement.shown->tracks) {
                                if(keyTrack.id != innerTrack.id) continue;
                                for(const auto& keyClip : keyTrack.clips) {
                                    const double clipEnd = keyClip.startBeat + keyClip.durationBeats;
                                    const int cycles = std::min(globalKeyCycles(keyClip), 4096);
                                    for(int cycle = 0; cycle < cycles; ++cycle)
                                        for(const auto& keyframe : keyClip.globalKeyframes) {
                                            const double innerBeat = sourceToTimelineBeat(keyClip, keyframe.beat, cycle);
                                            if(innerBeat < keyClip.startBeat - 1e-6 || innerBeat > clipEnd + 1e-6) continue; // cut off by the clip
                                            const double beat = placement.at.map.toTimeline(innerBeat);
                                            if(beat < placement.from - 1e-6 || beat > placement.to + 1e-6) continue; // or by the macro clip
                                            if(step < 0 ? beat >= playheadBeat - 1e-4 : beat <= playheadBeat + 1e-4) continue;
                                            if(!found || (step < 0 ? beat > target : beat < target)) { target = beat; found = true; }
                                        }
                                }
                            }
                        }
                        if(found) seekShownTimeline(timeline, target);
                    }
                }

                // Clips, wherever a placement plays them.
                struct Hit { size_t placement; std::string clipId; float x1, x2; };
                std::vector<Hit> hits;
                // (The row keeps its own background over the macro clips' spans;
                // spanEdges marks where each starts and ends.)
                dl->PushClipRect(ImVec2(zoneLeft, rowMin.y), rowMax, true);
                for(size_t p = 0; p < placements.size(); ++p) {
                    const auto& placement = placements[p];
                    const float left = std::max(zoneLeft, unfoldedOriginX + beatOffset(placement.from));
                    const float right = std::min(rowMax.x, unfoldedOriginX + beatOffset(placement.to));
                    if(right <= left) continue;
                    const auto* shownTrack = &innerTrack;
                    if(placement.shown != inner) {
                        shownTrack = nullptr;
                        for(const auto& candidate : placement.shown->tracks) if(candidate.id == innerTrack.id) shownTrack = &candidate;
                        if(shownTrack == nullptr) continue;
                    }
                    for(const auto& innerClip : shownTrack->clips) {
                        const bool highlighted = (innerDrag.mode != ClipDragMode::None && innerDrag.at.sequence == inner &&
                                                  innerDrag.trackId == innerTrack.id && innerDrag.clipId == innerClip.id) ||
                            (innerEditorOpen() && editorRowScope.sequence == inner && editorRowTrackId == innerTrack.id &&
                             editorRowClipId == innerClip.id);
                        const auto span = drawPlacedClip(*placement.shown, *shownTrack, innerClip, placement.at.map, unfoldedOriginX,
                                                         left, right, rowMin.y + 3.0f, rowMax.y - 3.0f, true, highlighted);
                        if(span.second > span.first) hits.push_back({p, innerClip.id, span.first, span.second});
                    }
                    // Another pattern than the one shown: dimmed, named.
                    if(placement.otherPattern >= 0) {
                        dl->AddRectFilled(ImVec2(left, rowMin.y + 1.0f), ImVec2(right, rowMax.y - 1.0f), IM_COL32(0, 0, 0, 110));
                        const std::string name = "P" + ofToString(placement.otherPattern + 1);
                        dl->AddText(ImVec2(left + 3.0f, rowMax.y - ImGui::GetTextLineHeight() - 2.0f), IM_COL32(255, 255, 255, 150), name.c_str());
                    }
                    // A Macro Morphing Track's transitions, over the clips they
                    // join, where a macro clip plays the timeline forward.
                    if(shownTrack->isMorphTrack && !placement.reversed) {
                        const RowScopeGuard at(*this, &placement.at);
                        const auto& map = placement.at.map;
                        dl->PushClipRect(ImVec2(left, rowMin.y), ImVec2(right, rowMax.y), true);
                        drawMorphOverlaps(timeline, *shownTrack, dl, ImVec2(unfoldedOriginX, rowMin.y), rowMax,
                                          [&](double beat) { return beatOffset(map.toTimeline(beat)); });
                        dl->PopClipRect();
                    }
                }
                // A Marker Track's markers, wherever a macro clip plays the
                // timeline forward: sections, flags and descriptions as on its
                // own track, read-only here (edited on its own timeline). A
                // click on a flag puts the playhead there.
                if(innerTrack.isMarkerTrack) {
                    const auto& markers = innerTrack.trackMarkers;
                    const ImVec2 mouse = ImGui::GetIO().MousePos;
                    const float lineHeight = ImGui::GetFontSize();
                    const bool rowHovered = hoverRect(ImVec2(zoneLeft, rowMin.y), rowMax) && mouse.x >= zoneLeft && !overResize &&
                                            innerDrag.mode == ClipDragMode::None && clipDragMode == ClipDragMode::None;
                    for(const auto& placement : placements) {
                        if(placement.reversed) continue;
                        const float left = std::max(zoneLeft, unfoldedOriginX + beatOffset(placement.from));
                        const float right = std::min(rowMax.x, unfoldedOriginX + beatOffset(placement.to));
                        if(right <= left) continue;
                        const auto& map = placement.at.map;
                        auto markerBeat = [&](size_t i) { return map.toTimeline(markers[i].beat); };
                        auto markerX = [&](size_t i) { return unfoldedOriginX + beatOffset(markerBeat(i)); };
                        auto sectionEnd = [&](size_t i) { return i + 1 < markers.size() ? std::min(right, markerX(i + 1)) : right; };
                        dl->PushClipRect(ImVec2(left, rowMin.y), ImVec2(right, rowMax.y), true);
                        for(size_t i = 0; i < markers.size(); ++i) {
                            const float x1 = std::max(left, markerX(i)), x2 = sectionEnd(i);
                            if(x2 <= x1) continue;
                            const auto& c = markers[i].color;
                            dl->AddRectFilled(ImVec2(x1, rowMin.y), ImVec2(x2, rowMax.y), IM_COL32(c.r, c.g, c.b, 70));
                        }
                        for(size_t i = 0; i < markers.size(); ++i) {
                            const auto& marker = markers[i];
                            const float x = markerX(i), sectionRight = sectionEnd(i);
                            if(x < left - 1.0f || x > right + 1.0f) continue;   // (outside what this clip plays)
                            const std::string label = ofToString(i) + "  " + marker.title;
                            const ImVec2 textSize = ImGui::CalcTextSize(label.c_str());
                            const float flagRight = std::max(x + 12.0f, std::min(x + textSize.x + 10.0f, sectionRight - 2.0f));
                            const ImVec2 flagMin(x, rowMin.y + 2.0f), flagMax(flagRight, rowMin.y + lineHeight + 6.0f);
                            const bool flagHovered = rowHovered && (hoverRect(flagMin, flagMax) || std::abs(mouse.x - x) <= 4.0f);
                            const auto& c = marker.color;
                            const ImU32 ink = IM_COL32(c.r, c.g, c.b, 255);
                            dl->AddLine(ImVec2(x, rowMin.y), ImVec2(x, rowMax.y), ink, flagHovered ? 3.0f : 2.0f);
                            dl->AddRectFilled(flagMin, flagMax, flagHovered ? IM_COL32(std::min(255, c.r + 40), std::min(255, c.g + 40),
                                                                                       std::min(255, c.b + 40), 255) : ink);
                            const float luminance = 0.299f * c.r + 0.587f * c.g + 0.114f * c.b;
                            const ImU32 flagText = luminance > 150.0f ? IM_COL32(20, 20, 25, 255) : IM_COL32(245, 245, 250, 255);
                            dl->PushClipRect(ImVec2(std::max(x, left), rowMin.y), ImVec2(std::max(std::max(x, left), sectionRight - 2.0f), rowMax.y), true);
                            dl->AddText(ImVec2(x + 5.0f, rowMin.y + 4.0f), flagText, label.c_str());
                            if(!marker.description.empty() && rowMax.y - rowMin.y > lineHeight * 2.0f + 10.0f)
                                dl->AddText(ImVec2(x + 6.0f, flagMax.y + 3.0f), ink, marker.description.c_str());
                            dl->PopClipRect();
                            if(flagHovered) {
                                if(!ImGui::IsAnyItemActive()) {
                                    if(marker.description.empty())
                                        ImGui::SetTooltip("Marker %d: %s  (%s)\nClick: playhead here.\nEdit it on its own timeline.",
                                                          static_cast<int>(i), marker.title.c_str(), macroLabel.c_str());
                                    else
                                        ImGui::SetTooltip("Marker %d: %s  (%s)\n\n%s\n\nClick: playhead here.\nEdit it on its own timeline.",
                                                          static_cast<int>(i), marker.title.c_str(), macroLabel.c_str(), marker.description.c_str());
                                }
                                if(ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !anyClipInteractionClaimedThisFrame) {
                                    anyClipInteractionClaimedThisFrame = true;
                                    seekShownTimeline(timeline, markerBeat(i));
                                }
                            }
                        }
                        dl->PopClipRect();
                    }
                }
                const float playheadX = unfoldedOriginX + beatOffset(transportState.beatPosition);
                if(playheadX >= zoneLeft && playheadX <= rowMax.x) dl->AddLine(ImVec2(playheadX, rowMin.y), ImVec2(playheadX, rowMax.y), kPlayhead, 2);
                dl->PopClipRect();

                // Gestures, on the topmost clip under the mouse (as on any row).
                const ImVec2 mouse = ImGui::GetIO().MousePos;
                const std::string menuId = "##innerClipMenu" + rowId;
                if(mouse.x >= zoneLeft && !overResize && hoverRect(ImVec2(zoneLeft, rowMin.y), rowMax) && innerDrag.mode == ClipDragMode::None &&
                   clipDragMode == ClipDragMode::None) {
                    for(auto hit = hits.rbegin(); hit != hits.rend(); ++hit) {
                        if(mouse.x < hit->x1 || mouse.x > hit->x2) continue;
                        const auto& placement = placements[hit->placement];
                        const bool clicked = ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !anyClipInteractionClaimedThisFrame;
                        if(placement.otherPattern >= 0) {
                            ImGui::SetTooltip("This clip plays pattern %d of %s (it shows pattern %d).\nClick: show pattern %d here, to edit it.",
                                              placement.otherPattern + 1, macroLabel.c_str(), inner->pattern + 1, placement.otherPattern + 1);
                            if(clicked) {
                                anyClipInteractionClaimedThisFrame = true;
                                timeline.setPattern(*inner, placement.otherPattern);
                            }
                            break;
                        }
                        if(placement.reversed) {
                            ImGui::SetTooltip("A reversed macro clip plays this mirrored.\nEdit it where a macro clip plays it forward,\nor double-click to open %s's timeline.", macroLabel.c_str());
                            if(clicked) {
                                anyClipInteractionClaimedThisFrame = true;
                                if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) requestMacroScope(*macroContainer);
                            }
                            break;
                        }
                        const auto* clip = timeline.getClip(*inner, innerTrack.id, hit->clipId);
                        if(clip == nullptr) break;
                        // A Global Track's keyframes and easing handles, as on its own track.
                        int globalKeyHit = -1;
                        if(innerTrack.isGlobalTrack) {
                            if(globalKeyDragIndex >= 0 || globalEaseDragIndex >= 0) break;
                            // (The band drawPlacedClip draws them in.)
                            const float bandBottom = rowMax.y - 3.0f;
                            const float bandTop = bandBottom - (rowMin.y + 3.0f) >= 30.0f && hit->x2 - hit->x1 > 30.0f
                                ? std::min(bandBottom, rowMin.y + 9.0f + ImGui::GetTextLineHeight()) : rowMin.y + 3.0f;
                            const auto keys = hitGlobalKeys(*clip, placement.at.map, unfoldedOriginX, hit->x1, hit->x2, bandTop, bandBottom);
                            globalKeyHit = keys.key;
                            const auto gesture = handleGlobalKeys(&placement.at, innerTrack.id, *clip, keys, unfoldedOriginX,
                                                                  !anyClipInteractionClaimedThisFrame);
                            if(gesture == GlobalKeyGesture::Clicked) {
                                anyClipInteractionClaimedThisFrame = true;
                                selectedClips.clear();
                                selectedTracks.clear();
                                break;
                            }
                            if(gesture == GlobalKeyGesture::Hovered && !ImGui::IsMouseClicked(ImGuiMouseButton_Right)) break;
                        }
                        {
                            ImVec2 knobCenter;
                            float knobRadius = 0.0f;
                            if(chanceDragClipId.empty() && !innerTrack.isMacroTrack() && !innerTrack.isMorphTrack &&
                               rowMax.y - rowMin.y - 6.0f >= 30.0f && hit->x2 - hit->x1 > 30.0f &&
                               chanceKnob(hit->x1, hit->x2, rowMin.y, rowMax.y, knobCenter, knobRadius)) {
                                const float kx = mouse.x - knobCenter.x, ky = mouse.y - knobCenter.y;
                                if(kx * kx + ky * ky <= (knobRadius + 2.0f) * (knobRadius + 2.0f)) {
                                    ImGui::SetTooltip("Clip chance: %d%%\nProbability that the whole clip plays, rolled again each time it starts.\nDrag up/down to set (Shift: fine). Double-click: 100%%.",
                                                      static_cast<int>(std::round(clip->chance * 100.0f)));
                                    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
                                    if(clicked) {
                                        anyClipInteractionClaimedThisFrame = true;
                                        if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                                            const RowScopeGuard editing(*this, &placement.at);
                                            timeline.setClipChance(scope(timeline), innerTrack.id, clip->id, 1.0f);
                                        } else {
                                            chanceDragScope = placement.at;
                                            chanceDragTrackId = innerTrack.id;
                                            chanceDragClipId = clip->id;
                                            chanceDragStartMouseY = mouse.y;
                                            chanceDragStartValue = clip->chance;
                                        }
                                    }
                                    break;
                                }
                            }
                        }
                        const float edgeZone = std::min(kEdgePixels, (hit->x2 - hit->x1) * 0.25f);
                        const float clipRight = unfoldedOriginX + beatOffset(placement.at.map.toTimeline(clip->startBeat + clip->durationBeats));
                        const float clipLeft = unfoldedOriginX + beatOffset(placement.at.map.toTimeline(clip->startBeat));
                        // Edges only where the clip's own edge is (not where a placement cuts it).
                        const bool edge = std::abs(clipRight - hit->x2) < 1.0f && mouse.x >= hit->x2 - edgeZone;
                        const bool leftEdge = !edge && std::abs(clipLeft - hit->x1) < 1.0f && mouse.x <= hit->x1 + edgeZone;
                        if(edge || leftEdge) showEdgeCursor(edgeDragShownFor(edge ? rightEdgeDragMode() : leftEdgeDragMode(), clip));
                        if(clicked) {
                            anyClipInteractionClaimedThisFrame = true;
                            selectedClips.clear();
                            selectedTracks.clear();
                            if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                                if(innerTrack.isMorphTrack) {
                                    // Over an overlap: the transition into its later
                                    // clip; elsewhere, this clip's source.
                                    const RowScopeGuard at(*this, &placement.at);
                                    const double clickedBeat = placement.at.map.toSequence(beatAtOffset(mouse.x - unfoldedOriginX));
                                    ofxOceanodeTimelineMorphOverlap overlap;
                                    if(morphOverlapAt(innerTrack, clickedBeat, overlap)) openMorphTransition(timeline, overlap.laterClipId);
                                    else openMorphSource(timeline, clip->id);
                                } else if(innerTrack.isMacroTrack()) {
                                    if(auto* editTrack = timeline.getTrack(*inner, innerTrack.id)) editTrack->macroUnfolded = true;
                                } else if(rowOpen) {
                                    // Any clip on this open track folds its lanes again.
                                    closeRow();
                                } else if(!innerTrack.isWaveTrack && !innerTrack.isGlobalTrack) {
                                    // (A Global Track's clip has no lanes: its keyframes are edited on the row.)
                                    openInnerClipEditor(placement.at, innerTrack.id, clip->id, clip->lanes.empty() ? std::string() : clip->lanes.front().id);
                                    editorRowGroup = group;
                                }
                            } else {
                                innerDrag = {};
                                innerDrag.at = placement.at;
                                innerDrag.trackId = innerTrack.id;
                                innerDrag.clipId = clip->id;
                                innerDrag.mode = edge ? rightEdgeDragMode()
                                               : leftEdge ? leftEdgeDragMode() : ClipDragMode::Move;
                                innerDrag.initial = *clip;
                                innerDrag.grabOffsetBeats = placement.at.map.toSequence(beatAtOffset(mouse.x - unfoldedOriginX)) - clip->startBeat;
                                innerDrag.originX = unfoldedOriginX;
                                innerDrag.pressX = mouse.x;
                                innerDrag.rowTop = rowMin.y;
                                innerDrag.rowBottom = rowMax.y;
                            }
                        } else if(ImGui::IsMouseClicked(ImGuiMouseButton_Right) && !anyClipInteractionClaimedThisFrame) {
                            anyClipInteractionClaimedThisFrame = true;
                            selectedClips.clear();
                            innerMenuAt = placement.at;
                            innerMenuTrackId = innerTrack.id;
                            innerMenuClipId = clip->id;
                            innerMenuGroup = group;
                            clipMenuGlobalKey = globalKeyHit;
                            if(globalKeyHit >= 0) selectGlobalKey(&placement.at, innerTrack.id, clip->id, globalKeyHit, GlobalKeySelect::Keep);
                            clipMenuBeat = snapBeat(placement.at.map.toSequence(beatAtOffset(mouse.x - unfoldedOriginX)));
                            ImGui::OpenPopup(menuId.c_str());
                        }
                        break;
                    }
                }
                // Empty space where a macro clip plays the timeline forward:
                // a new clip there, in the timeline's own beats.
                const bool canCreateClips = !innerTrack.isMacroTrack() && !innerTrack.isWaveTrack && !innerTrack.isGlobalTrack &&
                                            !innerTrack.isMorphTrack &&   // (its clips come with their sources)
                                            !innerTrack.isMarkerTrack;    // (markers only, edited on its own timeline)
                // Notes the forward placement under the mouse for a row's menu
                // (false: outside the macro clips, or in a mirrored one).
                auto menuPlacementAtMouse = [&]() {
                    const double beat = beatAtOffset(ImGui::GetIO().MousePos.x - unfoldedOriginX);
                    for(const auto& placement : placements) {
                        if(placement.reversed || beat < placement.from || beat >= placement.to) continue;
                        innerMenuAt = placement.at;
                        innerMenuTrackId = innerTrack.id;
                        innerMenuClipId.clear();
                        innerMenuGroup = group;
                        clipMenuGlobalKey = -1;
                        clipMenuBeat = snapBeat(std::max(0.0, placement.at.map.toSequence(beat)));
                        return true;
                    }
                    return false;
                };
                // The New Timeline Clip dialog, for this track of this timeline.
                auto requestInnerClip = [&](const ofxOceanodeTimelineParameterBinding* target, int typeIndex) {
                    pendingClipScope = innerMenuAt;
                    pendingClipGroup = innerMenuGroup;
                    pendingTrackId = innerTrack.id;
                    pendingClipBindingId = target != nullptr ? target->id : std::string();
                    pendingClipLaneType = typeIndex;
                    pendingClipName[0] = '\0';
                    pendingStartBeat = clipMenuBeat;
                    pendingDurationBeats = timeline.beatsPerBarOf(scope(timeline));
                    requestClipPopup = true;
                };
                const std::string rowMenuId = "##innerRowMenu" + rowId;
                if(canCreateClips && mouse.x >= zoneLeft && !overResize && hoverRect(ImVec2(zoneLeft, rowMin.y), rowMax) &&
                   ImGui::IsMouseClicked(ImGuiMouseButton_Right) && !anyClipInteractionClaimedThisFrame &&
                   std::none_of(hits.begin(), hits.end(), [&](const auto& hit) { return mouse.x >= hit.x1 && mouse.x <= hit.x2; }) &&
                   menuPlacementAtMouse()) {
                    anyClipInteractionClaimedThisFrame = true;
                    selectedClips.clear();
                    ImGui::OpenPopup(rowMenuId.c_str());
                }
                // ---- The track's menu (a right-click on its pad): what its own
                // timeline's track menu does, applied to the macro's timeline ----
                if(ImGui::BeginPopup(trackMenuId.c_str())) {
                    // Edits that are the timeline's own, whichever placement shows it.
                    const RowScope trackAt{inner, macroContainer, {}, group};
                    ImGui::TextUnformatted(innerTrack.name.c_str());
                    ImGui::TextDisabled("in %s", macroLabel.c_str());
                    contextMenuSection("Appearance");
                    float menuColor[4] = {innerTrack.color.r / 255.0f, innerTrack.color.g / 255.0f,
                                          innerTrack.color.b / 255.0f, innerTrack.color.a / 255.0f};
                    if(ImGui::ColorEdit4("Track color", menuColor, ImGuiColorEditFlags_AlphaBar))
                        setTrackColor(timeline, *inner, innerTrack.id, ofColor(
                            static_cast<unsigned char>(ofClamp(menuColor[0] * 255.0f, 0.0f, 255.0f)),
                            static_cast<unsigned char>(ofClamp(menuColor[1] * 255.0f, 0.0f, 255.0f)),
                            static_cast<unsigned char>(ofClamp(menuColor[2] * 255.0f, 0.0f, 255.0f)),
                            static_cast<unsigned char>(ofClamp(menuColor[3] * 255.0f, 0.0f, 255.0f))));
                    if(canCreateClips) {
                        contextMenuSection("Create");
                        if(ImGui::MenuItem("New clip at the playhead", nullptr, false, playheadEditable)) {
                            innerMenuAt = atPlayhead->at;
                            innerMenuTrackId = innerTrack.id;
                            innerMenuClipId.clear();
                            innerMenuGroup = group;
                            clipMenuGlobalKey = -1;
                            clipMenuBeat = snapBeat(std::max(0.0, atPlayhead->at.map.toSequence(playheadBeat)));
                            requestInnerClip(innerTrack.bindings.empty() ? nullptr : &innerTrack.bindings.front(),
                                             innerTrack.bindings.empty() ? 1 : optionIndexForBinding(innerTrack.bindings.front()));
                        }
                        if(!playheadEditable && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                            ImGui::SetTooltip("No clip plays this timeline forward at the playhead:\nmove the playhead onto one, or right-click the row where the clip goes.");
                    }
                    if(!innerTrack.bindings.empty()) {
                        contextMenuSection("Automation");
                        if(ImGui::BeginMenu("Blend mode")) {
                            const RowScopeGuard editing(*this, &trackAt);
                            if(innerTrack.bindings.size() == 1) {
                                drawBlendModeOptions(timeline, innerTrack.id, innerTrack.bindings.front());
                            } else {
                                for(const auto& binding : innerTrack.bindings) {
                                    if(ImGui::BeginMenu((compactParameterName(binding.parameterPath) + "##blend" + binding.id).c_str())) {
                                        drawBlendModeOptions(timeline, innerTrack.id, binding);
                                        ImGui::EndMenu();
                                    }
                                }
                            }
                            ImGui::EndMenu();
                        }
                        if(ImGui::BeginMenu("Bypass")) {
                            for(const auto& binding : innerTrack.bindings) {
                                if(ImGui::MenuItem((compactParameterName(binding.parameterPath) + "##bypass" + binding.id).c_str(), nullptr, binding.bypass)) {
                                    // Stop automating this parameter (clips stay; the value is left alone).
                                    if(auto* editBinding = timeline.getBinding(*inner, innerTrack.id, binding.id)) {
                                        editBinding->bypass = !editBinding->bypass;
                                        timeline.invalidateSchedule();
                                    }
                                }
                            }
                            ImGui::EndMenu();
                        }
                        contextMenuSection("Parameters");
                        if(ImGui::BeginMenu("Remove from Timeline")) {
                            for(const auto& binding : innerTrack.bindings) {
                                if(ImGui::Selectable((compactParameterName(binding.parameterPath) + "##remove" + binding.id).c_str())) {
                                    innerTrackRequests.push_back({InnerTrackRequest::Kind::RemoveBinding, inner, innerTrack.id, binding.id});
                                    ImGui::CloseCurrentPopup();
                                }
                            }
                            ImGui::EndMenu();
                        }
                    }
                    contextMenuSection("Track");
                    {
                        float latencyMs = innerTrack.latencyOffsetMs;
                        ImGui::SetNextItemWidth(150.0f);
                        if(ImGui::DragFloat("Latency (ms)##innerTrackLatency", &latencyMs, 0.25f,
                                            -kMaxTrackLatencyOffsetMs, kMaxTrackLatencyOffsetMs, "%+.1f ms"))
                            timeline.setTrackLatencyOffset(*inner, innerTrack.id, latencyMs);
                        if(innerTrack.latencyOffsetMs != 0.0f && ImGui::MenuItem("Reset latency"))
                            timeline.setTrackLatencyOffset(*inner, innerTrack.id, 0.0f);
                    }
                    if(ImGui::MenuItem("Rename track")) {
                        requestRename();
                        ImGui::CloseCurrentPopup();
                    }
                    if(innerTrack.isMorphTrack) {
                        contextMenuSection("Macro morphing");
                        const RowScope here{inner, macroContainer, {}, group};
                        const RowScopeGuard at(*this, &here);
                        if(ImGui::MenuItem("Macro Morphing Routers")) {
                            openMorphRouters(timeline);
                            ImGui::CloseCurrentPopup();
                        }
                        if(ImGui::MenuItem("Add Morphing Source")) {
                            morphFolderRequest = true;   // the folder dialog, after the track loop
                            morphFolderRef = morphRefHere(timeline);
                            ImGui::CloseCurrentPopup();
                        }
                    }
                    contextMenuSection("Arrange");
                    if(ImGui::MenuItem("Duplicate track")) {
                        innerTrackRequests.push_back({InnerTrackRequest::Kind::Duplicate, inner, innerTrack.id, std::string()});
                        ImGui::CloseCurrentPopup();
                    }
                    if(ImGui::MenuItem("Remove track")) {
                        innerTrackRequests.push_back({InnerTrackRequest::Kind::Remove, inner, innerTrack.id, std::string()});
                        ImGui::CloseCurrentPopup();
                    }
                    if(ImGui::IsItemHovered())
                        ImGui::SetTooltip("Removes it from the macro's timeline itself:\nevery macro clip playing that timeline loses it.");
                    contextMenuSection("Macro");
                    if(ImGui::MenuItem(("Open " + macroLabel).c_str())) requestMacroScope(*macroContainer);
                    ImGui::EndPopup();
                }
                if(ImGui::BeginPopup(rowMenuId.c_str())) {
                    ImGui::TextUnformatted(innerTrack.name.c_str());
                    ImGui::TextDisabled("in %s", macroLabel.c_str());
                    contextMenuSection("Create");
                    if(ImGui::MenuItem("New clip here"))
                        requestInnerClip(innerTrack.bindings.empty() ? nullptr : &innerTrack.bindings.front(),
                                         innerTrack.bindings.empty() ? 1 : optionIndexForBinding(innerTrack.bindings.front()));
                    if(ImGui::IsItemHovered())
                        ImGui::SetTooltip("A new clip on this track of the macro's timeline:\nevery macro clip playing that timeline plays it too.");
                    ImGui::EndPopup();
                }
                if(ImGui::BeginPopup(menuId.c_str())) {
                    const auto* clip = innerMenuAt.sequence == inner ? timeline.getClip(*inner, innerMenuTrackId, innerMenuClipId) : nullptr;
                    if(clip == nullptr) {
                        ImGui::CloseCurrentPopup();
                    } else {
                        ImGui::TextUnformatted(clip->name.c_str());
                        ImGui::TextDisabled("in %s", macroLabel.c_str());
                        if(innerTrack.isGlobalTrack) {
                            contextMenuSection("Keyframes");
                            auto requestKey = [&](const RowScope& at, double beat, bool paste = false) {
                                requestGlobalKeyframe = true;
                                globalKeyPaste = paste;
                                globalKeyScope = at;
                                globalKeyTrackId = innerMenuTrackId;
                                globalKeyClipId = innerMenuClipId;
                                globalKeyBeat = std::max(0.0, beat);
                            };
                            if(ImGui::MenuItem("Add keyframe at playhead", nullptr, false, playheadEditable))
                                requestKey(atPlayhead->at, atPlayhead->at.map.toSequence(playheadBeat));
                            if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                                ImGui::SetTooltip(playheadEditable
                                    ? "Store every parameter of the macro's canvas where the playhead plays this timeline.\nA keyframe already there is overwritten."
                                    : "No clip plays this timeline forward at the playhead.");
                            if(ImGui::MenuItem("Add keyframe here")) requestKey(innerMenuAt, clipMenuBeat);
                            if(ImGui::IsItemHovered())
                                ImGui::SetTooltip("Store the macro's canvas as it is now at this position of the clip.");
                            // The selected keyframes (a right-click on one selects it).
                            const auto selectedKeys = selectedGlobalKeysOf(inner, innerMenuTrackId, *clip);
                            const std::string selectedLabel = selectedKeys.size() > 1 ? ofToString(selectedKeys.size()) + " keyframes" : "keyframe";
                            const int copiedKeys = timeline.copiedGlobalKeyframeCount();
                            const std::string copiedLabel = copiedKeys > 1 ? ofToString(copiedKeys) + " keyframes" : "keyframe";
                            const char* selectTip = "Click a keyframe to select it (Shift or Cmd/Ctrl-click: more),\nor right-click one.";
                            if(ImGui::MenuItem(("Copy " + selectedLabel).c_str(), nullptr, false, !selectedKeys.empty()))
                                timeline.copyGlobalKeyframes(*inner, innerMenuTrackId, innerMenuClipId, selectedKeys);
                            if(selectedKeys.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                                ImGui::SetTooltip("%s", selectTip);
                            if(ImGui::MenuItem(("Paste " + copiedLabel + " here").c_str(), nullptr, false, copiedKeys > 0))
                                requestKey(innerMenuAt, clipMenuBeat, true);
                            if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                                ImGui::SetTooltip(copiedKeys > 0
                                    ? "The copied keyframes from this position of the clip, keeping their spacing.\nA keyframe already there is overwritten."
                                    : "No keyframes copied yet.");
                            if(ImGui::MenuItem(("Paste " + copiedLabel + " at playhead").c_str(), nullptr, false, copiedKeys > 0 && playheadEditable))
                                requestKey(atPlayhead->at, atPlayhead->at.map.toSequence(playheadBeat), true);
                            if(ImGui::MenuItem(("Delete " + selectedLabel).c_str(), nullptr, false, !selectedKeys.empty())) {
                                globalKeyEditScope = innerMenuAt;
                                globalKeyEditTrackId = innerMenuTrackId;
                                globalKeyEditClipId = innerMenuClipId;
                                globalKeyRemoveIndexes = selectedKeys;
                                clipMenuGlobalKey = -1;
                            }
                            if(selectedKeys.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                                ImGui::SetTooltip("%s", selectTip);
                            contextMenuSection("Clip");
                        }
                        if(innerTrack.isMorphTrack) {
                            const RowScopeGuard at(*this, &innerMenuAt);
                            if(ImGui::MenuItem("Source...")) openMorphSource(timeline, clip->id);
                            // (On every clip: see the track's own clip menu.)
                            if(ImGui::MenuItem("Transition...")) openMorphTransition(timeline, clip->id);
                        }
                        if(!innerTrack.isWaveTrack && !innerTrack.isMacroTrack() && !innerTrack.isGlobalTrack && !innerTrack.isMorphTrack &&
                           ImGui::MenuItem("Edit content")) {
                            openInnerClipEditor(innerMenuAt, innerMenuTrackId, innerMenuClipId,
                                                clip->lanes.empty() ? std::string() : clip->lanes.front().id);
                            editorRowGroup = innerMenuGroup;
                        }
                        if(ImGui::MenuItem("Rename...")) {
                            const RowScopeGuard renaming(*this, &innerMenuAt);
                            requestClipRename(innerMenuTrackId, *clip);
                        }
                        if(ImGui::MenuItem(clip->muted ? "Unmute clip" : "Mute clip"))
                            timeline.setClipMuted(*inner, innerMenuTrackId, innerMenuClipId, !clip->muted);
                        if(ImGui::MenuItem("Duplicate after")) innerMenuRequest = InnerMenuRequest::Duplicate;
                        if(ImGui::MenuItem("Delete clip")) innerMenuRequest = InnerMenuRequest::Delete;
                        contextMenuSection("Macro");
                        if(ImGui::MenuItem(("Open " + macroLabel).c_str())) requestMacroScope(*macroContainer);
                    }
                    ImGui::EndPopup();
                }
                ImGui::SetCursorScreenPos(ImVec2(rowMin.x, rowMax.y));

                // The row's lanes dock under it: the clip editor, with the
                // focus or without it.
                auto dockInnerEditor = [&]() {
                    auto* open = findOpenRow();
                    if(open == nullptr) return;   // folded by a gesture of this frame
                    const bool focused = innerEditorOpen() && editorRowScope.sequence == inner && editorRowGroup == group &&
                        editorRowTrackId == innerTrack.id;
                    // Where its lanes are drawn: the focus's own placement, else the one the row was opened in.
                    RowScope& at = focused ? editorRowScope : open->at;
                    // Follow that placement (its macro clip may have moved).
                    for(const auto& placement : placements)
                        if(placement.at.key == at.key) at.map = placement.at.map;
                    const std::string atKey = at.key;
                    editorScreenTop = ImGui::GetCursorScreenPos().y;
                    drawEditorSeparator(innerTrack, contentWidth, overResize, indent, &rowLevels);
                    {
                        const RowScopeGuard editing(*this, &at);
                        // Lane ids repeat between timelines: this row's widgets get ids of
                        // their own, and its lanes their timeline's own folded state and heights.
                        const InnerLaneState laneState(*this, inner);
                        ImGui::PushID(rowId.c_str());
                        // Its lanes one step in from the row, with room left for their controls.
                        const GutterScope laneGutter(insideLevels, std::max(0.0f, std::min(indent, kLabelWidth - 240.0f)));
                        drawLaneEditor(timeline, innerTrack, contentWidth, at.map.toSequence(endBeat),
                                       at.map.toSequence(transportState.beatPosition));
                        ImGui::PopID();
                    }
                    editorScreenBottom = ImGui::GetCursorScreenPos().y;
                    editorScreenValid = true;
                    editorScreenSpans.emplace_back(editorScreenTop, editorScreenBottom);
                    // The focus is on this row: it was, or a click in one of its lanes just took it.
                    if(innerEditorOpen() && editorRowScope.sequence == inner && editorRowTrackId == innerTrack.id &&
                       editorRowScope.key == atKey) {
                        editorRowGroup = group;
                        open->at = editorRowScope;
                        innerEditorDocked = true;
                    }
                };
                if(rowOpen) dockInnerEditor();
                if(innerTrack.isMacroTrack() && innerTrack.macroUnfolded)
                    drawUnfoldedRows(innerTrack, *inner, placements, atPlayhead.has_value() ? &*atPlayhead : nullptr,
                                     level + 1, indent + kUnfoldedIndent, rowId, insideLevels);
            }
        }
    };

    // Macro clips follow what they play. A macro clip never plays less than
    // one whole pass of its timelines: whenever the longest of them ends
    // later than the clip's pass (a clip inside was moved or resized, on an
    // unfolded row or in its own window; or the macro clip is older than its
    // timelines), the clip takes that pass. When the longest one gets
    // shorter, the clips whose pass was its old length take the new one.
    // Between gestures only: resizing a macro clip under a clip being
    // dragged inside it would move that clip's own placement.
    if(!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        std::vector<ofxOceanodeTimelineSequence*> hosts;
        if(shownSequence != nullptr) hosts.push_back(shownSequence);
        for(auto* unfolded : unfoldedSequences)
            if(unfolded != nullptr && timeline.isLiveSequence(*unfolded) &&
               std::find(hosts.begin(), hosts.end(), unfolded) == hosts.end()) hosts.push_back(unfolded);
        std::map<std::pair<const ofxOceanodeTimelineSequence*, std::string>, double> seen;
        for(auto* host : hosts) {
            for(const auto& track : host->tracks) {
                if(!track.isMacroTrack()) continue;
                // A pass per pattern its clips play (patterns may differ in length).
                std::map<int, double> passes;
                for(const auto& clip : track.clips)
                    if(passes.count(clip.placedPattern) == 0)
                        passes[clip.placedPattern] = timeline.macroPassLength(*host, track, clip.placedPattern);
                std::vector<std::string> following;
                for(const auto& [pattern, pass] : passes) {
                    const auto key = std::make_pair(static_cast<const ofxOceanodeTimelineSequence*>(host),
                                                    track.id + "#" + ofToString(pattern));
                    const auto known = macroPassSeen.find(key);
                    const bool changed = known != macroPassSeen.end() && std::abs(known->second - pass) > 1e-6;
                    for(const auto& clip : track.clips) {
                        if(clip.placedPattern != pattern) continue;
                        const bool tooShort = clip.contentDurationBeats < pass - 1e-6;
                        const bool atOldPass = changed && std::abs(clip.contentDurationBeats - known->second) < 1e-6;
                        if(tooShort || atOldPass) following.push_back(clip.id);
                    }
                    seen[key] = pass;
                }
                for(const auto& clipId : following) timeline.fitMacroClipToPass(*host, track.id, clipId);
            }
        }
        macroPassSeen = std::move(seen);
        // And macro tracks named after their macro ("MT:" and its title)
        // keep that name when the macro is renamed, or another one is
        // loaded in its node. (Twice a second: it looks the macro up.)
        if(ImGui::GetFrameCount() % 30 == 0)
            for(auto* host : hosts) timeline.syncMacroTrackNames(*host);
    }

    // The arrangement's parentOf / depthOf / isWithin each scan the track
    // list by id: the same lookups through a per-frame index (the loop below
    // never adds, removes or refiles tracks; collapsed and colour are read live).
    std::unordered_map<std::string, const ofxOceanodeTimelineTrack*> trackById;
    trackById.reserve(arrangement.tracks.size());
    for(const auto& each : arrangement.tracks) trackById.emplace(each.id, &each);
    auto parentOfTrack = [&](const ofxOceanodeTimelineTrack& child) -> const ofxOceanodeTimelineTrack* {
        if(child.parentId.empty()) return nullptr;
        const auto found = trackById.find(child.parentId);
        return found != trackById.end() && found->second->isFolder ? found->second : nullptr;
    };
    auto depthOfTrack = [&](const ofxOceanodeTimelineTrack& child) {
        int depth = 0;
        for(const auto* parent = parentOfTrack(child); parent != nullptr && depth <= static_cast<int>(arrangement.tracks.size());
            parent = parentOfTrack(*parent))
            ++depth;
        return depth;
    };
    // What each folder holds (tracks, not folders, at any depth), in track
    // order: built at the first folder row instead of once per folder row.
    std::unordered_map<std::string, std::vector<const ofxOceanodeTimelineTrack*>> folderContents;
    bool folderContentsBuilt = false;
    auto contentsOfFolder = [&](const ofxOceanodeTimelineTrack& folder) -> const std::vector<const ofxOceanodeTimelineTrack*>& {
        if(!folderContentsBuilt) {
            folderContentsBuilt = true;
            for(const auto& other : scope(timeline).tracks) {
                if(other.isFolder) continue;
                const auto start = trackById.find(other.id);
                const auto* at = start == trackById.end() ? nullptr : start->second;
                for(size_t steps = 0; at != nullptr && steps <= arrangement.tracks.size(); ++steps) {
                    at = parentOfTrack(*at);
                    if(at != nullptr && at->id != other.id) {
                        auto& held = folderContents[at->id];
                        if(held.empty() || held.back() != &other) held.push_back(&other);
                    }
                }
            }
        }
        static const std::vector<const ofxOceanodeTimelineTrack*> nothing;
        const auto found = folderContents.find(folder.id);
        return found == folderContents.end() ? nothing : found->second;
    };
    // The rows' grid lines (drawGrid, below): where each is from a row's left
    // edge, its colour and width, kept for the frame. One set per span of a
    // row (the rows of the arrangement share one; an open editor's lanes
    // another).
    struct GridLine { float offset; ImU32 color; float thickness; };
    struct GridLineSet {
        float minX = 0.0f, maxX = 0.0f;
        double grid = 0.0, beatsPerBar = 0.0;
        std::vector<GridLine> lines;
    };
    std::vector<GridLineSet> gridLineSets;
    for(const auto& track : scope(timeline).tracks) {
        // Whatever is inside a collapsed folder is not drawn.
        bool insideCollapsed = false;
        for(const auto* parent = parentOfTrack(track); parent != nullptr && !insideCollapsed;
            parent = parentOfTrack(*parent))
            insideCollapsed = parent->collapsed;
        if(insideCollapsed) continue;
        const int folderDepth = depthOfTrack(track);
        const float folderIndent = folderDepth * kFolderIndent;
        // The header colours of the folders it is inside, outermost first:
        // the strips of its indentation (see drawGutter).
        std::vector<ImU32> folderLevels;
        for(const auto* parent = parentOfTrack(track); parent != nullptr; parent = parentOfTrack(*parent))
            folderLevels.insert(folderLevels.begin(), mutedTrackColor(parent->color, 0.34f, 0.5f));
        if(track.isFolder) {
            // ---- Folder row: header pad, then a summary of what is inside ----
            const float rowY = ImGui::GetCursorPosY();
            // Its own height once its bottom edge was dragged (a taller
            // preview of what is inside), the compact one otherwise.
            const float rowHeight = track.trackHeight > 0.0f
                ? ofClamp(track.trackHeight, kCollapsedHeight, kMaxTrackHeight) : kCollapsedHeight;
            ImGui::SetCursorPos(ImVec2(0, rowY));
            ImGui::Dummy(ImVec2(contentWidth, rowHeight));
            const ImVec2 rowMin = ImGui::GetItemRectMin(), rowMax = ImGui::GetItemRectMax();
            trackHeaderRows.push_back({track.id, true, folderDepth, rowMin.y, rowMax.y});
            const ImVec2 padMax(rowMin.x + kLabelWidth, rowMax.y);
            // Scrolled out of the window: its drawing is skipped (all clipped);
            // its widgets, hover checks and menu below still run as usual.
            const bool rowShown = rowMax.y + 2.0f >= dl->GetClipRectMin().y && rowMin.y - 2.0f <= dl->GetClipRectMax().y;
            const PadRow pad = padRow(rowMin, rowMax, folderIndent);
            const ImVec2 folderPadMax(std::max(pad.nameX, pad.muteX - ImGui::GetStyle().ItemSpacing.x), rowMax.y);
            if(rowShown) {
                dl->AddRectFilled(rowMin, rowMax, mutedTrackColor(track.color, 0.10f));
                dl->AddRectFilled(rowMin, padMax, mutedTrackColor(track.color, 0.34f, 0.5f));
                drawGutter(dl, rowMin, rowMax.y, folderIndent, folderLevels);
                dl->AddRectFilled(ImVec2(rowMin.x + folderIndent, rowMin.y), ImVec2(rowMin.x + folderIndent + 3.0f, rowMax.y),
                                  IM_COL32(track.color.r, track.color.g, track.color.b, 255));
                // The pad's first row: fold arrow, colour and name; M and S at its right.
                drawFoldArrow(dl, ImVec2(pad.arrowX, pad.y), !track.collapsed);
                const std::string label = track.name + "  (" + ofToString(contentsOfFolder(track).size()) + ")";
                dl->PushClipRect(ImVec2(pad.nameX, rowMin.y), folderPadMax, true);
                dl->AddText(ImVec2(pad.nameX, pad.y), IM_COL32(235, 235, 235, 255), label.c_str());
                dl->PopClipRect();
                if(selectedTracks.count(track.id)) {
                    dl->AddRectFilled(rowMin, padMax, IM_COL32(120, 170, 255, 35));
                    dl->AddRect(ImVec2(rowMin.x + 1, rowMin.y + 1), ImVec2(rowMax.x - 1, rowMax.y - 1), IM_COL32(150, 190, 255, 255), 0.0f, 0, 2.0f);
                }
            }
            // The bottom edge resizes the row, like a track's: before the pad
            // and the preview (not from the colour, M or S reaching into it).
            const bool folderResizeHovered = trackResizeId.empty() && trackHeaderDragId.empty() && clipDragMode == ClipDragMode::None &&
                hoverRect(ImVec2(rowMin.x, rowMax.y - kTrackResizeHandleHeight), rowMax) && !overPadSwatch(pad) &&
                !ImGui::IsMouseHoveringRect(ImVec2(pad.muteX, pad.y), ImVec2(pad.right, pad.y + ImGui::GetFontSize()));
            const bool folderResizeHot = folderResizeHovered || trackResizeId == track.id;
            if(folderResizeHot) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
                if(rowShown)
                    dl->AddLine(ImVec2(rowMin.x, rowMax.y - 1.0f), ImVec2(rowMax.x, rowMax.y - 1.0f), IM_COL32(220, 220, 245, 220), 2.0f);
                if(folderResizeHovered && !ImGui::IsAnyItemActive())
                    ImGui::SetTooltip("Drag to resize this folder's row. Double-click for its default height.");
            }
            if(folderResizeHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                anyClipInteractionClaimedThisFrame = true;
                if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    // Back to the compact height.
                    if(auto* editFolder = timeline.getTrack(scope(timeline), track.id)) editFolder->trackHeight = 0.0f;
                    trackResizeId.clear();
                } else {
                    trackResizeId = track.id;
                    trackResizeStartMouseY = ImGui::GetIO().MousePos.y;
                    trackResizeStartHeight = rowHeight;
                }
            }
            if(trackResizeId == track.id) {
                // Only this row: the ones above keep their height, so the edge follows the mouse.
                if(ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                    const float height = trackResizeStartHeight + ImGui::GetIO().MousePos.y - trackResizeStartMouseY;
                    if(auto* editFolder = timeline.getTrack(scope(timeline), track.id))
                        editFolder->trackHeight = ofClamp(height, kCollapsedHeight, kMaxTrackHeight);
                }
                if(ImGui::IsMouseReleased(ImGuiMouseButton_Left)) trackResizeId.clear();
            }
            if(hoverRect(rowMin, folderPadMax) && !overPadSwatch(pad) && !folderResizeHot) {
                if(!ImGui::IsAnyItemActive())
                    ImGui::SetTooltip("Folder: mute, solo and latency apply to everything inside.\nClick the arrow to fold. Drag tracks onto it to file them; drag it to move it.\nDouble-click to rename. Right-click for folder actions. New folders: + Track on the toolbar.");
                if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    pendingTrackId = track.id;
                    pendingNewTrackDialog = false;
                    std::strncpy(pendingTrackName, track.name.c_str(), sizeof(pendingTrackName) - 1);
                    pendingTrackName[sizeof(pendingTrackName) - 1] = '\0';
                    requestRenamePopup = true;
                } else if(ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    trackPadClickedThisFrame = true;
                    selectedClips.clear();
                    if(ImGui::GetIO().MousePos.x < rowMin.x + folderIndent + 22) {
                        if(auto* editFolder = timeline.getTrack(scope(timeline), track.id)) editFolder->collapsed = !track.collapsed;
                    } else {
                        pressHeaderPad(track);
                    }
                } else if(ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
                    selectedClips.clear();
                    selectedTracks = {track.id};
                    ImGui::OpenPopup(("##folderMenu" + track.id).c_str());
                }
            }
            ofColor pickedColor;
            if(padColorSwatch(track.id, track.color, pad, pickedColor))
                setTrackColor(timeline, scope(timeline), track.id, pickedColor);
            ImGui::SetCursorScreenPos(ImVec2(pad.muteX, pad.y));
            if(playbackToggle("trackMute" + track.id, "M", track.muted, "Mute everything in this folder"))
                timeline.setTrackMuted(scope(timeline), track.id, !track.muted);
            ImGui::SameLine();
            if(playbackToggle("trackSolo" + track.id, "S", track.solo, "Solo everything in this folder"))
                timeline.setTrackSolo(scope(timeline), track.id, !track.solo);
            // The next row starts under this one, wherever its buttons are.
            ImGui::SetCursorScreenPos(ImVec2(rowMin.x, rowMax.y));
            // What is inside, one thin row per track, in each track's color.
            const ImVec2 laneMin(rowMin.x + kLabelWidth - timelineScrollX, rowMin.y);
            if(rowShown) {
                const auto& contents = contentsOfFolder(track);
                dl->PushClipRect(ImVec2(zoneLeft, rowMin.y), rowMax, true);
                const float stripTop = rowMin.y + 4.0f, stripHeight = rowHeight - 8.0f;
                const float barHeight = contents.empty() ? 0.0f : std::max(1.0f, stripHeight / contents.size());
                for(size_t i = 0; i < contents.size(); ++i) {
                    const auto& inner = *contents[i];
                    const float y1 = stripTop + i * barHeight, y2 = y1 + std::max(1.0f, barHeight - 1.0f);
                    const bool heard = inMacroScope() || timeline.isTrackAudible(inner);
                    for(const auto& clip : inner.clips) {
                        const float x1 = laneMin.x + beatOffset(clip.startBeat);
                        const float x2 = laneMin.x + beatOffset(clip.startBeat + clip.durationBeats);
                        dl->AddRectFilled(ImVec2(x1, y1), ImVec2(std::max(x1 + 1.0f, x2 - 1.0f), y2),
                                          IM_COL32(inner.color.r, inner.color.g, inner.color.b, clip.muted || !heard ? 60 : 200));
                    }
                }
                const float playheadX = laneMin.x + beatOffset(transportState.beatPosition);
                if(playheadX >= zoneLeft && playheadX <= rowMax.x)
                    dl->AddLine(ImVec2(playheadX, rowMin.y), ImVec2(playheadX, rowMax.y), kPlayhead, 2);
                dl->PopClipRect();
            }
            // A click on a folded folder's summary unfolds it.
            if(track.collapsed && !folderResizeHot && hoverRect(ImVec2(zoneLeft, rowMin.y), rowMax) && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                if(auto* editFolder = timeline.getTrack(scope(timeline), track.id)) editFolder->collapsed = false;
                emptyTrackAreaClickedThisFrame = false;
            }
            if(ImGui::BeginPopup(("##folderMenu" + track.id).c_str())) {
                ImGui::TextUnformatted(track.name.c_str());
                contextMenuSection("Appearance");
                const ImVec4 folderColor(track.color.r / 255.0f, track.color.g / 255.0f, track.color.b / 255.0f, track.color.a / 255.0f);
                float menuColor[4] = {folderColor.x, folderColor.y, folderColor.z, folderColor.w};
                if(ImGui::ColorEdit4("Folder color", menuColor, ImGuiColorEditFlags_AlphaBar)) {
                    setTrackColor(timeline, scope(timeline), track.id, ofColor(
                        static_cast<unsigned char>(ofClamp(menuColor[0] * 255.0f, 0.0f, 255.0f)),
                        static_cast<unsigned char>(ofClamp(menuColor[1] * 255.0f, 0.0f, 255.0f)),
                        static_cast<unsigned char>(ofClamp(menuColor[2] * 255.0f, 0.0f, 255.0f)),
                        static_cast<unsigned char>(ofClamp(menuColor[3] * 255.0f, 0.0f, 255.0f))));
                }
                if(ImGui::MenuItem(track.collapsed ? "Unfold" : "Fold")) {
                    if(auto* editFolder = timeline.getTrack(scope(timeline), track.id)) editFolder->collapsed = !track.collapsed;
                }
                if(ImGui::MenuItem("Rename...")) {
                    pendingTrackId = track.id;
                    pendingNewTrackDialog = false;
                    std::strncpy(pendingTrackName, track.name.c_str(), sizeof(pendingTrackName) - 1);
                    pendingTrackName[sizeof(pendingTrackName) - 1] = '\0';
                    requestRenamePopup = true;
                }
                if(ofxOceanodeTimelineAudioGraph::provider() != nullptr) {
                    const bool group = track.mixerRole == "group";
                    if(ImGui::MenuItem("Group (its own mixer bus)", nullptr, group))
                        timeline.requestGroupFolder(scopeRef(), track.id, !group);
                    if(ImGui::IsItemHovered())
                        ImGui::SetTooltip(group ? "Its channel tracks play into a bus of the Song's Mixer Pro (named after the folder).\nClick to send them to the master again."
                                                : "Its channel tracks play into a new bus of the Song's Mixer Pro (a submaster):\none fader, mute and effects for all of them.");
                }
                contextMenuSection("Arrange");
                drawTrackArrangeMenu(timeline, track);
                if(ImGui::MenuItem("Duplicate folder")) duplicateTrackId = track.id;
                if(ImGui::MenuItem("Copy folder", "Cmd+C")) copyTracksAt(timeline, track.id);
                if(const auto label = pasteLabel(timeline, false, false); !label.empty())
                    if(ImGui::MenuItem((label + " after this").c_str())) trackPaste = {true, false, track.id, 0.0};
                contextMenuSection("Remove");
                if(ImGui::MenuItem("Delete folder (keep its tracks)")) {
                    requestFolderDeletion = true; folderDeletionId = track.id; folderDeletionKeepsTracks = true;
                }
                if(ImGui::MenuItem("Delete folder and its tracks")) {
                    requestFolderDeletion = true; folderDeletionId = track.id; folderDeletionKeepsTracks = false;
                }
                ImGui::EndPopup();
            }
            continue;
        }
        const float headerY = ImGui::GetCursorPosY();
        // Keep layout state immutable for this frame. Clicking collapse mutates
        // the model, but mixing the old Dummy height with the new branch later
        // in this loop makes SetCursorPos extend the child and asserts in End().
        const bool trackCollapsed = track.collapsed;
        // A Wave Track has no per-binding rows to expand into (see
        // ofxOceanodeTimelineTrack::isWaveTrack) -- it always renders as the
        // same single always-visible clip row a collapsed track would use,
        // regardless of its own collapsed flag.
        // (A Macro Morphing Track neither: it has no bindings.)
        const bool singleRowTrack = !targetsView || trackCollapsed || track.isWaveTrack || track.isGlobalTrack || track.isMacroTrack() ||
                                    track.isMorphTrack || track.isMarkerTrack || track.isMuteTrack || track.isFxTrack;
        // Its row's height in the Clips view: its own once its bottom edge
        // was dragged, the view's default one otherwise; down to its clips'
        // titles only (labelOnlyTrackHeight).
        const float trackMinHeight = labelOnlyTrackHeight();
        const float ownTrackHeight = ofClamp(track.trackHeight > 0.0f ? track.trackHeight : timeline.getViewState().trackHeight,
                                             trackMinHeight, kMaxTrackHeight);
        // A macro track's pad has one row only (what it plays shows under it,
        // unfolded): its header is a line shorter than the other tracks'.
        auto withoutSecondRow = [&](float height) {
            return track.isMacroTrack() ? std::max(kRowHeight, height - (ImGui::GetFontSize() + kPadRowGap)) : height;
        };
        const float trackHeaderHeight = track.isWaveTrack
            ? ofClamp(track.waveTrackHeight, kWaveTrackMinHeight, kWaveTrackMaxHeight)
            : (singleRowTrack ? withoutSecondRow(!targetsView ? ownTrackHeight : kCollapsedHeight) : kHeaderHeight);
        // Each track's row (Clips view) resizes alone, from its bottom edge.
        const bool resizableTrack = track.isWaveTrack || (singleRowTrack && !targetsView);
        bool expandTrackForEditor = false;
        ImGui::SetCursorPos(ImVec2(0, headerY));
        // Keep the header as a visual/layout item only. A full-width
        // InvisibleButton steals the overlap from the color button on some
        // ImGui versions, making the picker look permanently disabled.
        ImGui::Dummy(ImVec2(contentWidth, trackHeaderHeight));
        const ImVec2 headerMin = ImGui::GetItemRectMin();
        const ImVec2 headerMax = ImGui::GetItemRectMax();
        trackHeaderRows.push_back({track.id, false, folderDepth, headerMin.y, headerMax.y});
        if(singleRowTrack) {
            dl->AddRectFilled(headerMin, headerMax, mutedTrackColor(track.color, 0.17f));
            dl->AddRectFilled(headerMin, ImVec2(headerMin.x + kLabelWidth, headerMax.y),
                              mutedTrackColor(track.color, 0.27f, 0.42f));
        } else {
            dl->AddRectFilled(headerMin, headerMax, mutedTrackColor(track.color, 0.27f, 0.42f));
        }
        // Inside folders: its indentation, a strip per folder in that folder's header colour.
        drawGutter(dl, headerMin, headerMax.y, folderIndent, folderLevels);
        // What is under this track (its lanes, a macro track's timelines) is
        // one level further in: the track's own header colour follows.
        std::vector<ImU32> insideLevels = folderLevels;
        insideLevels.push_back(mutedTrackColor(track.color, 0.27f, 0.42f));
        const GutterScope laneGutter(insideLevels, std::max(0.0f, std::min(folderIndent, kLabelWidth - 240.0f)));
        // In the Clips view a track's arrow opens and closes its clip editor,
        // as double-clicking a clip does, and + adds a lane to the clip the
        // editor shows (opening it first when it is closed).
        // (A Macro Morphing Track's clips have no lanes to edit: no arrow.)
        const bool editorArrow = !targetsView && !track.isMacroTrack() && !track.isGlobalTrack && !track.isMorphTrack &&
                                 !track.clips.empty();
        const bool editorOpenHere = scopeEditorOnTrack(track.id);
        // The clip the editor shows, or would open on: the selected clip of
        // this track, else the one it last edited, else its first.
        const ofxOceanodeTimelineClip* editorClip = nullptr;
        if(editorOpenHere) {
            const auto remembered = editorState.lastClipForTrack.find(track.id);
            const std::string clipId = editorState.editorTrackId == track.id && !innerEditorOpen()
                ? editorState.editorClipId : remembered == editorState.lastClipForTrack.end() ? std::string() : remembered->second;
            editorClip = timeline.getClip(static_cast<const ofxOceanodeTimelineSequence&>(scope(timeline)), track.id, clipId);
        }
        if(editorClip == nullptr && editorArrow) {
            auto editable = [&](const ofxOceanodeTimelineClip& clip) { return track.isWaveTrack || !clip.lanes.empty(); };
            for(const auto& clip : track.clips)
                if(!editorClip && editable(clip) && selectedClips.count({track.id, clip.id})) editorClip = &clip;
            for(const auto& clip : track.clips)
                if(!editorClip && editable(clip) && editorState.editorTrackId == track.id && clip.id == editorState.editorClipId) editorClip = &clip;
            if(editorClip == nullptr)
                for(const auto& clip : track.clips)
                    if(editable(clip) && (editorClip == nullptr || clip.startBeat < editorClip->startBeat)) editorClip = &clip;
        }
        auto openEditor = [&]() {
            editorState.editorTrackId = track.id;
            editorState.editorClipId = editorClip->id;
            editorState.editorLaneId = editorClip->lanes.empty() ? std::string() : editorClip->lanes.front().id;
            editorAnchorBindingId.clear();
            editorRowScope = {};
            editorState.clipEditorOpen = true;
            editorState.openTrackIds.insert(track.id);
            editorState.lastClipForTrack[track.id] = editorClip->id;
            expandClipLanes(track, editorClip->id);
        };
        const bool addLaneButton = editorClip != nullptr && !track.isWaveTrack && !track.isMuteTrack && !track.isFxTrack;   // (one Toggle lane)
        // ---- The pad's rows (see padRow) ----
        // First row, from the left: fold arrow, colour, name, settings and
        // +; against the right edge: M and S, with the latency correction
        // before them. What only this kind of track has goes on the second
        // row, against the right edge: a Global Track's keyframe buttons.
        // A pad too short for a second row keeps them on the first, before
        // M. (A macro track's pad has the first row only.)
        const PadRow pad = padRow(headerMin, headerMax, folderIndent);
        const float padSpacing = ImGui::GetStyle().ItemSpacing.x;
        auto padButtonWidth = [&](const char* label) { return smallButtonReserve(label) - padSpacing; };
        const float specificY = pad.hasSecondRow ? pad.secondY : pad.y;
        // Where what follows the name on the first row has to end.
        float firstRowRight = pad.muteX - padSpacing;
        // The track's latency correction, set from its right-click menu.
        const std::string latencyLabel = track.latencyOffsetMs == 0.0f ? std::string()
            : (track.latencyOffsetMs > 0.0f ? "+" : "") + ofToString(track.latencyOffsetMs, 1) + " ms";
        const float latencyX = firstRowRight - ImGui::CalcTextSize(latencyLabel.c_str()).x;
        if(!latencyLabel.empty()) firstRowRight = latencyX - padSpacing;
        // A Global Track's "+ Key" (a keyframe at the playhead), between
        // "<" and ">" (the playhead to the keyframe before, or after, where
        // it is).
        // A Marker Track's "+" (a marker at the playhead) sits there too,
        // between the same "<" and ">" (to the marker before, or after).
        // (A Marker Track's are always on the first row, against the right
        // edge, where it has no M or S.)
        constexpr float kKeyNavGap = 2.0f;
        // A Mute Track's Targets button (what it silences) sits there too.
        // (An FX Track's: its Targets and its Effects window's button.)
        const std::string muteTargetsLabel = track.isMuteTrack
            ? "-> " + ofxOceanodeTimelineMuteTrackUi::targetsLabel(scope(timeline), track)
            : track.isFxTrack ? "-> " + ofxOceanodeTimelineFxTrackUi::targetsLabel(scope(timeline), track) : std::string();
        const bool keyButtons = track.isGlobalTrack || track.isMarkerTrack || track.isMuteTrack || track.isFxTrack;
        const bool keysOnFirstRow = track.isMarkerTrack || !pad.hasSecondRow;
        const float keysY = keysOnFirstRow ? pad.y : pad.secondY;
        const float globalKeysWidth = !keyButtons ? 0.0f : track.isMuteTrack ? padButtonWidth(muteTargetsLabel.c_str())
            : track.isFxTrack ? padButtonWidth("FX") + kKeyNavGap + padButtonWidth(muteTargetsLabel.c_str())
            : padButtonWidth("<") + kKeyNavGap + padButtonWidth(track.isMarkerTrack ? "+" : "+ Key") + kKeyNavGap + padButtonWidth(">");
        const float globalKeysX = (track.isMarkerTrack || pad.hasSecondRow ? pad.right : firstRowRight) - globalKeysWidth;
        if(keyButtons && keysOnFirstRow) firstRowRight = globalKeysX - padSpacing;
        // The name gives way to the buttons that follow it.
        const float nameRight = std::max(pad.nameX, std::min(pad.nameX + ImGui::CalcTextSize(track.name.c_str()).x,
            firstRowRight - smallButtonReserve("   ") - (addLaneButton ? smallButtonReserve("+") : 0.0f)));
        const float settingsX = nameRight + padSpacing;
        const float addLaneX = settingsX + smallButtonReserve("   ");
        const float leftGroupRight = addLaneButton ? addLaneX + padButtonWidth("+") : addLaneX - padSpacing;
        // The pad itself (select, drag, rename, menu) is the column around its buttons.
        const ImVec2 padMax(headerMin.x + kLabelWidth, headerMax.y);
        auto overPadButtons = [&](float x1, float x2, float y) {
            return ImGui::IsMouseHoveringRect(ImVec2(x1, y), ImVec2(x2, y + ImGui::GetFontSize()));
        };
        // An instrument track's record arm (a keyboard plays and records it):
        // on the second row under M, else on the first, before the meter.
        // A track with a mixer strip (a channel, a return, a group, the
        // master): a small volume knob left of its meter, on its strip's Level.
        // (Only a track that makes sound: an instrument or wave channel, or
        // a mixer track. Automation tracks, of graphics or anything else, none.)
        const bool soundTrack = !track.isMarkerTrack && !track.isGlobalTrack && !track.isMorphTrack &&
            ((track.isChannelTrack() && (!track.noteGroups.empty() || track.isWaveTrack)) || track.isMixerTrack());
        const bool hasVolume = soundTrack && ofxOceanodeTimelineAudioGraph::provider() != nullptr;
        const float volumeSize = ImGui::GetFrameHeight();
        const ImVec2 volumeAt(pad.muteX - 12.0f - volumeSize, pad.y);
        const bool overVolume = hasVolume && hoverRect(volumeAt, ImVec2(volumeAt.x + volumeSize, volumeAt.y + volumeSize)) &&
                                !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
        const bool armable = !track.isMarkerTrack && !track.isFolder && !track.noteGroups.empty();
        const float armSize = ImGui::GetFontSize();
        const ImVec2 armAt = pad.hasSecondRow ? ImVec2(pad.muteX, pad.secondY)
                                              : ImVec2(pad.muteX - 12.0f - armSize - (hasVolume ? volumeSize + 3.0f : 0.0f), pad.y);
        const bool overArm = armable && hoverRect(armAt, ImVec2(armAt.x + armSize, armAt.y + armSize)) &&
                             !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
        // A channel track's effects in short, on the second row under the
        // name (left of the arm): a chip each, dim when bypassed; a click
        // bypasses it or brings it back (the Track graph has the rest).
        bool overChain = false;
        if(track.isChannelTrack() && pad.hasSecondRow && !track.isWaveTrack) {
            auto* provider = ofxOceanodeTimelineAudioGraph::provider();
            auto* source = provider == nullptr ? nullptr : timeline.channelNode(track);
            const bool missing = std::any_of(track.bindings.begin(), track.bindings.end(),
                [](const auto& binding) { return binding.missingTarget && !binding.bypass; });   // ([missing target] goes there)
            auto* host = source == nullptr ? nullptr : source->getHostContainer();
            if(source != nullptr && host != nullptr && !missing) {
                // Followed through the patch again when the canvas's nodes
                // change, or every second (a cable moved).
                auto& cached = headerChains[track.id];
                if(cached.source != source || cached.host != host || cached.revision != host->getNodesRevision() ||
                   ImGui::GetFrameCount() - cached.frame > 60) {
                    cached.source = source;
                    cached.host = host;
                    cached.revision = host->getNodesRevision();
                    cached.frame = ImGui::GetFrameCount();
                    cached.chain = provider->channelChain(*source);
                    // (Only nodes of its canvas: another canvas's revision isn't watched.)
                    cached.chain.erase(std::remove_if(cached.chain.begin(), cached.chain.end(),
                        [&](ofxOceanodeNodeModel* node) { return node == nullptr || node->getHostContainer() != host; }), cached.chain.end());
                    // Each one's On switch, found once (not every frame by name).
                    cached.on.assign(cached.chain.size(), nullptr);
                    for(size_t i = 0; i < cached.chain.size(); ++i)
                        for(auto& entry : cached.chain[i]->getParameterGroup())
                            if(auto* parameter = dynamic_cast<ofxOceanodeAbstractParameter*>(entry.get()))
                                if(asciiLower(parameter->getName()) == "on" && parameter->valueType() == typeid(bool).name()) { cached.on[i] = parameter; break; }
                }
                const auto& chain = cached.chain;
                const float chipsRight = pad.muteX - padSpacing;
                float x = pad.nameX;
                const float h = ImGui::GetFontSize();
                for(size_t i = 1; i < chain.size() && x < chipsRight - 12.0f; ++i) {
                    auto* node = chain[i];
                    ofxOceanodeAbstractParameter* on = i < cached.on.size() ? cached.on[i] : nullptr;
                    const bool enabled = on == nullptr || on->cast<bool>().getParameter().get();
                    std::string label = node->getParameterGroup().getName();
                    if(label.size() > 10) label = label.substr(0, 9) + "~";
                    const float w = std::min(ImGui::CalcTextSize(label.c_str()).x + 8.0f, chipsRight - x);
                    const ImVec2 a(x, pad.secondY), b(x + w, pad.secondY + h);
                    const bool over = hoverRect(a, b) && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
                    dl->AddRectFilled(a, b, enabled ? IM_COL32(70, 78, 92, over ? 255 : 210) : IM_COL32(45, 45, 48, over ? 230 : 170), 3.0f);
                    dl->PushClipRect(a, b, true);
                    dl->AddText(ImVec2(x + 4.0f, pad.secondY), enabled ? IM_COL32(225, 230, 240, 255) : IM_COL32(130, 130, 135, 255), label.c_str());
                    dl->PopClipRect();
                    if(!enabled) dl->AddLine(ImVec2(x + 3.0f, pad.secondY + h * 0.55f), ImVec2(b.x - 3.0f, pad.secondY + h * 0.55f), IM_COL32(150, 150, 155, 200));
                    if(over) {
                        overChain = true;
                        if(on != nullptr && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) on->cast<bool>().getParameter().set(!enabled);
                        if(!ImGui::IsAnyItemActive())
                            ImGui::SetTooltip("%s%s", node->getParameterGroup().getName().c_str(),
                                              on == nullptr ? " (no bypass)" : enabled ? "\nClick to bypass" : " (bypassed)\nClick to bring it back");
                    }
                    x += w + 3.0f;
                }
            }
        }
        const bool overPadControl = overPadSwatch(pad) || overPadButtons(settingsX, leftGroupRight, pad.y) ||
            overPadButtons(pad.muteX, pad.right, pad.y) || overArm || overVolume || overChain ||
            (keyButtons && overPadButtons(globalKeysX, globalKeysX + globalKeysWidth, keysY));
        if(armable) {
            const auto shownRef = scopeRef();
            const bool armed = timeline.isTrackArmed(shownRef, track.id);
            const bool takingNotes = timeline.isRecording() && armed;
            const ImVec2 centre(armAt.x + armSize * 0.5f, armAt.y + armSize * 0.5f);
            const float radius = armSize * 0.36f;
            // Armed: red, pulsing while it records; else a grey ring.
            ImU32 fill = IM_COL32(120, 30, 30, 255);
            if(armed) {
                const float pulse = takingNotes ? 0.65f + 0.35f * std::sin(static_cast<float>(ofGetElapsedTimef()) * 6.0f) : 1.0f;
                fill = IM_COL32(static_cast<int>(230 * pulse), 50, 45, 255);
            }
            if(armed) dl->AddCircleFilled(centre, radius, fill);
            dl->AddCircle(centre, radius, overArm ? IM_COL32(240, 240, 240, 255) : IM_COL32(150, 150, 150, 200), 0, 1.2f);
            if(timeline.isLivePlaying(shownRef, track.id)) dl->AddCircleFilled(centre, radius * 0.35f, IM_COL32(255, 255, 255, 220));
            if(overArm) {
                ImGui::SetTooltip(armed ? "Armed: the keyboard plays this track, and Record (in the toolbar) records it into a piano roll clip.\nClick to disarm."
                                        : "Arm for recording: the keyboard plays this track (several can be armed), and\nRecord in the toolbar records what you play into a piano roll clip.\nUnarmed, the keyboard plays the selected track.");
                if(ImGui::IsMouseClicked(ImGuiMouseButton_Left)) timeline.setTrackArmed(shownRef, track.id, !armed);
            }
        }
        // The arrow's strip is the whole height of the pad.
        const bool editorArrowHovered = editorArrow &&
            hoverRect(ImVec2(headerMin.x + folderIndent, headerMin.y), ImVec2(headerMin.x + folderIndent + kPadArrowSlot, headerMax.y));
        // A macro track's arrow unfolds its macro's tracks under it; in the
        // Targets view an arrow folds a track's rows. A Wave Track there has
        // nothing to fold, so it gets no arrow.
        const ImVec2 arrowAt(pad.arrowX, pad.y);
        if(track.isMacroTrack() || track.isMorphTrack) drawFoldArrow(dl, arrowAt, track.macroUnfolded);
        else if(targetsView && !track.isWaveTrack && !track.isGlobalTrack && !track.isMorphTrack && !track.isMarkerTrack && !track.isMuteTrack &&
                !track.isFxTrack)
            drawFoldArrow(dl, arrowAt, !trackCollapsed);
        else if(editorArrow) drawFoldArrow(dl, arrowAt, editorOpenHere, editorArrowHovered ? IM_COL32(255, 255, 255, 255) : labelTextColor);
        if(editorArrowHovered && !ImGui::IsAnyItemActive())
            ImGui::SetTooltip(editorOpenHere ? "Close the clip editor" : "Open the clip editor");
        if(editorArrowHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            anyClipInteractionClaimedThisFrame = true;   // keeps the selection the editor follows
            if(editorOpenHere) closeTrackEditor(track.id);
            else if(editorClip != nullptr) openEditor();
        }
        dl->PushClipRect(ImVec2(pad.nameX, headerMin.y), ImVec2(nameRight, headerMax.y), true);
        dl->AddText(ImVec2(pad.nameX, pad.y), IM_COL32(235, 235, 235, 255), track.name.c_str());
        dl->PopClipRect();
        // A binding's target parameter can disappear (node deleted, preset
        // loaded on a different graph, ...). The manager keeps the binding
        // and its data instead of dropping it, but that's invisible unless
        // the editor surfaces it somewhere - otherwise automation silently
        // stops applying with no clue why.
        const bool hasMissingTarget = std::any_of(track.bindings.begin(), track.bindings.end(),
            [](const auto& binding) { return binding.missingTarget && !binding.bypass; });
        if(hasMissingTarget) {
            // On the second row, under the name. A pad with one row has it
            // after the + button, in what room is left.
            const float labelX = pad.hasSecondRow ? pad.nameX : leftGroupRight + padSpacing;
            const float labelRight = !pad.hasSecondRow ? firstRowRight
                                   : track.isGlobalTrack ? globalKeysX - padSpacing : pad.right;
            dl->PushClipRect(ImVec2(labelX, headerMin.y), ImVec2(std::max(labelX, labelRight), headerMax.y), true);
            dl->AddText(ImVec2(labelX, specificY), IM_COL32(255, 165, 60, 255), "[missing target]");
            dl->PopClipRect();
        }

        const bool trackPadHovered = hoverRect(headerMin, padMax) && !overPadControl && !editorArrowHovered;
        if(trackPadHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            trackPadClickedThisFrame = true;
            selectedClips.clear();
            innerSelectedTracks.clear();   // (tracks of unfolded timelines are selected apart)
            pressHeaderPad(track);
        }
        if(trackPadHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            selectedClips.clear();
            if(!selectedTracks.count(track.id)) selectedTracks = {track.id};
        }
        if(trackPadHovered && !ImGui::IsAnyItemActive())
            ImGui::SetTooltip("Select track. Cmd/Ctrl-click to add or remove one, Shift-click for every track from the last one clicked.\nDrag to reorder or into a folder (every selected track, when it is one of several).\nDouble-click to rename. Right-click for track actions.");
        if(track.isMorphTrack) {
            // A Macro Morphing Track whose engine has something to say (a
            // source that does not load, a backend not ready): a mark where
            // [missing target] goes, the reason in its tooltip.
            const std::string morphStatus = timeline.morphEngineStatus(scope(timeline));
            if(!morphStatus.empty()) {
                const ImVec2 markAt(pad.hasSecondRow ? pad.nameX : leftGroupRight + padSpacing, specificY);
                const ImVec2 markSize = ImGui::CalcTextSize("[!]");
                dl->AddText(markAt, IM_COL32(255, 165, 60, 255), "[!]");
                if(hoverRect(markAt, ImVec2(markAt.x + markSize.x, markAt.y + markSize.y)) && !ImGui::IsAnyItemActive())
                    ImGui::SetTooltip("%s", morphStatus.c_str());
            }
        }
        if(selectedTracks.count(track.id)) {
            dl->AddRectFilled(headerMin, padMax, IM_COL32(120, 170, 255, 35));
            dl->AddRect(ImVec2(headerMin.x + 1, headerMin.y + 1),
                        ImVec2(headerMax.x - 1, headerMax.y - 1), IM_COL32(150, 190, 255, 255), 0.0f, 0, 2.0f);
            dl->AddLine(ImVec2(padMax.x - 1, headerMin.y + 1),
                        ImVec2(padMax.x - 1, headerMax.y - 1), IM_COL32(150, 190, 255, 255), 2.0f);
        }

        if(trackPadHovered) {
            const bool overArrowSlot = ImGui::GetIO().MousePos.x < headerMin.x + folderIndent + kPadArrowSlot;
            if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                pendingTrackId = track.id;
                pendingNewTrackDialog = false;
                std::strncpy(pendingTrackName, track.name.c_str(), sizeof(pendingTrackName) - 1);
                pendingTrackName[sizeof(pendingTrackName) - 1] = '\0';
                requestRenamePopup = true;
            } else if((track.isMacroTrack() || track.isMorphTrack) && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && overArrowSlot) {
                if(auto* editTrack = timeline.getTrack(scope(timeline), track.id)) editTrack->macroUnfolded = !track.macroUnfolded;
            } else if(targetsView && !track.isWaveTrack && !track.isGlobalTrack && !track.isMorphTrack && !track.isMarkerTrack &&
                      !track.isMuteTrack && !track.isFxTrack && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && overArrowSlot) {
                if(auto* editTrack = timeline.getTrack(scope(timeline), track.id)) editTrack->collapsed = !trackCollapsed;
            } else if(ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
                pendingTrackId = track.id;
                pendingWaveClipBeat = std::max(0.0, transportState.beatPosition);
                ImGui::OpenPopup(("##trackMenu" + track.id).c_str());
            }
        }

        // ---- First row: colour, then settings and + after the name ----
        ofColor pickedColor;
        if(padColorSwatch(track.id, track.color, pad, pickedColor))
            setTrackColor(timeline, scope(timeline), track.id, pickedColor);
        ImGui::SetCursorScreenPos(ImVec2(settingsX, pad.y));
        const bool settingsClicked = ImGui::SmallButton(("   ##clipSettings" + track.id).c_str());
        const auto settingsMin = ImGui::GetItemRectMin(), settingsMax = ImGui::GetItemRectMax();
        const ImVec2 settingsCenter((settingsMin.x + settingsMax.x) * 0.5f, (settingsMin.y + settingsMax.y) * 0.5f);
        for(int line = -1; line <= 1; ++line)
            dl->AddLine(ImVec2(settingsCenter.x - 4.0f, settingsCenter.y + line * 3.0f),
                        ImVec2(settingsCenter.x + 4.0f, settingsCenter.y + line * 3.0f), labelTextColor);
        if(settingsClicked && track.isMorphTrack) {
            // A Macro Morphing Track has no clip settings of its own: the
            // button opens the track's menu (the one a right-click on its
            // header opens). A clip's source is a double-click on the clip.
            anyClipInteractionClaimedThisFrame = true;
            pendingTrackId = track.id;
            pendingWaveClipBeat = std::max(0.0, transportState.beatPosition);
            ImGui::OpenPopup(("##trackMenu" + track.id).c_str());
        } else if(settingsClicked) {
            anyClipInteractionClaimedThisFrame = true;
            clipSettingsOpen = true;
            clipSettingsFocus = true;
            clipSettingsRef = scopeRef();
            clipSettingsScope = {};
            clipSettingsTrackId = track.id;
            clipSettingsClipId = editorClip != nullptr ? editorClip->id
                : track.clips.empty() ? std::string() : track.clips.front().id;
            clipSettingsAnchor = ImVec2(settingsMax.x + 12.0f, settingsMin.y);
        }
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip(track.isMorphTrack ? "The track's menu: routers, sources, pre-loading" : "Clip settings shared by all lanes");
        if(addLaneButton) {
            ImGui::SetCursorScreenPos(ImVec2(addLaneX, pad.y));
            ImGui::PushStyleColor(ImGuiCol_Text, labelTextColor);
            const bool addLane = ImGui::SmallButton(("+##addLane" + track.id).c_str());
            ImGui::PopStyleColor();
            if(addLane) {
                anyClipInteractionClaimedThisFrame = true;
                addLanePopupAnchor = ImVec2(ImGui::GetItemRectMax().x + 20.0f,
                                            (ImGui::GetItemRectMin().y + ImGui::GetItemRectMax().y) * 0.5f);
                if(!editorOpenHere || editorState.editorTrackId != track.id || innerEditorOpen()) openEditor();
                requestAddLanePopup = true;   // opened by the clip editor below
            }
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Add another lane to %s", editorClip->name.c_str());
        }
        if(track.isGlobalTrack) {
            // ---- Second row: a Global Track's keyframe buttons ----
            int step = 0;
            ImGui::PushStyleColor(ImGuiCol_Text, labelTextColor);
            ImGui::SetCursorScreenPos(ImVec2(globalKeysX, specificY));
            if(ImGui::SmallButton(("<##prevGlobalKey" + track.id).c_str())) step = -1;
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Playhead to the previous keyframe");
            ImGui::SameLine(0.0f, kKeyNavGap);
            const bool keyAtPlayhead = globalKeyAtBeat(track, std::max(0.0, transportState.beatPosition));
            if(keyAtPlayhead) pushKeyAtPlayheadStyle(track.color);
            const bool addKey = ImGui::SmallButton(("+ Key##addGlobalKey" + track.id).c_str());
            if(keyAtPlayhead) ImGui::PopStyleColor(4);
            if(addKey) {
                anyClipInteractionClaimedThisFrame = true;
                requestGlobalKeyframe = true;
                globalKeyPaste = false;
                globalKeyScope = {};
                globalKeyTrackId = track.id;
                globalKeyClipId.clear();
                globalKeyBeat = std::max(0.0, transportState.beatPosition);
            }
            if(ImGui::IsItemHovered())
                ImGui::SetTooltip("Add keyframe: store every parameter of the patch at the playhead.\n"
                                  "A keyframe already there is overwritten. Playback interpolates\n"
                                  "the parameters that differ between keyframes.%s",
                                  keyAtPlayhead ? "\nThe playhead is on a keyframe: this overwrites it." : "");
            ImGui::SameLine(0.0f, kKeyNavGap);
            if(ImGui::SmallButton((">##nextGlobalKey" + track.id).c_str())) step = 1;
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Playhead to the next keyframe");
            ImGui::PopStyleColor();
            if(step != 0) {
                anyClipInteractionClaimedThisFrame = true;
                const double here = transportState.beatPosition;
                double target = 0.0;
                bool found = false;
                for(const auto& keyClip : track.clips) {
                    const double clipEnd = keyClip.startBeat + keyClip.durationBeats;
                    const int cycles = keyClip.repeatContent
                        ? std::max(1, static_cast<int>(std::ceil(keyClip.durationBeats / std::max(1e-6, cycleDuration(keyClip))))) : 1;
                    for(int cycle = 0; cycle < std::min(cycles, 4096); ++cycle)
                        for(const auto& keyframe : keyClip.globalKeyframes) {
                            const double beat = sourceToTimelineBeat(keyClip, keyframe.beat, cycle);
                            if(beat < keyClip.startBeat - 1e-6 || beat > clipEnd + 1e-6) continue; // cut off by the clip
                            if(step < 0 ? beat >= here - 1e-4 : beat <= here + 1e-4) continue;
                            if(!found || (step < 0 ? beat > target : beat < target)) { target = beat; found = true; }
                        }
                }
                if(found) seekShownTimeline(timeline, target);
            }
        }
        if(track.isMuteTrack) {
            // ---- A Mute Track's targets (the popup chooses them) ----
            ImGui::PushStyleColor(ImGuiCol_Text, labelTextColor);
            ImGui::SetCursorScreenPos(ImVec2(globalKeysX, keysY));
            if(ofxOceanodeTimelineMuteTrackUi::drawTargetsButton(timeline, scope(timeline), track, muteTargetsLabel))
                anyClipInteractionClaimedThisFrame = true;
            ImGui::PopStyleColor();
        }
        if(track.isFxTrack) {
            // ---- An FX Track's Effects window and targets ----
            ImGui::PushStyleColor(ImGuiCol_Text, labelTextColor);
            ImGui::SetCursorScreenPos(ImVec2(globalKeysX, keysY));
            if(ofxOceanodeTimelineFxTrackUi::drawEffectsButton(track)) anyClipInteractionClaimedThisFrame = true;
            ImGui::SameLine(0.0f, kKeyNavGap);
            if(ofxOceanodeTimelineFxTrackUi::drawTargetsButton(timeline, scope(timeline), track, muteTargetsLabel))
                anyClipInteractionClaimedThisFrame = true;
            ImGui::PopStyleColor();
        }
        if(track.isMarkerTrack) {
            // ---- First row, after the name: a Marker Track's marker buttons ----
            int step = 0;
            ImGui::PushStyleColor(ImGuiCol_Text, labelTextColor);
            ImGui::SetCursorScreenPos(ImVec2(globalKeysX, keysY));
            if(ImGui::SmallButton(("<##prevTrackMarker" + track.id).c_str())) step = -1;
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Playhead to the previous marker");
            ImGui::SameLine(0.0f, kKeyNavGap);
            if(ImGui::SmallButton(("+##addTrackMarker" + track.id).c_str())) {
                anyClipInteractionClaimedThisFrame = true;
                requestNewTrackMarker = true;
                newTrackMarkerTrackId = track.id;
                newTrackMarkerBeat = std::max(0.0, transportState.beatPosition);
                trackMarkerPopupAnchor = ImVec2(ImGui::GetItemRectMax().x + 8.0f, ImGui::GetItemRectMin().y);
            }
            if(ImGui::IsItemHovered())
                ImGui::SetTooltip("Add a marker at the playhead: a title, a description and the colour\n"
                                  "of the section it starts. Markers are numbered in time order, from 0:\n"
                                  "a Timeline node's Go To Marker jumps to one by its number.");
            ImGui::SameLine(0.0f, kKeyNavGap);
            if(ImGui::SmallButton((">##nextTrackMarker" + track.id).c_str())) step = 1;
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Playhead to the next marker");
            ImGui::PopStyleColor();
            if(step != 0) {
                anyClipInteractionClaimedThisFrame = true;
                const double here = transportState.beatPosition;
                double target = 0.0;
                bool found = false;
                for(const auto& marker : track.trackMarkers) {
                    if(step < 0 ? marker.beat >= here - 1e-4 : marker.beat <= here + 1e-4) continue;
                    if(!found || (step < 0 ? marker.beat > target : marker.beat < target)) { target = marker.beat; found = true; }
                }
                if(found) seekShownTimeline(timeline, target);
            }
        }
        // ---- First row, against the right edge: latency, M and S ----
        // (A Marker Track plays nothing: no M or S. Its solo would silence
        // every other track.)
        if(!track.isMarkerTrack) {
            ImGui::SetCursorScreenPos(ImVec2(pad.muteX, pad.y));
            if(playbackToggle("trackMute" + track.id, "M", track.muted, "Mute track"))
                timeline.setTrackMuted(scope(timeline), track.id, !track.muted);
            // (A Mute Track has no S: it only silences, and stays on through solos.)
            if(!track.isMuteTrack && !track.isFxTrack) {
                ImGui::SameLine();
                // Shows the solo playback uses, which a Toggle lane may be driving.
                const bool soloed = track.solo; // (a Toggle lane driving it is the engine's playback state)
                if(playbackToggle("trackSolo" + track.id, "S", soloed, "Solo track (multiple solos allowed)"))
                    timeline.setTrackSolo(scope(timeline), track.id, !soloed);
            }
        }
        // The volume knob: its strip's Level (drag up and down, Shift for fine,
        // double-click for 0 dB; right-click to automate it).
        if(hasVolume) {
            auto* provider = ofxOceanodeTimelineAudioGraph::provider();
            ofxOceanodeNodeModel* stripMixer = nullptr;
            int stripKind = 0, stripIndex = -1;
            if(track.isMixerTrack()) {
                stripMixer = timeline.mixerOf(track);
                stripKind = ofxOceanodeTimelineManager::mixerKind(track);
                stripIndex = timeline.mixerIndexOf(track);
            } else if(auto* node = trackInstrumentNode(timeline, track)) {
                stripMixer = timeline.channelMixerOf(*node);
                stripIndex = timeline.channelStripOf(*node);
            }
            ofxOceanodeTimelineAudioGraphProvider::StripControl level;
            if(stripMixer != nullptr && (stripKind == 3 || stripIndex >= 0) &&
               provider->stripControl(*stripMixer, stripKind, stripIndex, "Level", level)) {
                ImGui::SetCursorScreenPos(volumeAt);
                ImGui::PushID(("volume" + track.id).c_str());
                ImGui::InvisibleButton("##volume", ImVec2(volumeSize, volumeSize));
                const bool active = ImGui::IsItemActive();
                float value = level.value;
                if(active && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)) {
                    const float range = std::max(1e-3f, level.maximum - level.minimum);
                    const float speed = (ImGui::GetIO().KeyShift ? 0.1f : 1.0f) * range / 200.0f;
                    value = ofClamp(value - ImGui::GetIO().MouseDelta.y * speed, level.minimum, level.maximum);
                    if(value != level.value) provider->setStripControl(*stripMixer, stripKind, stripIndex, "Level", value);
                }
                if(ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    value = ofClamp(1.0f, level.minimum, level.maximum);
                    provider->setStripControl(*stripMixer, stripKind, stripIndex, "Level", value);
                }
                const float t = ofClamp((value - level.minimum) / std::max(1e-3f, level.maximum - level.minimum), 0.0f, 1.0f);
                const ImVec2 centre(volumeAt.x + volumeSize * 0.5f, volumeAt.y + volumeSize * 0.5f);
                const float radius = volumeSize * 0.42f;
                const float start = 0.75f * IM_PI, sweep = 1.5f * IM_PI;
                dl->AddCircleFilled(centre, radius, IM_COL32(40, 40, 46, 255));
                dl->PathArcTo(centre, radius - 1.0f, start, start + sweep * t, 16);
                dl->PathStroke(IM_COL32(110, 190, 240, 255), 0, 2.0f);
                const float angle = start + sweep * t;
                dl->AddLine(centre, ImVec2(centre.x + std::cos(angle) * radius * 0.8f, centre.y + std::sin(angle) * radius * 0.8f),
                            IM_COL32(235, 235, 235, 255), 1.5f);
                if(ImGui::IsItemHovered() || active) {
                    const float db = value > 1e-5f ? 20.0f * std::log10(value) : -120.0f;
                    if(db > -120.0f) ImGui::SetTooltip("Volume: %.1f dB (its mixer strip)\nDrag; Shift for fine; double-click for 0 dB; right-click to automate", db);
                    else ImGui::SetTooltip("Volume: silent (its mixer strip)");
                }
                if(ImGui::BeginPopupContextItem("##volumeMenu")) {
                    // (Made on demand, used at once: the mixer keeps it while a track binds it.)
                    auto* extension = container != nullptr ? container->getAutomationExtension() : nullptr;
                    if(auto* parameter = provider->stripControlParameter(*stripMixer, stripKind, stripIndex, "Level");
                       parameter != nullptr && extension != nullptr)
                        extension->drawParameterMenu(*parameter);
                    else ImGui::TextDisabled("Not automatable.");
                    ImGui::EndPopup();
                }
                ImGui::PopID();
            }
        }
        // A mixer track's meter (a return, a group's bus, the master).
        float mixerLevel = -1.0f;
        if(soundTrack && track.isMixerTrack())
            if(auto* provider = ofxOceanodeTimelineAudioGraph::provider())
                if(auto* mixer = timeline.mixerOf(track))
                    mixerLevel = provider->mixerStripLevel(*mixer, ofxOceanodeTimelineManager::mixerKind(track), timeline.mixerIndexOf(track));
        if(mixerLevel >= 0.0f) {
            const float meterWidth = 5.0f, height = ImGui::GetFrameHeight();
            const ImVec2 a(pad.muteX - meterWidth - 5.0f, pad.y), b(a.x + meterWidth, a.y + height);
            dl->AddRectFilled(a, b, IM_COL32(16, 16, 18, 255), 1.0f);
            const float db = mixerLevel > 1e-6f ? 20.0f * std::log10(mixerLevel) : -120.0f;
            const float t = ofClamp((db + 60.0f) / 66.0f, 0.0f, 1.0f);
            if(t > 0.0f)
                dl->AddRectFilled(ImVec2(a.x, b.y - (b.y - a.y) * t), b,
                                  db > 0.0f ? IM_COL32(235, 70, 60, 255) : db > -6.0f ? IM_COL32(230, 200, 70, 255) : IM_COL32(90, 200, 110, 255), 1.0f);
            if(ImGui::IsMouseHoveringRect(a, b))
                ImGui::SetTooltip(db > -120.0f ? "Level: %.1f dB" : "Level: silent", db);
        }
        // An instrument track's meter, left of M: the level of the mixer
        // strip its audio reaches (none when it reaches no mixer).
        if(!track.isMarkerTrack && !track.isMixerTrack() &&
           (track.isChannelTrack() ? soundTrack : !track.noteGroups.empty()))
            if(auto* provider = ofxOceanodeTimelineAudioGraph::provider())
                if(auto* node = trackInstrumentNode(timeline, track)) {
                    // (Through the frame's cached mixer and strip: no second walk of the patch.)
                    auto* levelMixer = timeline.channelMixerOf(*node);
                    const int levelStrip = levelMixer == nullptr ? -1 : timeline.channelStripOf(*node);
                    const float level = levelStrip < 0 ? -1.0f : provider->mixerStripLevel(*levelMixer, 0, levelStrip);
                    if(level >= 0.0f) {
                        const float meterWidth = 5.0f, height = ImGui::GetFrameHeight();
                        const ImVec2 a(pad.muteX - meterWidth - 5.0f, pad.y), b(a.x + meterWidth, a.y + height);
                        auto* meterDl = ImGui::GetWindowDrawList();
                        meterDl->AddRectFilled(a, b, IM_COL32(16, 16, 18, 255), 1.0f);
                        // -60 dB at the bottom, +6 dB at the top.
                        const float db = level > 1e-6f ? 20.0f * std::log10(level) : -120.0f;
                        const float t = ofClamp((db + 60.0f) / 66.0f, 0.0f, 1.0f);
                        if(t > 0.0f) {
                            const ImU32 fill = db > 0.0f ? IM_COL32(235, 70, 60, 255)
                                             : db > -6.0f ? IM_COL32(230, 200, 70, 255) : IM_COL32(90, 200, 110, 255);
                            meterDl->AddRectFilled(ImVec2(a.x, b.y - (b.y - a.y) * t), b, fill, 1.0f);
                        }
                        if(ImGui::IsMouseHoveringRect(a, b))
                            ImGui::SetTooltip(db > -120.0f ? "Level: %.1f dB (its mixer strip)" : "Level: silent (its mixer strip)", db);
                    }
                }
        if(!latencyLabel.empty()) {
            const ImVec2 size = ImGui::CalcTextSize(latencyLabel.c_str());
            const ImVec2 at(latencyX, pad.y);
            ImGui::GetWindowDrawList()->AddText(at, IM_COL32(230, 190, 90, 220), latencyLabel.c_str());
            if(ImGui::IsMouseHoveringRect(at, ImVec2(at.x + size.x, at.y + size.y)))
                ImGui::SetTooltip("Latency correction (track right-click menu)");
        }

        const ImVec4 color(track.color.r / 255.0f, track.color.g / 255.0f, track.color.b / 255.0f, track.color.a / 255.0f);
        if(ImGui::BeginPopup(("##trackMenu" + track.id).c_str())) {
            ImGui::TextUnformatted(track.name.c_str());
            drawSynthNavigation(timeline, track);
            contextMenuSection("Appearance");
            float menuColor[4] = {color.x, color.y, color.z, color.w};
            if(ImGui::ColorEdit4("Track color", menuColor, ImGuiColorEditFlags_AlphaBar)) {
                setTrackColor(timeline, scope(timeline), track.id, ofColor(
                    static_cast<unsigned char>(ofClamp(menuColor[0] * 255.0f, 0.0f, 255.0f)),
                    static_cast<unsigned char>(ofClamp(menuColor[1] * 255.0f, 0.0f, 255.0f)),
                    static_cast<unsigned char>(ofClamp(menuColor[2] * 255.0f, 0.0f, 255.0f)),
                    static_cast<unsigned char>(ofClamp(menuColor[3] * 255.0f, 0.0f, 255.0f))));
            }
            if(!track.isWaveTrack && !track.isMorphTrack && !track.isMarkerTrack) {
                // The toolbar has no view selector: this is the way into the
                // target rows, and back to the clips.
                const bool rowsShown = targetsView && !trackCollapsed;
                if(ImGui::MenuItem(rowsShown ? "Hide target rows" : "Show target rows")) {
                    targetsView = true;
                    if(auto* editTrack = timeline.getTrack(scope(timeline), track.id)) editTrack->collapsed = rowsShown;
                }
                if(targetsView && ImGui::MenuItem("Back to clips view")) targetsView = false;
            }

            if(track.isMacroTrack()) {
                contextMenuSection("Macro timeline");
                if(ImGui::MenuItem("Open its timeline")) {
                    // Its own view (with a way back on the scope bar), next frame: never mid-iteration.
                    requestPlacedScope(timeline, track);
                }
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("Show the timeline this track places, on its own.");
                if(ImGui::MenuItem("Unfold its tracks here", nullptr, track.macroUnfolded))
                    if(auto* editTrack = timeline.getTrack(scope(timeline), track.id)) editTrack->macroUnfolded = !track.macroUnfolded;
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("Show the macro's tracks under this one, with their clips where\n"
                                      "this track's clips play them, and edit them in place.");
                // A Macro of the library (a "global" one): written back to it,
                // with its timelines as they were edited here.
                auto* savedMacroCanvas = timeline.findMacroContainer(scope(timeline), track);
                const bool globalMacro = savedMacroCanvas != nullptr && timeline.macroIsGlobal(*savedMacroCanvas);
                if(ImGui::MenuItem("Save Macro", nullptr, false, globalMacro)) {
                    saveMacroTrackId = track.id;   // after the rows: other instances of the Macro reload it
                    ImGui::CloseCurrentPopup();
                }
                if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip(globalMacro
                        ? "Save this Macro to the library as it is now, with the changes made\n"
                          "to its timelines here. Its other instances reload it."
                        : "Only a Macro of the library (a global one) is saved from here.\n"
                          "A local Macro is saved with the preset.");
                contextMenuSection("Gating");
                if(ImGui::MenuItem("Gate macro (on only around clips)", nullptr, track.macroGate))
                    if(auto* editTrack = timeline.getTrack(scope(timeline), track.id)) editTrack->macroGate = !track.macroGate;
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("Switch the macro's Active on only around this track's clips:\n"
                                      "on a pre-roll before a clip starts, off a tail after it ends.\n"
                                      "Gates inside the macro rest at each clip's end.");
                if(track.macroGate) {
                    float preRoll = track.macroPreRollMs, tail = track.macroTailMs;
                    ImGui::SetNextItemWidth(120.0f);
                    const bool preChanged = ImGui::DragFloat("Pre-roll ms", &preRoll, 1.0f, 0.0f, kMaxMacroGateMs, "%.0f");
                    ImGui::SetNextItemWidth(120.0f);
                    const bool tailChanged = ImGui::DragFloat("Tail ms", &tail, 5.0f, 0.0f, kMaxMacroGateMs, "%.0f");
                    if(preChanged || tailChanged)
                        if(auto* editTrack = timeline.getTrack(scope(timeline), track.id)) {
                            editTrack->macroPreRollMs = ofClamp(preRoll, 0.0f, kMaxMacroGateMs);
                            editTrack->macroTailMs = ofClamp(tail, 0.0f, kMaxMacroGateMs);
                        }
                }
            }
            if(track.isMorphTrack) {
                contextMenuSection("Macro morphing");
                if(ImGui::MenuItem("Macro Morphing Routers")) {
                    openMorphRouters(timeline);
                    ImGui::CloseCurrentPopup();
                }
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("The routers every source of this track is read through:\n"
                                      "the ports of a Timeline node that points at this timeline.");
                {
                    float preload = track.morphPreloadSeconds;
                    ImGui::SetNextItemWidth(150.0f);
                    if(ImGui::DragFloat("Pre-load next source (s)##morphPreload", &preload, 0.05f, 0.0f, 30.0f, preload > 0.0f ? "%.2f s" : "off"))
                        if(auto* editTrack = timeline.getTrack(scope(timeline), track.id)) {
                            editTrack->morphPreloadSeconds = ofClamp(preload, 0.0f, 30.0f);
                        }
                    if(ImGui::IsItemHovered())
                        ImGui::SetTooltip("Load the next clip's source this long before the clip starts, so the frame it starts on\n"
                                          "does not stall. Loaded ahead, the source runs silent: its portals publish, it takes\n"
                                          "GPU memory and its synths may start. Off: it loads when the playhead reaches it.\n"
                                          "A Morph set to run in place loads no second source: it is prepared on the running\n"
                                          "graph this long before its overlap (2 s when off), while the timeline plays. The nodes\n"
                                          "it adds start then, unconnected. Not on a source whose patch was opened.\n"
                                          "Both also apply to the clip the loop's start plays, before the loop wraps.");
                }
                {
                    // The clips whose source was made at another tempo than they play it at.
                    int unmatched = 0;
                    for(const auto& candidate : track.clips) {
                        const double sourceStretch = timeline.morphSourceTempoStretch(scope(timeline), candidate);
                        if(sourceStretch > 0.0 &&
                           std::abs(ofxOceanodeTimelineClipTime::effectiveStretch(candidate) - sourceStretch) > 1e-6) ++unmatched;
                    }
                    if(ImGui::MenuItem("Match source tempo on all clips", nullptr, false, unmatched > 0)) {
                        timeline.matchMorphSourceTempos(scope(timeline), track.id);
                        ImGui::CloseCurrentPopup();
                    }
                    if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                        ImGui::SetTooltip(unmatched > 0
                            ? "Play every source at the speed it has in its own preset: each clip is stretched\n"
                              "by this timeline's tempo over its source's, and the clips after it move along,\n"
                              "so every overlap and gap keeps its length. The other tracks stay where they are.\n"
                              "A fixed ratio: do it again after a tempo change."
                            : "Every clip already plays its source at the tempo it was made at\n"
                              "(or its source has no tempo of its own).");
                    // The way back, for every stretched clip.
                    const bool stretched = std::any_of(track.clips.begin(), track.clips.end(),
                        [&](const auto& candidate) { return timeline.isClipStretched(candidate); });
                    if(ImGui::MenuItem("Restore length on all clips", nullptr, false, stretched)) {
                        timeline.restoreMorphClipLengths(scope(timeline), track.id);
                        ImGui::CloseCurrentPopup();
                    }
                    if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                        ImGui::SetTooltip(stretched
                            ? "Undo the stretch of every clip: each source beat for beat again, at this\n"
                              "timeline's tempo, and the clips after it move back, so every overlap and gap\n"
                              "keeps its length. A clip stretched by hand is restored too."
                            : "No clip is stretched: every source already plays beat for beat.");
                }
            }
            // Which Mute tracks silence it.
            ofxOceanodeTimelineMuteTrackUi::drawMutedByMenu(timeline, scope(timeline), track);
            // Its Relations: the tracks all its Piano Roll clips avoid or follow.
            {
                auto& relationSequence = scope(timeline);
                // (Piano Rolls, Drum Grids, and a Wave track's clips)
                auto hasNotes = [](const ofxOceanodeTimelineTrack& t) {
                    return !t.noteGroups.empty() || (t.isWaveTrack && !t.clips.empty()) || std::any_of(t.clips.begin(), t.clips.end(), [](const auto& c) {
                        return std::any_of(c.lanes.begin(), c.lanes.end(), [](const auto& l) { return ofxOceanodeTimelineLaneUsesNoteRoles(l.type); });
                    });
                };
                if(hasNotes(track)) {
                    const std::string trackId = track.id;
                    std::string label = "Chance";
                    if(!track.relations.empty()) {
                        label += ":";
                        for(const auto& relation : track.relations)
                            if(const auto* other = timeline.getTrack(relationSequence, relation.trackId))
                                label += std::string(relation.mode == 1 ? " follows " : relation.mode == 2 ? " answers " : " avoids ") + other->name + (&relation == &track.relations.back() ? "" : ",");
                    }
                    if(ImGui::BeginMenu((label + "###trackRelation").c_str())) {
                        drawTrackChance(timeline, relationSequence, trackId);
                        ImGui::EndMenu();
                    } else if(ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("How often this track plays, all in one place (the roll's Chance tab shows the same):\n"
                                          "its phrases and their chance, its notes' chance, and the other tracks it waits for or follows.");
                    }
                }
            }
            contextMenuSection("Create");
            if(track.isMarkerTrack) {
                // Its markers: where the menu was opened (the playhead, from the pad).
                if(ImGui::MenuItem("Add marker here")) {
                    requestNewTrackMarker = true;
                    newTrackMarkerTrackId = track.id;
                    newTrackMarkerBeat = snapBeat(std::max(0.0, pendingWaveClipBeat));
                    trackMarkerPopupAnchor = ImGui::GetMousePos();
                    ImGui::CloseCurrentPopup();
                }
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("A marker here, opened to set its title, description and colour.");
            } else if(track.isMorphTrack) {
                // Its clips play sources: a new one comes with its source,
                // after the last clip and overlapping it.
                if(ImGui::MenuItem("Add Morphing Source")) {
                    morphFolderRequest = true;   // the folder dialog, after the track loop
                    morphFolderRef = morphRefHere(timeline);
                    ImGui::CloseCurrentPopup();
                }
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("Choose a macro folder: it is added to this track's sources and gets a clip\n"
                                      "after the last one, overlapping it (the overlap is the transition).");
            } else if(ImGui::MenuItem(track.isWaveTrack ? "Add new wave clip" : "New clip")) {
                if(track.isFxTrack) {
                    // Two bars with their Toggle lane, a block on the last two beats (no lane type to pick).
                    const auto clipId = timeline.createClip(scope(timeline), track.id, "FX", snapBeat(std::max(0.0, pendingWaveClipBeat)),
                                                            2.0 * timeline.beatsPerBarOf(scope(timeline)));
                    if(!clipId.empty()) {
                        timeline.fillFxPattern(scope(timeline), track.id, clipId, 2, 2.0);
                        selectedClips.clear();
                        selectedClips.insert({track.id, clipId});
                    }
                } else if(track.isMuteTrack) {
                    // A bar with its Toggle lane, to draw the gaps in (no lane type to pick).
                    const auto clipId = timeline.createClip(scope(timeline), track.id, "Mute", snapBeat(std::max(0.0, pendingWaveClipBeat)),
                                                            timeline.beatsPerBarOf(scope(timeline)));
                    if(!clipId.empty()) { selectedClips.clear(); selectedClips.insert({track.id, clipId}); }
                } else if(track.isMacroTrack()) {
                    // A macro clip: one pass of the macro's timeline.
                    const auto clipId = timeline.createMacroClip(scope(timeline), track.id, snapBeat(std::max(0.0, pendingWaveClipBeat)));
                    if(!clipId.empty()) { selectedClips.clear(); selectedClips.insert({track.id, clipId}); }
                } else if(track.isWaveTrack) {
                    // Wave clips need a file before they are useful, so this
                    // asks for one and creates the clip around it.
                    waveFileRequest = WaveFileRequest::NewClip;
                    waveFileRequestTrackId = track.id;
                    waveFileRequestBeat = pendingWaveClipBeat;
                } else {
                    pendingTrackId = track.id;
                    pendingClipName[0] = '\0';
                    pendingClipBindingId = track.bindings.empty() ? std::string() : track.bindings.front().id;
                    pendingClipLaneType = track.bindings.empty() ? 1 : optionIndexForBinding(track.bindings.front());
                    pendingStartBeat = snapBeat(pendingWaveClipBeat);
                    pendingDurationBeats = timeline.beatsPerBarOf(scope(timeline));
                    pendingClipScope = {};
                    requestClipPopup = true;
                }
                ImGui::CloseCurrentPopup();
            }
            if(const auto label = pasteLabel(timeline, true, true); !label.empty() && !track.isMorphTrack && !track.isMarkerTrack) {
                if(ImGui::MenuItem(label.c_str())) {
                    trackPaste = {true, true, track.id, snapBeat(pendingWaveClipBeat)};
                    ImGui::CloseCurrentPopup();
                }
            }
            if(!track.isMorphTrack && !track.isMarkerTrack && ImGui::MenuItem("Load clip from disk...")) {
                clipFileRequest = ClipFileRequest::Load;
                clipFileTrackId = track.id;
                clipImportBeat = snapBeat(pendingWaveClipBeat);
            }
            if(!track.isWaveTrack && !track.isMorphTrack && !track.isMarkerTrack) {
                const bool canCaptureState = std::any_of(track.bindings.begin(), track.bindings.end(), [](const auto& binding) {
                    return binding.valueType == typeid(float).name() ||
                           binding.valueType == typeid(int).name() ||
                           binding.valueType == typeid(bool).name() ||
                           binding.valueType == typeid(std::vector<float>).name() ||
                           binding.valueType == typeid(std::vector<int>).name() ||
                           binding.valueType == typeid(std::vector<bool>).name();
                });
                if(ImGui::MenuItem("Capture state as curve points", nullptr, false, canCaptureState)) {
                    timeline.captureStateAsCurvePoints(scope(timeline), track.id, std::string(), transportState.beatPosition);
                    ImGui::CloseCurrentPopup();
                }
            }

            if(track.isWaveTrack || !track.bindings.empty()) contextMenuSection("Automation");
            if(track.isWaveTrack) {
                if(ImGui::MenuItem("Edit track volume automation", nullptr, false, !track.clips.empty())) {
                    timeline.createWaveVolumeLane(scope(timeline), track.id, track.clips.front().id);
                    editorState.editorTrackId = track.id;
                    editorState.editorClipId = track.clips.front().id;
                    editorState.editorLaneId.clear();
                    editorRowScope = {};
                    editorState.clipEditorOpen = true;
                }
                if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("Volume automation applies to the whole track");
            }
            if(!track.bindings.empty()) {
                // Reachable here too (not just the per-binding row's own
                // menu) because that row only exists while the track is
                // expanded -- a collapsed track would otherwise have no way
                // to reach blend mode at all.
                if(ImGui::BeginMenu("Blend mode")) {
                    if(track.bindings.size() == 1) {
                        drawBlendModeOptions(timeline, track.id, track.bindings.front());
                    } else {
                        for(const auto& binding : track.bindings) {
                            const std::string label = compactParameterName(binding.parameterPath);
                            if(ImGui::BeginMenu(label.c_str())) {
                                drawBlendModeOptions(timeline, track.id, binding);
                                ImGui::EndMenu();
                            }
                        }
                    }
                    ImGui::EndMenu();
                }
                contextMenuSection("Parameters");
                // Same reasoning as "Blend mode" above -- give a collapsed
                // track a way to unbind a parameter without having to
                // expand it first to reach the per-binding row's own menu.
                if(ImGui::BeginMenu("Remove from Timeline")) {
                    for(const auto& binding : track.bindings) {
                        const std::string label = compactParameterName(binding.parameterPath);
                        if(ImGui::Selectable(label.c_str())) {
                            removeBindingTrackId = track.id;
                            removeBindingId = binding.id;
                            requestRemoveBinding = true;
                            ImGui::CloseCurrentPopup();
                        }
                    }
                    ImGui::EndMenu();
                }
            }

            contextMenuSection("Track");
            {
                float latencyMs = track.latencyOffsetMs;
                ImGui::SetNextItemWidth(150.0f);
                if(ImGui::DragFloat("Latency (ms)##trackLatency", &latencyMs, 0.25f,
                                    -kMaxTrackLatencyOffsetMs, kMaxTrackLatencyOffsetMs, "%+.1f ms"))
                    timeline.setTrackLatencyOffset(scope(timeline), track.id, latencyMs);
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("Moves when this track's notes and events reach their\n"
                                      "instruments: positive later, negative earlier.\n"
                                      "Double-click to type a value. Sample-accurate targets only.");
                if(track.latencyOffsetMs != 0.0f && ImGui::MenuItem("Reset latency"))
                    timeline.setTrackLatencyOffset(scope(timeline), track.id, 0.0f);
            }
            if(ImGui::MenuItem("Rename track")) {
                pendingTrackId = track.id;
                pendingNewTrackDialog = false;
                std::strncpy(pendingTrackName, track.name.c_str(), sizeof(pendingTrackName) - 1);
                pendingTrackName[sizeof(pendingTrackName) - 1] = '\0';
                requestRenamePopup = true;
                ImGui::CloseCurrentPopup();
            }
            // Its synth, effects and mixer strip as compact pads.
            if((track.isChannelTrack() || !track.noteGroups.empty()) && trackInstrumentNode(timeline, track) != nullptr) {
                if(ImGui::MenuItem("Track graph", nullptr, channelPanelOpen && selectedTracks.count(track.id) > 0)) {
                    selectedClips.clear();
                    selectedTracks = {track.id};
                    channelPanelOpen = true;
                    ImGui::CloseCurrentPopup();
                }
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("Shows this track's synth, its effects and its mixer strip\n"
                                      "as compact pads under the timeline.");
                if(track.isChannelTrack()) {
                    if(auto* provider = ofxOceanodeTimelineAudioGraph::provider())
                        if(auto* synth = provider->soundSource(*trackInstrumentNode(timeline, track)))
                            drawReplaceMenu(timeline, *synth, false);
                }
            }
            // Promote / release: a plain instrument track as a channel track
            // (its graph and strip follow it), or a channel track plain again.
            if(!track.noteGroups.empty() && !track.isWaveTrack && ofxOceanodeTimelineAudioGraph::provider() != nullptr) {
                const char* label = track.isChannelTrack() ? "Make it a plain instrument track" : "Make it a channel track";
                if(ImGui::MenuItem(label)) {
                    std::string error;
                    if(!timeline.setChannelTrack(scope(timeline), track.id, !track.isChannelTrack(), error)) {
                        channelErrorMessage = error;
                        requestChannelErrorPopup = true;
                    }
                }
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip(track.isChannelTrack()
                        ? "It stops being a channel: no Track graph or strip link, Delete and Duplicate copy only the track. Its nodes stay."
                        : "Its instrument's graph shows in the Track graph and its mixer strip follows the track (its sound must reach a Mixer Pro).");
            }
            // A part that plays the harmony: a pad (its chords) or a bass line.
            if(!track.noteGroups.empty() && !scope(timeline).harmony.chords.empty() && ImGui::BeginMenu("Fill from harmony")) {
                const auto& chords = scope(timeline).harmony.chords;
                const double from = chords.front().beat, to = chords.back().beat + chords.back().length;
                if(ImGui::MenuItem("A pad (its chords)")) timeline.fillFromHarmony(scope(timeline), track.id, from, to, false);
                if(ImGui::MenuItem("A bass line (its bass notes)")) timeline.fillFromHarmony(scope(timeline), track.id, from, to, true);
                ImGui::TextDisabled("A clip over the whole progression, following it:\nchange a chord and its notes move.");
                ImGui::EndMenu();
            }
            // The timeline's harmony over this track's piano rolls (each
            // lane's Harmony setting, set for all of them at once).
            {
                bool hasRoll = false;
                int current = -1;
                for(const auto& clip : track.clips)
                    for(const auto& lane : clip.lanes)
                        if(lane.type == ofxOceanodeTimelineLaneType::PianoRoll) {
                            current = !hasRoll ? lane.pianoHarmony : (current == lane.pianoHarmony ? current : -1);
                            hasRoll = true;
                        }
                if(hasRoll && ImGui::BeginMenu("Follow harmony")) {
                    static const char* modes[4] = {"Off", "Show (chord names, shaded rows)", "Snap (notes land on the scale)",
                                                   "Follow (notes move with the chords)"};
                    for(int m = 0; m < 4; ++m)
                        if(ImGui::MenuItem(modes[m], nullptr, current == m))
                            if(auto* edited = timeline.getTrack(scope(timeline), track.id)) {
                                timeline.beginTimelineEdit(scope(timeline));
                                for(auto& clip : edited->clips)
                                    for(auto& lane : clip.lanes)
                                        if(lane.type == ofxOceanodeTimelineLaneType::PianoRoll) {
                                            if(m == 3 && lane.pianoHarmony != 3) for(auto& note : lane.pianoNotes) note.harmonyRelative = false;
                                            lane.pianoHarmony = m;
                                        }
                                // A harmony to follow: the track shows.
                                if(m > 0 && !scope(timeline).harmony.shown) {
                                    scope(timeline).harmony.shown = true;
                                    if(scope(timeline).harmony.keys.empty()) scope(timeline).harmony.keys.push_back({0.0, 0, 0});
                                }
                            }
                    ImGui::EndMenu();
                }
                if(hasRoll && ImGui::IsItemHovered())
                    ImGui::SetTooltip("The Harmony track over this track's piano rolls (all its clips): Show names the chords and\n"
                                      "shades the rows; Snap also lands drawn and moved notes on the scale (Shift: chord tones).\n"
                                      "Each clip's roll has the same setting under Harmony in its properties.");
            }
            contextMenuSection("Arrange");
            drawTrackArrangeMenu(timeline, track);
            // (A timeline has one Marker Track: it has no copy.)
            if(!track.isMarkerTrack && ImGui::MenuItem("Duplicate track")) {
                duplicateTrackId = track.id;
                ImGui::CloseCurrentPopup();
            }
            if(track.isChannelTrack() && ImGui::IsItemHovered())
                ImGui::SetTooltip("A new track with a copy of its graph (synth, effects, macro controls) on a strip of its own.");
            if(!track.isMorphTrack) {
                const bool several = selectedTracks.size() > 1 && selectedTracks.count(track.id) > 0;
                const std::string copyLabel = several ? "Copy " + ofToString(selectedTracks.size()) + " tracks" : "Copy track";
                if(ImGui::MenuItem(copyLabel.c_str(), "Cmd+C")) copyTracksAt(timeline, track.id);
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("Copies the track with its targets and clips, to paste into this or any other timeline.");
            }
            if(const auto label = pasteLabel(timeline, false, false); !label.empty()) {
                if(ImGui::MenuItem((label + " after this").c_str())) {
                    trackPaste = {true, false, track.id, 0.0};
                    ImGui::CloseCurrentPopup();
                }
            }
            if(ImGui::MenuItem(track.isChannelTrack() ? "Remove track and its nodes" : "Remove track")) {
                trackDeletionId = track.id;
                trackDeletionKeepsNodes = false;
                requestTrackDeletion = true;
                ImGui::CloseCurrentPopup();
            }
            if(track.isChannelTrack() && ImGui::IsItemHovered())
                ImGui::SetTooltip("Its graph and its mixer strip go too (one undo brings them all back).");
            if(track.isChannelTrack()) {
                if(ImGui::MenuItem("Remove track, keep its nodes")) {
                    trackDeletionId = track.id;
                    trackDeletionKeepsNodes = true;
                    requestTrackDeletion = true;
                    ImGui::CloseCurrentPopup();
                }
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("Only the track goes: its synth, effects and mixer strip stay in the patch as they are.");
            }
            ImGui::EndPopup();
        }

        auto drawGrid = [&](const ImVec2& min, const ImVec2& max) {
            // A row out of the window draws nothing (its clip rect is empty or elsewhere).
            const ImVec2 gridClipMin = dl->GetClipRectMin(), gridClipMax = dl->GetClipRectMax();
            if(gridClipMax.x <= gridClipMin.x || gridClipMax.y <= gridClipMin.y ||
               max.y + 2.0f < gridClipMin.y || min.y - 2.0f > gridClipMax.y) return;
            double loopStartBeat = 0.0, loopEndBeat = 0.0;
            if(shownLoop(timeline, loopStartBeat, loopEndBeat)) {
                const float loopX1 = min.x + beatOffset(loopStartBeat);
                const float loopX2 = min.x + beatOffset(loopEndBeat);
                dl->AddRectFilled(ImVec2(std::max(min.x, loopX1), min.y), ImVec2(std::min(max.x, loopX2), max.y), IM_COL32(95, 105, 220, 22));
                dl->AddLine(ImVec2(loopX1, min.y), ImVec2(loopX1, max.y), IM_COL32(130, 145, 235, 95));
                dl->AddLine(ImVec2(loopX2, min.y), ImVec2(loopX2, max.y), IM_COL32(130, 145, 235, 95));
            }
            const double grid = displayGridBeats();
            // The lines are the same for every row of the frame (the rows share
            // their left and right edges): worked out for the first, then drawn.
            const double beatsPerBar = timeline.beatsPerBarOf(scope(timeline));
            auto set = std::find_if(gridLineSets.begin(), gridLineSets.end(), [&](const GridLineSet& each) {
                return each.minX == min.x && each.maxX == max.x && each.grid == grid && each.beatsPerBar == beatsPerBar;
            });
            if(set == gridLineSets.end()) {
                if(gridLineSets.size() >= 8) gridLineSets.clear();
                gridLineSets.push_back({min.x, max.x, grid, beatsPerBar, {}});
                set = std::prev(gridLineSets.end());
                auto& gridLines = set->lines;
                // Only the lines that are on screen.
                const double visibleFrom = beatAtOffset(std::max(0.0f, zoneLeft - min.x));
                const double visibleTo = std::min(endBeat, beatAtOffset(std::max(0.0f, max.x - min.x)) + grid);
                const int firstLine = std::max(0, static_cast<int>(std::floor(visibleFrom / grid)));
                const int lines = static_cast<int>(std::ceil(visibleTo / grid));
                // Lines packed close together (a wide zoom) fade, down to a
                // quarter of their opacity, so they do not fill the rows; each
                // kind (bar, beat, grid) by its own spacing on screen.
                constexpr float kFullSpacing = 32.0f, kFaintSpacing = 12.0f, kFaintOpacity = 0.25f;
                auto fadedBySpacing = [&](ImU32 color, double everyBeats) {
                    const float spacing = beatOffset(visibleFrom + everyBeats) - beatOffset(visibleFrom);
                    const float opacity = ofClamp(kFaintOpacity + (1.0f - kFaintOpacity) * (spacing - kFaintSpacing) / (kFullSpacing - kFaintSpacing),
                                                  kFaintOpacity, 1.0f);
                    const ImU32 alpha = static_cast<ImU32>(std::round((color >> IM_COL32_A_SHIFT & 0xFF) * opacity));
                    return (color & ~IM_COL32_A_MASK) | (alpha << IM_COL32_A_SHIFT);
                };
                const ImU32 barLine = fadedBySpacing(kBar, beatsPerBar);
                const ImU32 beatLine = fadedBySpacing(IM_COL32(74, 74, 74, 145), std::max(grid, 1.0));
                const ImU32 gridLine = fadedBySpacing(kGrid, grid);
                float offset = beatOffset(firstLine * grid);
                for(int i = firstLine; i <= lines; ++i) {
                    const double beat = i * grid;
                    const float next = beatOffset(beat + grid);
                    const bool isBar = std::fmod(beat, beatsPerBar) < 0.001;
                    const bool quarter = std::fmod(beat, 1.0) < 0.001;
                    if(isBar || quarter || next - offset >= 4.0f)
                        gridLines.push_back({offset, isBar ? barLine : quarter ? beatLine : gridLine, isBar ? 1.5f : 1.0f});
                    offset = beatOffset((i + 1) * grid);
                }
            }
            for(const auto& line : set->lines) {
                const float x = min.x + line.offset;
                dl->AddLine(ImVec2(x, min.y), ImVec2(x, max.y), line.color, line.thickness);
            }
        };

        const bool transportPlaying = container->getTransportState().isPlaying;
        auto drawClipChanceKnob = [&](const ofxOceanodeTimelineClip& clip, const ImVec2& center, float radius) {
            drawChanceKnob(dl, clip.chance, chanceDragScope.sequence == nullptr && chanceDragClipId == clip.id &&
                           chanceDragTrackId == track.id, center, radius);
        };

        // A clip's content colour: its fill colour, lifted like the fill when selected.
        auto clipInk = [&](const ofxOceanodeTimelineClip& clip, int alpha) {
            const float lift = selectedClips.count({track.id, clip.id}) > 0 ? 0.45f : 0.0f;
            auto lit = [&](unsigned char c) { return static_cast<int>(c + (255 - c) * lift); };
            return IM_COL32(lit(track.color.r), lit(track.color.g), lit(track.color.b), alpha);
        };
        // A wave clip's plot area (under its title band; the whole clip in a
        // row too low to have one) and the fades it plays with. A fade of
        // the clip's own has a handle at the top of the plot area where it
        // ends, and one on its curve where it bends; a crossfade has neither.
        struct WaveFadeLayout {
            float top = 0.0f, bottom = 0.0f, x1 = 0.0f, x2 = 0.0f, inX = 0.0f, outX = 0.0f;
            bool handles = false;
            ofxOceanodeTimelineWaveform::Fades fades;
            float inHandle() const { return std::max(x1 + 4.0f, std::min(x2 - 4.0f, inX)); }
            float outHandle() const { return std::max(x1 + 4.0f, std::min(x2 - 4.0f, outX)); }
            // How loud a fade is (0..1) at a position through it (0 its silent end).
            float shape(bool out, float position) const {
                if(out ? fades.crossOut : fades.crossIn)
                    return ofxOceanodeTimelineWaveform::crossfadeShape(out ? fades.outCurve : fades.inCurve, position);
                const auto& tension = out ? fades.outTension : fades.inTension;
                return ofxOceanodeTimelineCurve::sigmoidFlex(position, tension.inflection, tension.steepness);
            }
            // A point of a fade's curve on screen.
            ImVec2 curvePoint(bool out, float position) const {
                const float x = out ? x2 - (x2 - outX) * position : x1 + (inX - x1) * position;
                return ImVec2(x, bottom - shape(out, position) * (bottom - top));
            }
            bool bendHandle(bool out) const {
                return handles && !(out ? fades.crossOut : fades.crossIn) && (out ? x2 - outX : inX - x1) >= 24.0f;
            }
            ImVec2 bendPoint(bool out) const {
                return curvePoint(out, ofClamp((out ? fades.outTension : fades.inTension).inflection, 0.01f, 0.99f));
            }
            // The handle at a point: 1 fade in, 2 fade out (their lengths),
            // 3 and 4 their bends, 0 none.
            int handleAt(const ImVec2& point) const {
                if(!handles) return 0;
                if(point.y >= top - 1.0f && point.y <= top + 9.0f) {
                    const float in = fades.crossIn ? 1e9f : std::abs(point.x - inHandle());
                    const float out = fades.crossOut ? 1e9f : std::abs(point.x - outHandle());
                    if(std::min(in, out) <= 6.0f) return in < out || (in == out && point.x <= inHandle()) ? 1 : 2;
                }
                for(int side = 0; side < 2; ++side) {
                    if(!bendHandle(side == 1)) continue;
                    const ImVec2 at = bendPoint(side == 1);
                    if(std::abs(point.x - at.x) <= 7.0f && std::abs(point.y - at.y) <= 7.0f) return 3 + side;
                }
                return 0;
            }
        };
        auto waveFadeLayout = [&](const ofxOceanodeTimelineClip& clip, const ImVec2& min, const ImVec2& max) {
            WaveFadeLayout layout;
            layout.bottom = max.y - 3.0f;
            const float titleBottom = std::min(layout.bottom, min.y + 9.0f + ImGui::GetTextLineHeight());
            layout.top = layout.bottom - titleBottom >= 12.0f ? titleBottom + 1.0f : min.y + 4.0f;
            layout.fades = ofxOceanodeTimelineWaveform::resolveFades(track, clip);
            layout.x1 = min.x + beatOffset(clip.startBeat);
            layout.x2 = min.x + beatOffset(clip.startBeat + clip.durationBeats);
            layout.inX = min.x + beatOffset(clip.startBeat + layout.fades.in);
            layout.outX = min.x + beatOffset(clip.startBeat + clip.durationBeats - layout.fades.out);
            layout.handles = layout.x2 - layout.x1 >= 28.0f && layout.bottom - layout.top >= 16.0f;
            return layout;
        };
        auto drawClip = [&](const ofxOceanodeTimelineClip& clip, const ofxOceanodeTimelineLane* lane,
                            const ImVec2& min, const ImVec2& max, bool drawChrome = true,
                            bool drawContent = true) {
            const float x1 = min.x + beatOffset(clip.startBeat);
            const float x2 = min.x + beatOffset(clip.startBeat + clip.durationBeats);
            const float left = std::max(min.x, x1), right = std::min(max.x, x2);
            // A Macro Morphing Track's clip that overlaps the one before it:
            // its texts start after the crossfade, clear of its box.
            float textLeft = left;
            if(track.isMorphTrack) {
                ofxOceanodeTimelineMorphOverlap into;
                if(morphOverlapInto(track, clip.id, into)) textLeft = std::max(left, min.x + beatOffset(into.toBeat));
            }
            if(right <= left) return;
            // Scrolled out of the lanes' clip rect (past their left, or its row
            // out of the window): all it draws is clipped (the group outline
            // reaches 3 px out). Its hit rect is still kept; a morph clip's
            // warning tooltip still runs.
            const ImVec2 clipMin = dl->GetClipRectMin(), clipMax = dl->GetClipRectMax();
            const bool clippedAway = clipMax.x <= clipMin.x || clipMax.y <= clipMin.y ||
                right + 4.0f < clipMin.x || left - 4.0f > clipMax.x || max.y + 4.0f < clipMin.y || min.y - 4.0f > clipMax.y;
            if(clippedAway && !track.isMorphTrack) {
                if(drawChrome) clipScreenRects.push_back({track.id, clip.id, left + 1.0f, min.y + 3.0f, right - 1.0f, max.y - 3.0f});
                return;
            }
            if(drawChrome) {
                clipScreenRects.push_back({track.id, clip.id, left + 1.0f, min.y + 3.0f, right - 1.0f, max.y - 3.0f});
                // Square, no outline; a selected clip is shown by a brighter fill.
                const bool clipSelected = selectedClips.count({track.id, clip.id}) > 0;
                auto lift = [&](unsigned char c) { return static_cast<int>(c + (255 - c) * (clipSelected ? 0.45f : 0.0f)); };
                // A clip that does not play in this pass (its chance, its phrase's, another track holding it back)
                // reads as half muted: stopped too, since Play keeps the pass.
                const bool rolledOut = !timeline.clipPlaysInPass(scope(timeline), track, clip);
                const ImU32 fill = IM_COL32(lift(track.color.r), lift(track.color.g), lift(track.color.b),
                                            clip.muted ? 45 : rolledOut ? 70 : (clipSelected ? 176 : (lane == nullptr ? 56 : 139)));
                dl->AddRectFilled(ImVec2(left + 1, min.y + 3), ImVec2(right - 1, max.y - 3), fill);
                // The plot area below the title band is half as bright; its
                // content is drawn in the clip's colour (clipInk).
                const float titleBottom = std::min(max.y - 3.0f, min.y + 9.0f + ImGui::GetTextLineHeight());
                dl->AddRectFilled(ImVec2(left + 1, titleBottom), ImVec2(right - 1, max.y - 3), IM_COL32(0, 0, 0, 128));
                // A clip playing its content at another rate than 1x gets a
                // soft hatching behind its content, anchored to the clip's start.
                if(std::abs(ofxOceanodeTimelineClipTime::effectiveStretch(clip) - 1.0) > 1e-4 && max.y - 3.0f > titleBottom) {
                    constexpr float kHatchSpacing = 7.0f;
                    const float top = titleBottom, bottom = max.y - 3.0f, height = bottom - top;
                    dl->PushClipRect(ImVec2(left + 1, top), ImVec2(right - 1, bottom), true);
                    const float first = x1 + std::floor((left - height - x1) / kHatchSpacing) * kHatchSpacing;
                    for(float x = first; x < right; x += kHatchSpacing)
                        dl->AddLine(ImVec2(x, bottom), ImVec2(x + height, top), IM_COL32(255, 255, 255, 18), 1.0f);
                    dl->PopClipRect();
                }
                // A clip's persistent group and its (separate, ephemeral)
                // Shift+click selection are drawn as extra outlines on top
                // of the normal fill/border above, so a grouped clip that's
                // also currently selected shows both at once.
                ImVec2 knobCenter;
                float knobRadius = 0.0f;
                // (A Macro Morphing Track's clips always play: no chance knob.)
                const bool knob = !track.isMorphTrack && chanceKnob(left, right, min.y, max.y, knobCenter, knobRadius);
                // Right-hand chrome (group marker, then the knob) ends here.
                ImVec2 gainCenter;
                float gainRadius = 0.0f;
                const bool gainKnob = track.isWaveTrack && waveGainKnob(left, right, min.y, max.y, gainCenter, gainRadius);
                const float chromeLeft = gainKnob ? gainCenter.x - gainRadius - 3.0f
                    : knob ? knobCenter.x - knobRadius - 3.0f : right - 3.0f;
                const auto* clipGroup = timeline.getGroupForClip(scope(timeline), track.id, clip.id);
                if(const auto* group = clipGroup) {
                    // Colour by a hash of the group id so every member of
                    // the same group reads as one thing across every track
                    // it touches, while a second group visible at the same
                    // time gets a visibly different colour instead of
                    // reusing one fixed colour for "grouped".
                    const size_t hash = std::hash<std::string>{}(group->id);
                    const ImU32 groupColor = IM_COL32(180 + (hash % 60), 150 + ((hash >> 8) % 90), 255 - ((hash >> 16) % 110), 235);
                    dl->AddRect(ImVec2(left - 1, min.y + 1), ImVec2(right + 1, max.y - 1), groupColor, 0.0f, 0, 2.5f);
                    dl->AddText(ImVec2(chromeLeft - 10.0f, min.y + 3), groupColor, "G");
                }
                // A wave clip's knob goes on top of its waveform, drawn with the content.
                if(knob && !track.isWaveTrack) drawClipChanceKnob(clip, knobCenter, knobRadius);
                const float labelLeft = textLeft + 6.0f;
                const float labelRight = chromeLeft - (clipGroup ? 14.0f : 0.0f);
                if(labelRight - labelLeft > 39) {
                    std::string label = clip.name + (clip.muted ? " [Muted]" : "");
                    if(clip.chance < 1.0f && !track.isMorphTrack)
                        label += " " + ofToString(static_cast<int>(std::round(clip.chance * 100.0f))) + "%";
                    if(track.isMorphTrack) {
                        // The source it plays, by name. A clip given a name of
                        // its own (not its source's id, as the first ones were
                        // named) shows that, then the source.
                        const std::string source = timeline.morphSourceName(scope(timeline), clip.morphSource);
                        const bool named = !clip.name.empty() && clip.name != clip.morphSource && clip.name != source;
                        label = (named ? clip.name : source) + (clip.muted ? " [Muted]" : "");
                        if(source.empty()) label += named ? " [source missing]" : "[source missing]";
                        else if(named) label += " [" + source + "]";
                        // Its source's timelines, or its patch, were changed here and not saved to its folder.
                        if(timeline.morphSourceDirty(scope(timeline), clip.morphSource) ||
                           timeline.morphSourcePatchDirty(scope(timeline), clip.morphSource)) label += " *";
                    } else {
                        // A timeline clip playing one pattern says which (P1...).
                        const std::string kind = clip.placedPattern >= 0 ? "P" + ofToString(clip.placedPattern + 1) : "timeline";
                        label += track.isMacroTrack() ? " [" + kind + (clip.reversed ? ", reversed]" : "]")
                                                      : " [" + ofxOceanodeTimelinePresentation::clipSummary(clip, track.isWaveTrack) + "]";
                    }
                    dl->PushClipRect(ImVec2(textLeft + 4.0f, min.y + 3.0f), ImVec2(labelRight, max.y - 3.0f), true);
                    // Dark on a light band (a selected clip of a vivid track), light on a dark one.
                    dl->AddText(ImVec2(labelLeft, min.y + 6),
                                readableTextColor(blendOver(fill, mutedTrackColor(track.color, 0.17f))), label.c_str());
                    dl->PopClipRect();
                }
            }
            if(!drawContent) return;
            // A row too short for anything under the title band (see
            // labelOnlyTrackHeight) shows the clip's title only.
            if(!targetsView && singleRowTrack && !track.isWaveTrack &&
               max.y - 3.0f - (min.y + 9.0f + ImGui::GetTextLineHeight()) < 4.0f) return;
            if(track.isMorphTrack) {
                // No lanes (its source is named in the title band). Under it:
                // what its source or the last transition into it has to say,
                // as the MacroMixer's Details do, red or orange; nothing when
                // all is well. (The overlaps are drawn over the clips, after them.)
                const float lineHeight = ImGui::GetTextLineHeight();
                const float top = std::min(max.y - 3.0f, min.y + 9.0f + lineHeight);
                if(max.y - 3.0f - top < lineHeight) return;
                const auto warnings = timeline.morphClipWarnings(scope(timeline), clip);
                if(warnings.empty()) return;
                const ImU32 red = IM_COL32(255, 97, 82, clip.muted ? 130 : 255), orange = IM_COL32(255, 158, 56, clip.muted ? 130 : 255);
                dl->PushClipRect(ImVec2(textLeft + 4.0f, top), ImVec2(right - 2.0f, max.y - 3.0f), true);
                float y = top + 2.0f;
                size_t shown = 0;
                for(; shown < warnings.size() && y + lineHeight <= max.y - 3.0f; ++shown, y += lineHeight)
                    dl->AddText(ImVec2(textLeft + 6.0f, y), warnings[shown].severe ? red : orange, warnings[shown].text.c_str());
                dl->PopClipRect();
                // All of them, whole, under the mouse.
                if(clipDragMode == ClipDragMode::None && !ImGui::IsAnyItemActive() &&
                   hoverRect(ImVec2(textLeft, top), ImVec2(right, max.y - 3.0f))) {
                    std::string all;
                    for(const auto& warning : warnings) all += (all.empty() ? "" : "\n") + warning.text;
                    ImGui::SetTooltip("%s", all.c_str());
                }
                return;
            }
            // Repeats that are off screen are not drawn (a short repeating
            // source on a long clip can have thousands of them).
            int firstVisibleCycle = 0;
            int lastVisibleCycle = std::numeric_limits<int>::max();
            if(clip.repeatContent) {
                const double cycleLength = std::max(1e-6, cycleDuration(clip));
                const double visibleFrom = beatAtOffset(left - min.x) - clip.startBeat;
                const double visibleTo = beatAtOffset(right - min.x) - clip.startBeat;
                firstVisibleCycle = std::max(0, static_cast<int>(std::floor(visibleFrom / cycleLength)));
                lastVisibleCycle = static_cast<int>(std::min(1e9, std::ceil(visibleTo / cycleLength)));
            }
            if(track.isGlobalTrack) {
                // Its keyframes: a line and a diamond each, where they play.
                const float top = std::min(max.y - 3.0f, min.y + 9.0f + ImGui::GetTextLineHeight());
                const float bottom = max.y - 3.0f;
                const float midY = (top + bottom) * 0.5f;
                if(clip.globalKeyframes.empty()) {
                    if(bottom - top >= ImGui::GetTextLineHeight()) {
                        dl->PushClipRect(ImVec2(left + 4.0f, top), ImVec2(right - 2.0f, bottom), true);
                        dl->AddText(ImVec2(left + 6.0f, midY - ImGui::GetTextLineHeight() * 0.5f), IM_COL32(255, 255, 255, 120),
                                    "No keyframes yet: + Key stores the patch at the playhead");
                        dl->PopClipRect();
                    }
                    return;
                }
                const bool editingHere = globalKeyEditScope.sequence == nullptr && globalKeyEditTrackId == track.id &&
                    globalKeyEditClipId == clip.id;
                drawGlobalKeys(clip, {}, min.x, left, right, min.y + 3.0f, top, bottom, clipInk(clip, 255),
                               firstVisibleCycle, lastVisibleCycle, editingHere ? globalKeyDragIndex : -1,
                               editingHere ? globalEaseDragIndex : -1, false,
                               globalKeySelectionIn(nullptr, track.id, clip.id));
                return;
            }
            if(track.isMacroTrack()) {
                // What the macro's timeline holds, one row per track, drawn
                // as this clip plays it (repeats, tempo ratio, offset,
                // reversed): each of its clips placed in main-timeline beats
                // and previewed like any clip.
                // The timeline it places and (a macro placed as a whole) the
                // timelines of that macro its clips carry: a row per track.
                const auto carried = timeline.carriedTimelines(scope(timeline), track);
                if(carried.empty()) {
                    dl->AddText(ImVec2(left + 6.0f, max.y - 18.0f), IM_COL32(255, 165, 60, 255), "[macro missing]");
                    return;
                }
                size_t rowCount = 0;
                for(const auto* inner : carried) for(const auto& innerTrack : inner->tracks) if(!innerTrack.isFolder) ++rowCount;
                const float top = min.y + 20.0f, height = std::max(4.0f, max.y - 5.0f - top);
                const float rowHeight = rowCount == 0 ? 0.0f : std::max(1.0f, height / rowCount);
                const double content = sourceDuration(clip);
                size_t r = 0;
                for(auto* inner : carried) {
                    // A reversed clip plays each timeline mirrored, read from
                    // the end of this clip's content.
                    // (The pattern it plays, of the timeline it places: the first.)
                    const int pattern = inner == carried.front() ? clip.placedPattern : -1;
                    ofxOceanodeTimelineSequence* shown = &patternTimeline(timeline, *inner, pattern, clip.reversed);
                    double mirrorShift = 0.0;
                    if(clip.reversed) mirrorShift = timeline.macroTimelineLength(*inner, pattern) - content;
                    const auto placements = macroClipPlacements(clip, mirrorShift, beatAtOffset(left - min.x), beatAtOffset(right - min.x));
                    for(const auto& innerTrack : shown->tracks) {
                        if(innerTrack.isFolder) continue;
                        const float y1 = top + r * rowHeight, y2 = y1 + std::max(1.0f, rowHeight - 1.0f);
                        ++r;
                        for(const auto& placement : placements) {
                            const float segmentLeft = std::max(left + 1.0f, min.x + beatOffset(placement.from));
                            const float segmentRight = std::min(right - 1.0f, min.x + beatOffset(placement.to));
                            if(segmentRight <= segmentLeft) continue;
                            for(const auto& innerClip : innerTrack.clips)
                                drawPlacedClip(*shown, innerTrack, innerClip, placement.map, min.x, segmentLeft, segmentRight,
                                               y1, y2, false, false);
                        }
                    }
                }
                return;
            }
            if(track.isWaveTrack) {
                const auto layout = waveFadeLayout(clip, min, max);
                const float top = layout.top, bottom = layout.bottom;
                dl->PushClipRect(ImVec2(left + 1.0f, min.y + 3.0f), ImVec2(right - 1.0f, bottom), true);
                // As loud as its fades leave it, and through the track's
                // volume too when the track asks for that.
                const std::function<float(double)> played = [&](double position) {
                    const double local = position * clip.durationBeats;
                    return ofxOceanodeTimelineWaveform::fadeGain(layout.fades, clip, local) *
                        (track.waveVolumeShapesWaveform ? timeline.evaluateWaveTrackVolume(track, clip.startBeat + local) : 1.0f);
                };
                drawWaveClipWaveform(dl, clip, transportState.bpm, x1, x2, left + 1.0f, right - 1.0f,
                                     top, bottom - 1.0f, clipInk(clip, clip.muted ? 90 : 235), &played);
                const int dim = clip.muted ? 2 : 1;
                // The track's volume curve over the clip: the top of the plot
                // area is unity, or the curve's highest point when above it.
                if(track.waveVolumeAutomationEnabled && !track.waveVolumePoints.empty() && right - left > 4.0f) {
                    float ceiling = 1.0f;
                    for(const auto& point : track.waveVolumePoints) ceiling = std::max(ceiling, point.value);
                    auto volumeY = [&](float value) { return bottom - 1.0f - ofClamp(value / ceiling, 0.0f, 1.0f) * (bottom - top - 2.0f); };
                    const ImU32 curveColor = IM_COL32(255, 220, 90, 220 / dim);
                    static std::vector<ImVec2> curve;
                    curve.clear();
                    const float from = std::max(left, dl->GetClipRectMin().x), to = std::min(right, dl->GetClipRectMax().x);
                    for(float x = from; x < to + 2.0f; x += 2.0f) {
                        const float px = std::min(x, to);
                        curve.push_back(ImVec2(px, volumeY(timeline.evaluateWaveTrackVolume(track, beatAtOffset(px - min.x)))));
                    }
                    if(curve.size() > 1) dl->AddPolyline(curve.data(), static_cast<int>(curve.size()), curveColor, ImDrawFlags_None, 1.5f);
                    for(const auto& point : track.waveVolumePoints) {
                        const float px = min.x + beatOffset(point.beat);
                        if(px >= from && px <= to) dl->AddCircleFilled(ImVec2(px, volumeY(point.value)), 2.5f, curveColor);
                    }
                }
                // The track's filter curves over the clip, while the filter
                // is on: cutoff (20 Hz at the bottom, 20 kHz at the top) and
                // resonance.
                if(track.waveFilterType != 0 && right - left > 4.0f) {
                    const float from = std::max(left, dl->GetClipRectMin().x), to = std::min(right, dl->GetClipRectMax().x);
                    auto filterY = [&](float value) { return bottom - 1.0f - ofClamp(value, 0.0f, 1.0f) * (bottom - top - 2.0f); };
                    auto drawFilterCurve = [&](bool cutoffCurve, ImU32 curveColor) {
                        const auto& points = cutoffCurve ? track.waveFilterCutoffPoints : track.waveFilterResonancePoints;
                        static std::vector<ImVec2> curve;
                        curve.clear();
                        for(float x = from; x < to + 2.0f; x += 2.0f) {
                            const float px = std::min(x, to);
                            const double beat = beatAtOffset(px - min.x);
                            curve.push_back(ImVec2(px, filterY(cutoffCurve ? ofxOceanodeTimelineWaveFilter::cutoffAt(track, beat)
                                                                           : ofxOceanodeTimelineWaveFilter::resonanceAt(track, beat))));
                        }
                        if(curve.size() > 1) dl->AddPolyline(curve.data(), static_cast<int>(curve.size()), curveColor, ImDrawFlags_None, 1.5f);
                        for(const auto& point : points) {
                            const float px = min.x + beatOffset(point.beat);
                            if(px >= from && px <= to) dl->AddCircleFilled(ImVec2(px, filterY(point.value)), 2.5f, curveColor);
                        }
                    };
                    if(track.waveFilterCutoffAutomation && !track.waveFilterCutoffPoints.empty())
                        drawFilterCurve(true, IM_COL32(110, 215, 255, 220 / dim));
                    if(track.waveFilterResonanceAutomation && !track.waveFilterResonancePoints.empty())
                        drawFilterCurve(false, IM_COL32(255, 150, 200, 220 / dim));
                }
                // Its fades: what they silence darkened and the curve as a line
                // (a crossfade's in its own colour), then the handles of its
                // own fades (brighter under the mouse).
                const bool dragging = fadeDragClipId == clip.id && fadeDragTrackId == track.id;
                const int hovered = dragging ? (fadeTensionDrag ? 3 : 1) + (fadeDragOut ? 1 : 0)
                    : fadeDragClipId.empty() && clipDragMode == ClipDragMode::None && hoverRect(min, max)
                        ? layout.handleAt(ImGui::GetIO().MousePos) : 0;
                for(int side = 0; side < 2; ++side) {
                    const bool out = side == 1;
                    const float width = out ? layout.x2 - layout.outX : layout.inX - layout.x1;
                    if(width <= 0.5f) continue;
                    const int steps = static_cast<int>(ofClamp(width / 3.0f, 2.0f, 48.0f));
                    static std::vector<ImVec2> ramp;
                    ramp.clear();
                    for(int i = 0; i <= steps; ++i) ramp.push_back(layout.curvePoint(out, static_cast<float>(i) / steps));
                    // One strip between the top and the curve (separate quads show their seams).
                    {
                        const ImVec2 uv = dl->_Data->TexUvWhitePixel;
                        const ImU32 shade = IM_COL32(0, 0, 0, 120);
                        dl->PrimReserve(steps * 6, (steps + 1) * 2);
                        const unsigned int base = dl->_VtxCurrentIdx;
                        for(int i = 0; i <= steps; ++i) {
                            dl->PrimWriteVtx(ImVec2(ramp[i].x, top), uv, shade);
                            dl->PrimWriteVtx(ramp[i], uv, shade);
                        }
                        for(int i = 0; i < steps; ++i) {
                            const unsigned int a = base + static_cast<unsigned int>(i) * 2;
                            for(unsigned int index : {a, a + 1, a + 3, a, a + 3, a + 2}) dl->PrimWriteIdx(static_cast<ImDrawIdx>(index));
                        }
                    }
                    const bool cross = out ? layout.fades.crossOut : layout.fades.crossIn;
                    dl->AddPolyline(ramp.data(), static_cast<int>(ramp.size()),
                                    cross ? IM_COL32(255, 150, 200, 230 / dim) : IM_COL32(255, 255, 255, 210 / dim), ImDrawFlags_None, 1.5f);
                    if(layout.bendHandle(out)) {
                        const bool lit = hovered == 3 + side;
                        dl->AddCircleFilled(layout.bendPoint(out), 3.5f, IM_COL32(255, 255, 255, lit ? 255 : 150 / dim));
                        dl->AddCircle(layout.bendPoint(out), 3.5f, IM_COL32(0, 0, 0, lit ? 220 : 110));
                    }
                }
                if(layout.handles) {
                    for(int side = 1; side <= 2; ++side) {
                        if(side == 1 ? layout.fades.crossIn : layout.fades.crossOut) continue;
                        const float x = side == 1 ? layout.inHandle() : layout.outHandle();
                        const ImVec2 a(x - 3.5f, top + 1.0f), b(x + 3.5f, top + 8.0f);
                        dl->AddRectFilled(a, b, IM_COL32(255, 255, 255, hovered == side ? 255 : 120 / dim));
                        dl->AddRect(a, b, IM_COL32(0, 0, 0, hovered == side ? 220 : 110));
                    }
                }
                dl->PopClipRect();
                ImVec2 knobCenter;
                float knobRadius = 0.0f;
                if(chanceKnob(left, right, min.y, max.y, knobCenter, knobRadius)) drawClipChanceKnob(clip, knobCenter, knobRadius);
                if(waveGainKnob(left, right, min.y, max.y, knobCenter, knobRadius))
                    drawWaveGainKnob(dl, clip.waveGain, gainDragClipId == clip.id && gainDragTrackId == track.id, knobCenter, knobRadius);
                return;
            }
            const auto previewView = editorView(timeline, transportState.bpm, endBeat);
            // A rotated clip previews its content as it plays, so what spans
            // the wrap draws in one piece.
            ofxOceanodeTimelineClip played;
            const ofxOceanodeTimelineClip* shownClip = &clip;
            const ofxOceanodeTimelineLane* shownLane = lane;
            // An LFO lane follows the offset itself (baking it would restart
            // its phase wrongly after the content wraps).
            if(ofxOceanodeTimelineClipTime::contentOffset(clip) > 0.0 &&
               !(lane != nullptr && ofxOceanodeTimelineIsLfoLane(lane->type))) {
                played = timeline.clipAsPlayed(clip);
                shownClip = &played;
                if(lane != nullptr)
                    for(const auto& candidate : played.lanes) if(candidate.id == lane->id) shownLane = &candidate;
            }
            const ofxOceanodeTimelineClipPreview preview{timeline, *container, scope(timeline), track, *shownClip, shownLane,
                previewView, min, max, left, right, firstVisibleCycle, lastVisibleCycle, clipInk(clip, 255)};
            if(shownLane != nullptr) laneEditors.forType(shownLane->type).drawPreview(preview);

        };

        bool clipInteractionClaimedThisFrame = false;
        auto handleClip = [&](const ofxOceanodeTimelineClip& clip, const ofxOceanodeTimelineLane* lane,
                              const ImVec2& min, const ImVec2& max) {
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            // Never let a click that lands on the pinned label/properties
            // column be mistaken for a click on scrolled-away clip content
            // that happens to fall at the same screen x.
            if(mouse.x < zoneLeft) return;
            const float x1 = min.x + beatOffset(clip.startBeat);
            const float x2 = min.x + beatOffset(clip.startBeat + clip.durationBeats);
            if(!hoverRect(min, max) || mouse.x < x1 || mouse.x > x2) return;
            if(ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right))
                selectedTracks.clear();
            const std::string menuId = "##clipMenu" + track.id + "_" + clip.id;
            const std::pair<std::string, std::string> memberKey(track.id, clip.id);
            // A Global Track keyframe under the mouse: drag to move it,
            // double-click to go there; a right-click opens the clip menu on it.
            int globalKeyHit = -1;
            if(track.isGlobalTrack && (globalKeyDragIndex >= 0 || globalEaseDragIndex >= 0)) return;
            if(track.isGlobalTrack && clipDragMode == ClipDragMode::None) {
                const float top = std::min(max.y - 3.0f, min.y + 9.0f + ImGui::GetTextLineHeight());
                const auto keys = hitGlobalKeys(clip, {}, min.x, x1, x2, top, max.y - 3.0f);
                globalKeyHit = keys.key;
                const auto gesture = handleGlobalKeys(nullptr, track.id, clip, keys, min.x, !clipInteractionClaimedThisFrame);
                if(gesture == GlobalKeyGesture::Clicked) {
                    clipInteractionClaimedThisFrame = true;
                    anyClipInteractionClaimedThisFrame = true;
                    selectedClips = {memberKey};
                    return;
                }
                if(gesture == GlobalKeyGesture::Hovered && !ImGui::IsMouseClicked(ImGuiMouseButton_Right)) return;
            }
            {
                ImVec2 knobCenter;
                float knobRadius = 0.0f;
                const float left = std::max(min.x, x1), right = std::min(max.x, x2);
                const bool knob = !track.isMorphTrack && clipDragMode == ClipDragMode::None && chanceDragClipId.empty() &&
                    chanceKnob(left, right, min.y, max.y, knobCenter, knobRadius);
                const float dx = mouse.x - knobCenter.x, dy = mouse.y - knobCenter.y;
                if(knob && dx * dx + dy * dy <= (knobRadius + 2.0f) * (knobRadius + 2.0f)) {
                    ImGui::SetTooltip("Clip chance: %d%%\nProbability that the whole clip plays, rolled again each time it starts.\nDrag up/down to set (Shift: fine). Double-click: 100%%.",
                                      static_cast<int>(std::round(clip.chance * 100.0f)));
                    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
                    if(ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !clipInteractionClaimedThisFrame) {
                        clipInteractionClaimedThisFrame = true;
                        anyClipInteractionClaimedThisFrame = true;
                        if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                            timeline.setClipChance(scope(timeline), track.id, clip.id, 1.0f);
                        } else {
                            chanceDragScope = {};
                            chanceDragTrackId = track.id;
                            chanceDragClipId = clip.id;
                            chanceDragStartMouseY = mouse.y;
                            chanceDragStartValue = clip.chance;
                        }
                    }
                    return;
                }
            }
            // A wave clip's gain knob, left of the chance knob.
            if(track.isWaveTrack && clipDragMode == ClipDragMode::None && gainDragClipId.empty()) {
                ImVec2 gainCenter;
                float gainRadius = 0.0f;
                const bool gainKnob = waveGainKnob(std::max(min.x, x1), std::min(max.x, x2), min.y, max.y, gainCenter, gainRadius);
                const float dx = mouse.x - gainCenter.x, dy = mouse.y - gainCenter.y;
                if(gainKnob && dx * dx + dy * dy <= (gainRadius + 2.0f) * (gainRadius + 2.0f)) {
                    ImGui::SetTooltip("Clip gain: %s\nHow loud this clip plays (its waveform follows).\nDrag up/down to set (Shift: fine). Double-click: x1.",
                                      waveGainText(clip.waveGain).c_str());
                    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
                    if(ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !clipInteractionClaimedThisFrame) {
                        clipInteractionClaimedThisFrame = true;
                        anyClipInteractionClaimedThisFrame = true;
                        if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                            if(auto* edited = timeline.getClip(scope(timeline), track.id, clip.id)) edited->waveGain = 1.0f;
                        } else {
                            gainDragTrackId = track.id;
                            gainDragClipId = clip.id;
                            gainDragStartMouseY = mouse.y;
                            gainDragStartTravel = waveGainTravel(clip.waveGain);
                        }
                    }
                    return;
                }
            }
            // A wave clip's fade handles, before its edges: they sit in its corners.
            if(track.isWaveTrack && clipDragMode == ClipDragMode::None && fadeDragClipId.empty()) {
                const auto layout = waveFadeLayout(clip, min, max);
                if(const int handle = layout.handleAt(mouse)) {
                    const bool out = handle == 2 || handle == 4, bend = handle >= 3;
                    const auto& tension = out ? clip.waveFadeOutTension : clip.waveFadeInTension;
                    if(bend) {
                        ImGui::SetTooltip("Fade %s curve: bend at %d%%, steepness %.2f\nDrag sideways: where it bends. Up / down: how sharply.\nDouble-click: a straight line.",
                                          out ? "out" : "in", static_cast<int>(std::round(tension.inflection * 100.0f)), tension.steepness);
                        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
                    } else {
                        ImGui::SetTooltip("Fade %s: %.2f beats\nDrag to set (Shift: no snap). Double-click: none.", out ? "out" : "in",
                                          out ? clip.waveFadeOutBeats : clip.waveFadeInBeats);
                        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
                    }
                    if(ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !clipInteractionClaimedThisFrame) {
                        clipInteractionClaimedThisFrame = true;
                        anyClipInteractionClaimedThisFrame = true;
                        if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                            if(!bend) {
                                timeline.setWaveClipFades(scope(timeline), track.id, clip.id,
                                    out ? clip.waveFadeInBeats : 0.0, out ? 0.0 : clip.waveFadeOutBeats);
                            } else if(auto* edited = timeline.getClip(scope(timeline), track.id, clip.id)) {
                                (out ? edited->waveFadeOutTension : edited->waveFadeInTension) = ofxOceanodeTimelineCurveTension{};
                            }
                        } else {
                            fadeDragTrackId = track.id;
                            fadeDragClipId = clip.id;
                            fadeDragOut = out;
                            fadeDragOriginX = min.x;
                            fadeTensionDrag = bend;
                            fadeTensionDragStart = mouse;
                            fadeTensionDragInitial = tension;
                            fadeTensionDragWidth = std::max(1.0f, out ? layout.x2 - layout.outX : layout.inX - layout.x1);
                            fadeTensionDragHeight = std::max(1.0f, layout.bottom - layout.top);
                        }
                    }
                    return;
                }
            }
            if(clipDragMode == ClipDragMode::None) {
                const float hoverEdgeZone = std::min(kEdgePixels, (x2 - x1) * 0.25f);
                if(mouse.x >= x2 - hoverEdgeZone) showEdgeCursor(edgeDragShownFor(rightEdgeDragMode(), &clip));
                else if(mouse.x <= x1 + hoverEdgeZone) showEdgeCursor(edgeDragShownFor(leftEdgeDragMode(), &clip));
            }
            if(ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
                if(clipInteractionClaimedThisFrame) return;
                clipInteractionClaimedThisFrame = true;
                anyClipInteractionClaimedThisFrame = true;
                pendingTrackId = track.id;
                pendingClipId = clip.id;
                pendingLaneId = lane != nullptr ? lane->id : (clip.lanes.empty() ? "" : clip.lanes.front().id);
                clipMenuHitBeat = beatAtOffset(mouse.x - min.x);
                clipMenuBeat = snapBeat(clipMenuHitBeat); // "Split here"
                clipMenuGlobalKey = globalKeyHit;
                if(globalKeyHit >= 0) selectGlobalKey(nullptr, track.id, clip.id, globalKeyHit, GlobalKeySelect::Keep);
                // Right-clicking a clip that's part of the current multi-
                // selection keeps that whole selection (so the popup's
                // "Group" action groups all of it); right-clicking outside
                // it collapses the selection down to just this clip first,
                // the same convention the left-click branch below uses.
                if(selectedClips.count(memberKey) == 0 || selectedClips.size() <= 1) {
                    selectedClips.clear();
                    selectedClips.insert(memberKey);
                }
                ImGui::OpenPopup(menuId.c_str());
            }
            if(ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                if(clipInteractionClaimedThisFrame || clipDragMode != ClipDragMode::None) return;
                // Shift is already the edge-drag modifier for Resize below,
                // so Shift+click only takes over the *non-edge* case: it
                // selects the range from the anchor to this clip, and starts no drag.
                // Edge zones shrink on narrow clips so a short clip can still be moved.
                const float edgeZone = std::min(kEdgePixels, (x2 - x1) * 0.25f);
                const bool edge = mouse.x >= x2 - edgeZone;
                // The left edge trims (with Shift it can also extend the
                // clip to the left, adding empty time in front), or
                // stretches where the edge tool and keys select Stretch.
                const bool leftEdge = !edge && mouse.x <= x1 + edgeZone;
                if(ImGui::GetIO().KeyShift && !edge && !leftEdge) {
                    clipInteractionClaimedThisFrame = true;
                    anyClipInteractionClaimedThisFrame = true;
                    clipRangeSelectTo = memberKey; // (once every row is laid out)
                    return;
                }
                clipInteractionClaimedThisFrame = true;
                anyClipInteractionClaimedThisFrame = true;
                pendingTrackId = track.id;
                pendingClipId = clip.id;
                pendingLaneId = lane != nullptr ? lane->id : (clip.lanes.empty() ? "" : clip.lanes.front().id);
                const double clickedBeat = beatAtOffset(mouse.x - min.x);
                auto editThisClip = [&]() {
                    editorState.editorTrackId = track.id;
                    editorState.editorClipId = clip.id;
                    editorState.editorLaneId = lane != nullptr ? lane->id : std::string();
                    editorAnchorBindingId = currentRowBindingId;
                    editorRowScope = {};
                    editorState.clipEditorOpen = true;
                    editorState.openTrackIds.insert(track.id);
                    editorState.lastClipForTrack[track.id] = clip.id;
                    expandClipLanes(track, clip.id);
                };
                // The piano roll or drum grid a double-click here opens: this
                // row's lane, or (a row that shows the whole clip) the clip's first.
                auto pianoRollLaneOf = [&]() -> const ofxOceanodeTimelineLane* {
                    if(rowScope != nullptr || track.isMorphTrack || track.isMacroTrack() || track.isWaveTrack) return nullptr;
                    if(lane != nullptr) return ofxOceanodeTimelineLaneUsesNoteRoles(lane->type) ? lane : nullptr;
                    for(const auto& candidate : clip.lanes)
                        if(ofxOceanodeTimelineLaneUsesNoteRoles(candidate.type)) return &candidate;
                    return nullptr;
                };
                ofxOceanodeTimelineMorphOverlap morphOverlap;
                if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && track.isMorphTrack) {
                    // An overlap is over the two clips it joins: there, the
                    // transition into the later one (whichever of the two
                    // took the click); elsewhere, this clip's source.
                    if(morphOverlapAt(track, clickedBeat, morphOverlap)) openMorphTransition(timeline, morphOverlap.laterClipId);
                    else openMorphSource(timeline, clip.id);
                    selectedClips = {memberKey};
                } else if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && track.isMacroTrack()) {
                    // Into the macro's own timeline (next frame: never mid-iteration).
                    requestPlacedScope(timeline, track);
                } else if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !track.isGlobalTrack && pianoRollLaneOf() != nullptr) {
                    // A piano roll or drum grid clip: its editor in a big floating window.
                    // The track stays as it is (its arrow unfolds the inline editor).
                    openPianoRollWindow(track.id, clip.id, pianoRollLaneOf()->id);
                    selectedClips = {memberKey};
                } else if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && scopeEditorOnTrack(track.id)) {
                    closeTrackEditor(track.id);
                } else if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !track.isGlobalTrack) {
                    editThisClip();
                    if(singleRowTrack && targetsView) {
                        // Layout stays single-row for the rest of this frame,
                        // but the model expands now (irrelevant for a Wave
                        // Track, which stays single-row regardless -- see
                        // singleRowTrack above) so the editor is docked
                        // directly below the track on the next frame.
                        if(!track.isWaveTrack) {
                            if(auto* editTrack = timeline.getTrack(scope(timeline), track.id)) editTrack->collapsed = false;
                        }
                        expandTrackForEditor = true;
                    }
                    pendingStartBeat = snapBeat(std::max(0.0, clickedBeat - clip.startBeat));
                    pendingDurationBeats = 1.0;
                } else {
                    // A plain click on a clip outside the current multi-
                    // selection starts a fresh, single-clip selection;
                    // clicking a clip that's already part of a bigger
                    // selection keeps the whole thing so it can be dragged
                    // together below instead of collapsing mid-drag (released
                    // without a drag, it is selected alone).
                    // Cmd/Ctrl on the body leaves the selection as it is: a
                    // drag copies (the selection, when the clip is in it),
                    // a click puts the clip in or out of it (on release).
                    const bool pressedSelected = selectedClips.count(memberKey) > 0;
                    const bool commandDown = ImGui::GetIO().KeyCtrl ||
                        (ImGui::GetIO().KeyMods & ImGuiMod_Ctrl) != 0;
                    clipPressToggles = commandDown && !edge && !leftEdge;
                    clipPressKeptSelection = !clipPressToggles && pressedSelected && selectedClips.size() > 1;
                    if(!clipPressToggles) {
                        clipSelectAnchor = memberKey;
                        if(!clipPressKeptSelection) selectedClips = {memberKey};
                    }
                    if(scopeEditorOnTrack(track.id) && !edge && !leftEdge && !commandDown && selectedClips.size() == 1)
                        editThisClip();
                    // Cmd on the body (not on an edge) drags out a copy instead.
                    clipDragMode = edge ? rightEdgeDragMode()
                                        : leftEdge ? leftEdgeDragMode()
                                        : commandDown ? ClipDragMode::Duplicate
                                        : ClipDragMode::Move;
                    // A selected clip moved or stretched takes the selected
                    // chords along (an unselected one starts a selection of
                    // its own: they stay; Trim, Repeat and a copy leave them).
                    clipDragChords = {};
                    if(pressedSelected && (clipDragMode == ClipDragMode::Move || clipDragMode == ClipDragMode::Stretch ||
                                           clipDragMode == ClipDragMode::StretchStart))
                        beginClipDragChords(timeline);
                    clipDragStartMouseX = mouse.x;
                    clipDragStartMouseY = mouse.y;
                    // (Its title band, as drawClip draws it, is the clip's handle:
                    // a click there selects it and leaves the playhead alone.)
                    const float titleBottom = std::min(max.y - 3.0f, min.y + 9.0f + ImGui::GetTextLineHeight());
                    clipPressBeat = clipDragMode == ClipDragMode::Move && mouse.y >= titleBottom ? std::max(0.0, clickedBeat) : -1.0;
                    dragSourceBindingId = currentRowBindingId;
                    dragSourceLaneId = lane != nullptr ? lane->id : (clip.lanes.empty() ? std::string() : clip.lanes.front().id);
                    clipDragCommitted = false;
                    trimPreviewBeat = clip.startBeat;
                    dragRowTop = min.y;
                    dragRowBottom = max.y;
                    draggingTrackId = track.id;
                    draggingClipId = clip.id;
                    dragOffsetBeats = clickedBeat - clip.startBeat;
                    dragInitialContentStretch = ofxOceanodeTimelineClipTime::effectiveStretch(clip);
                    dragInitialClip = clip;
                    dragInitialTrackId = track.id;
                    dragTimelineOriginX = min.x;

                    // A clip that's grouped, or that's part of a multi-
                    // selection bigger than itself, drags/stretches as one
                    // unit: snapshot every member's current timing now so
                    // the whole set is scaled from this one shared
                    // reference each frame (see groupDragSnapshot's
                    // declaration in the header for why).
                    groupDragSnapshot.clear();
                    std::vector<std::pair<std::string, std::string>> dragMembers;
                    // A duplicate copies the selection (every selected clip),
                    // or just the grabbed clip: never a group it was not
                    // selected with.
                    const bool selectedWithOthers = selectedClips.count(memberKey) > 0 && selectedClips.size() > 1;
                    if(clipDragMode == ClipDragMode::Duplicate) {
                        if(selectedWithOthers) dragMembers.assign(selectedClips.begin(), selectedClips.end());
                    } else if(const auto* group = timeline.getGroupForClip(scope(timeline), track.id, clip.id)) {
                        dragMembers = group->members;
                    } else if(selectedWithOthers) {
                        dragMembers.assign(selectedClips.begin(), selectedClips.end());
                    }
                    if(dragMembers.size() > 1) {
                        double anchorBeat = clip.startBeat;
                        for(const auto& member : dragMembers) {
                            if(const auto* memberClip = timeline.getClip(scope(timeline), member.first, member.second)) {
                                groupDragSnapshot.push_back({member.first, member.second, memberClip->startBeat,
                                    memberClip->durationBeats, memberClip->contentDurationBeats, ofxOceanodeTimelineClipTime::effectiveStretch(*memberClip),
                                    memberClip->repeatContent});
                                groupDragSnapshot.back().waveSourceStartBeat = memberClip->waveSourceStartBeat;
                                groupDragSnapshot.back().contentOffsetBeats = memberClip->contentOffsetBeats;
                                groupDragSnapshot.back().lanes = memberClip->lanes;
                                for(const auto& memberLane : memberClip->lanes)
                                    groupDragSnapshot.back().laneWindows.push_back({memberLane.windowInBeats, memberLane.windowOutBeats});
                                anchorBeat = std::min(anchorBeat, memberClip->startBeat);
                            }
                        }
                        groupDragAnchorBeat = anchorBeat;
                    }
                }
            }
        };

        // Popups must be submitted every frame, even after the mouse leaves
        // the clip that opened them.
        auto drawClipMenu = [&](const ofxOceanodeTimelineClip& clip) {
            const std::string menuId = "##clipMenu" + track.id + "_" + clip.id;
            if(!ImGui::BeginPopup(menuId.c_str())) return;
            ImGui::TextUnformatted(clip.name.c_str());
            drawSynthNavigation(timeline, track, &clip);
            if(track.isGlobalTrack) {
                contextMenuSection("Keyframes");
                auto requestKey = [&](double beat, bool paste = false) {
                    requestGlobalKeyframe = true;
                    globalKeyPaste = paste;
                    globalKeyScope = {};
                    globalKeyTrackId = track.id;
                    globalKeyClipId = clip.id;
                    globalKeyBeat = std::max(0.0, beat);
                };
                if(ImGui::MenuItem("Add keyframe at playhead")) requestKey(transportState.beatPosition);
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("Store every parameter of the patch at the playhead.\nA keyframe already there is overwritten.");
                if(ImGui::MenuItem("Add keyframe here")) requestKey(clipMenuBeat);
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("Store the patch as it is now at this position of the clip.");
                // The selected keyframes (a right-click on one selects it).
                const auto selectedKeys = selectedGlobalKeysOf(nullptr, track.id, clip);
                const std::string selectedLabel = selectedKeys.size() > 1 ? ofToString(selectedKeys.size()) + " keyframes" : "keyframe";
                const int copiedKeys = timeline.copiedGlobalKeyframeCount();
                const std::string copiedLabel = copiedKeys > 1 ? ofToString(copiedKeys) + " keyframes" : "keyframe";
                const char* selectTip = "Click a keyframe to select it (Shift or Cmd/Ctrl-click: more),\nor right-click one.";
                if(ImGui::MenuItem(("Copy " + selectedLabel).c_str(), nullptr, false, !selectedKeys.empty()))
                    timeline.copyGlobalKeyframes(scope(timeline), track.id, clip.id, selectedKeys);
                if(selectedKeys.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("%s", selectTip);
                if(ImGui::MenuItem(("Paste " + copiedLabel + " here").c_str(), nullptr, false, copiedKeys > 0))
                    requestKey(clipMenuBeat, true);
                if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip(copiedKeys > 0
                        ? "The copied keyframes from this position of the clip, keeping their spacing.\nA keyframe already there is overwritten."
                        : "No keyframes copied yet.");
                if(ImGui::MenuItem(("Paste " + copiedLabel + " at playhead").c_str(), nullptr, false, copiedKeys > 0))
                    requestKey(transportState.beatPosition, true);
                if(ImGui::MenuItem(("Delete " + selectedLabel).c_str(), nullptr, false, !selectedKeys.empty())) {
                    globalKeyEditScope = {};
                    globalKeyEditTrackId = track.id;
                    globalKeyEditClipId = clip.id;
                    globalKeyRemoveIndexes = selectedKeys;
                    clipMenuGlobalKey = -1;
                }
                if(selectedKeys.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("%s", selectTip);
            }
            contextMenuSection("Clip");
            if(track.isMacroTrack()) {
                if(ImGui::MenuItem("Open its timeline")) {
                    requestPlacedScope(timeline, track);
                }
                // A pass longer than the longest timeline it plays (a shorter
                // one grows by itself: see macroPassSeen).
                if(std::abs(clip.contentDurationBeats - timeline.macroPassLength(scope(timeline), track, clip.placedPattern)) > 1e-6) {
                    if(ImGui::MenuItem("Fit to its longest timeline"))
                        timeline.fitMacroClipToPass(scope(timeline), track.id, clip.id);
                    if(ImGui::IsItemHovered())
                        ImGui::SetTooltip("One pass of this clip becomes as long as the longest timeline it plays.\nA clip lasting a whole number of passes is resized to as many of the new one.");
                }
                if(timeline.isClipStretched(clip)) {
                    if(ImGui::MenuItem("Restore length"))
                        timeline.restoreClipLength(scope(timeline), track.id, clip.id);
                    if(ImGui::IsItemHovered())
                        ImGui::SetTooltip("Undo its stretch: its timeline beat for beat again, with as many repeats as now.");
                }
                if(ImGui::MenuItem("Clip properties...")) {
                    editorState.editorTrackId = track.id;
                    editorState.editorClipId = clip.id;
                    editorState.editorLaneId.clear();
                    editorRowScope = {};
                    editorState.clipEditorOpen = true;
                }
                // The macro snapshot this clip recalls when it starts (-1: none).
                int snapshot = clip.macroSnapshot;
                ImGui::SetNextItemWidth(120.0f);
                if(ImGui::InputInt("Snapshot at start", &snapshot))
                    if(auto* editClip = timeline.getClip(scope(timeline), track.id, clip.id))
                        editClip->macroSnapshot = std::max(-1, std::min(snapshot, 64));
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("Which of the macro's snapshots this clip recalls when it starts\n(-1: none). Each clip can start a different scene.");
                // The pattern of its timeline it plays (0: the one that timeline
                // is on). Set on every selected timeline clip with it.
                int shownPattern = clip.placedPattern + 1;
                ImGui::SetNextItemWidth(120.0f);
                if(ImGui::InputInt("Pattern", &shownPattern)) {
                    const int pattern = std::clamp(shownPattern, 0, ofxOceanodeTimelineSequence::kMaxPatterns) - 1;
                    auto& sequence = scope(timeline);
                    std::vector<std::pair<std::string, std::string>> targets{{track.id, clip.id}};
                    if(selectedClips.count({track.id, clip.id}) > 0)
                        for(const auto& selected : selectedClips)
                            if(selected != targets.front())
                                if(const auto* other = timeline.getTrack(sequence, selected.first); other != nullptr && other->isMacroTrack())
                                    targets.push_back(selected);
                    for(const auto& [trackId, clipId] : targets) timeline.setPlacedPattern(sequence, trackId, clipId, pattern);
                }
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("Which pattern of its timeline this clip plays, whatever pattern that timeline shows\n"
                                      "(0: the one it is on). An arrangement is a row of these clips. Sets every selected\n"
                                      "timeline clip; one pass of the clip becomes that pattern's.");
                if(ImGui::MenuItem("Print this track's arrangement into a new pattern")) {
                    if(auto* placed = timeline.placedTimeline(scope(timeline), track)) {
                        int skipped = 0;
                        timeline.beginTimelineEdit(*placed);
                        const int printed = timeline.printArrangement(scope(timeline), track.id, &skipped);
                        timeline.endTimelineEdit(*placed);
                        pasteNotice = printed < 0 ? std::string("Nothing to print: no clip of this track plays a pattern as written.")
                            : "The arrangement is now pattern " + ofToString(printed + 1) + " of " + placed->play.name +
                              ": the whole song, clip by clip, to edit by hand." +
                              (skipped > 0 ? "\n\nLeft out: " + ofToString(skipped) + " clip(s) reversed, stretched or started from an offset." : "");
                        requestPasteNoticePopup = true;
                    }
                }
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("Writes what this track's clips play (each one's pattern, pass by pass) into a new pattern\n"
                                      "of the timeline they place, as ordinary clips. Place that pattern with one clip to hear it.");
            }
            if(track.isMorphTrack) {
                if(ImGui::MenuItem("Source...")) {
                    openMorphSource(timeline, clip.id);
                    ImGui::CloseCurrentPopup();
                }
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("The source this clip plays: its folder, problems, checks and kept-out nodes.\n(Also: double-click the clip.)");
                // (Not during a crossfade, as in the source's window.)
                const bool morphTransition = timeline.morphInTransition(scope(timeline));
                if(ImGui::MenuItem("Open Source", nullptr, false, timeline.morphSourceAlone(scope(timeline), clip.morphSource))) {
                    timeline.openMorphSourceCanvas(scope(timeline), clip.morphSource);
                    ImGui::CloseCurrentPopup();
                }
                if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("This source's patch in a canvas tab, while it plays alone.\n"
                                      "Save Source then writes the patch too.");
                if(ImGui::MenuItem("Save Source", nullptr, false,
                                   !morphTransition && (timeline.morphSourceDirty(scope(timeline), clip.morphSource) ||
                                                        timeline.morphSourcePatchDirty(scope(timeline), clip.morphSource)))) {
                    std::string saveError;
                    if(!timeline.saveMorphSource(scope(timeline), clip.morphSource, saveError)) reportMorphError(saveError);
                    ImGui::CloseCurrentPopup();
                }
                if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("Write this source's timelines, as edited here, into its folder;\n"
                                      "its patch too, once Open Source has opened it.");
                // How it is joined to what plays before it: the clip it
                // overlaps, or, with no overlap, the clip a hard switch or
                // the loop's wrap comes from (Morph + In place then makes
                // the switch on the running graph). So on every clip.
                if(ImGui::MenuItem("Transition...")) {
                    openMorphTransition(timeline, clip.id);
                    ImGui::CloseCurrentPopup();
                }
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("How this clip starts: Mix or Morph over its overlap with the clip before it.\n"
                                      "With no overlap (a hard switch, or the first clip after the loop's wrap),\n"
                                      "Morph + In place switches the running graph instead of loading this source.");
            }
            if(ImGui::MenuItem("Mute clip", nullptr, clip.muted))
                timeline.setClipMuted(scope(timeline), track.id, clip.id, !clip.muted);
            // Its chance tied to another clip's: the same roll, the same chance.
            if(!track.isMorphTrack && ImGui::BeginMenu("Chance follows")) {
                if(ImGui::MenuItem("Its own roll", nullptr, clip.chanceLink.empty()))
                    timeline.setClipChanceLink(scope(timeline), track.id, clip.id, std::string());
                ImGui::Separator();
                const std::string clipId = clip.id, trackId = track.id;
                std::vector<std::pair<std::string, std::string>> leaders;   // id, label
                for(const auto& other : scope(timeline).tracks)
                    for(const auto& candidate : other.clips)
                        if(candidate.id != clipId && candidate.chanceLink.empty())
                            leaders.emplace_back(candidate.id, other.name + " / " + candidate.name + "  (" +
                                                 std::to_string(static_cast<int>(std::round(candidate.chance * 100.0f))) + "%)");
                for(const auto& [id, label] : leaders)
                    if(ImGui::MenuItem((label + "##chanceLink" + id).c_str(), nullptr, clip.chanceLink == id))
                        timeline.setClipChanceLink(scope(timeline), trackId, clipId, id);
                ImGui::EndMenu();
            } else if(!track.isMorphTrack && ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Share another clip's roll: this one plays exactly when that one does, with its\n"
                                  "chance (a gap that only cuts when the hit it frames plays). Setting this clip's\n"
                                  "own chance unlinks it.");
            }
            // (Nor a Macro Morphing Track's: a source's graph only runs forwards.)
            if(!track.isWaveTrack && !track.isMorphTrack) { // Wave clips have their own Reverse
                if(ImGui::MenuItem("Reverse", nullptr, track.isMacroTrack() && clip.reversed))
                    timeline.reverseClip(scope(timeline), track.id, clip.id);
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip(track.isMacroTrack()
                        ? "Play the macro's timeline backwards in this clip, at the same speed.\nThe macro's timeline itself stays as written."
                        : "Play this clip backwards at the same speed: its content is mirrored in place.\nStretching the right edge back past the start also reverses it.");
            }
            if(ImGui::MenuItem("Rename clip")) {
                requestClipRename(track.id, clip);
                ImGui::CloseCurrentPopup();
            }
            if(ImGui::MenuItem("Save clip to disk...")) {
                clipFileRequest = ClipFileRequest::Save;
                clipFileTrackId = track.id;
                clipFileClipId = clip.id;
            }
            // (Not on a Macro Morphing Track: it opens the clip editor.)
            if(!track.isMorphTrack && ImGui::BeginMenu("Clips at this position")) {
                for(const auto& candidate : track.clips) {
                    if(clipMenuHitBeat < candidate.startBeat ||
                       clipMenuHitBeat >= candidate.startBeat + candidate.durationBeats) continue;
                    if(ImGui::MenuItem((candidate.name + "##" + candidate.id).c_str(), nullptr, selectedClips.count({track.id, candidate.id}) > 0)) {
                        selectedClips = {{track.id, candidate.id}};
                        editorState.editorTrackId = track.id;
                        editorState.editorClipId = candidate.id;
                        editorState.editorLaneId = candidate.lanes.empty() ? std::string() : candidate.lanes.front().id;
                        editorRowScope = {};
                        editorState.clipEditorOpen = true;
                        expandClipLanes(track, candidate.id);
                    }
                }
                ImGui::EndMenu();
            }
            contextMenuSection(track.isMorphTrack ? "Timing" : "Chance & timing");
            // These values are edited on the selected clip, never on the
            // track or on the other clips in it.
            if(auto* editClip = timeline.getClip(scope(timeline), track.id, clip.id)) {
                ofxOceanodeTimelinePresentation::drawClipTiming(timeline, scope(timeline), track, *editClip,
                    editorView(timeline, transportState.bpm, endBeat),
                    static_cast<ofxOceanodeTimelineEndEdit>(endEditTool), false);
                // A source made at another tempo than this timeline's: the
                // stretch that plays it at its own (shown while it differs).
                if(track.isMorphTrack) {
                    const double sourceStretch = timeline.morphSourceTempoStretch(scope(timeline), *editClip);
                    if(sourceStretch > 0.0 &&
                       std::abs(ofxOceanodeTimelineClipTime::effectiveStretch(*editClip) - sourceStretch) > 1e-6) {
                        const float sourceTempo = timeline.morphSourceTempo(scope(timeline), editClip->morphSource);
                        const std::string label = "Match source tempo (" +
                            ofToString(sourceTempo, std::abs(sourceTempo - std::round(sourceTempo)) < 0.005f ? 0 : 2) + " BPM)";
                        if(ImGui::MenuItem(label.c_str()))
                            timeline.matchMorphClipSourceTempo(scope(timeline), track.id, clip.id);
                        if(ImGui::IsItemHovered())
                            ImGui::SetTooltip("Play the source at the speed it has in its own preset: what lasts 2:00 there\n"
                                              "lasts 2:00 here. Sets Stretch to %.2f%% and keeps the clip's repeats; its\n"
                                              "neighbours limit the new length (Match source tempo on all clips, in the\n"
                                              "track's menu, moves them along). A fixed ratio: set it again after a tempo change.",
                                              sourceStretch * 100.0);
                    }
                    // The way back (from that, or from any other stretch).
                    if(timeline.isClipStretched(*editClip)) {
                        if(ImGui::MenuItem("Restore length"))
                            timeline.restoreMorphClipLength(scope(timeline), track.id, clip.id);
                        if(ImGui::IsItemHovered())
                            ImGui::SetTooltip("Undo its stretch: the source beat for beat again, at this timeline's tempo,\n"
                                              "with as many repeats as now. Its neighbours stay where they are (Restore\n"
                                              "length on all clips, in the track's menu, moves them back).");
                    }
                }
                // (A Macro Morphing Track's clip has no content of its own.)
                if(!track.isMorphTrack) contextMenuSection("Content");
                if(!track.isWaveTrack && !track.isMorphTrack) {
                    if(ImGui::MenuItem("Break lanes into tracks", nullptr, false, clip.lanes.size() > 1))
                        breakClipLanesRequest = {track.id, clip.id};
                    if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                        ImGui::SetTooltip("Replace this clip with one new track per lane, preserving timing, content and targets.");
                }
                if(!track.isMorphTrack) {
                    if(ImGui::MenuItem("Consolidate content"))
                        timeline.consolidateClipContent(scope(timeline), track.id, clip.id);
                    if(ImGui::IsItemHovered())
                        ImGui::SetTooltip("Turn repeats into content of their own, so each pass can be edited apart,\nbake any stretch into the content so the clip plays at 1x,\nand permanently remove source data hidden beyond the clip's right edge");
                }
            }
            auto* selectedLane = timeline.getLane(scope(timeline), track.id, clip.id, pendingLaneId);
            if(clip.isStateCapture && clip.lanes.size() > 1) {
                if(ImGui::MenuItem("Separate parameter clips")) {
                    requestSeparateStateCaptureClip = true;
                    separateStateCaptureTrackId = track.id;
                    separateStateCaptureClipId = clip.id;
                    ImGui::CloseCurrentPopup();
                }
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("Create one independently movable/stretchable clip per parameter");
            }
            if(!track.isWaveTrack) {
                // Any automation or LFO clip can be cut in two at the playhead (S).
                const double playheadBeat = container->getTransportState().beatPosition;
                const bool playheadInside = playheadBeat > clip.startBeat + 1.0 / 96.0 &&
                    playheadBeat < clip.startBeat + clip.durationBeats - 1.0 / 96.0;
                const bool mouseInside = clipMenuBeat > clip.startBeat + 1.0 / 96.0 &&
                    clipMenuBeat < clip.startBeat + clip.durationBeats - 1.0 / 96.0;
                if(ImGui::MenuItem("Split here", nullptr, false, mouseInside)) {
                    requestClipSplit = true;
                    clipSplitTrackId = track.id;
                    clipSplitClipId = clip.id;
                    clipSplitBeat = clipMenuBeat;
                    ImGui::CloseCurrentPopup();
                }
                if(ImGui::MenuItem("Split at playhead", "S", false, playheadInside)) {
                    requestClipSplit = true;
                    clipSplitTrackId = track.id;
                    clipSplitClipId = clip.id;
                    clipSplitBeat = playheadBeat;
                    ImGui::CloseCurrentPopup();
                }
                if(!playheadInside && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("Move the playhead inside the clip to split it there");
            }
            if(track.isWaveTrack) {
                const double playheadBeat = container->getTransportState().beatPosition;
                const bool mouseInside = clipMenuBeat > clip.startBeat + 1.0 / 96.0 &&
                    clipMenuBeat < clip.startBeat + clip.durationBeats - 1.0 / 96.0;
                const bool playheadInside = playheadBeat > clip.startBeat + 1.0 / 96.0 &&
                    playheadBeat < clip.startBeat + clip.durationBeats - 1.0 / 96.0;
                if(ImGui::MenuItem("Split here", nullptr, false, mouseInside)) {
                    requestWaveSplit = true;
                    waveSplitTrackId = track.id;
                    waveSplitClipId = clip.id;
                    clipSplitBeat = clipMenuBeat;
                    ImGui::CloseCurrentPopup();
                }
                if(ImGui::MenuItem("Split at playhead", "S", false, playheadInside)) {
                    requestWaveSplit = true;
                    waveSplitTrackId = track.id;
                    waveSplitClipId = clip.id;
                    clipSplitBeat = playheadBeat;
                    ImGui::CloseCurrentPopup();
                }
                auto* menuEditClip = timeline.getClip(scope(timeline), track.id, clip.id);
                bool reverse = menuEditClip != nullptr && menuEditClip->waveReverse;
                if(ImGui::MenuItem("Reverse", nullptr, reverse) && menuEditClip != nullptr)
                    menuEditClip->waveReverse = !reverse;
                const bool timestretch = menuEditClip != nullptr && menuEditClip->waveTimestretch;
                if(ImGui::MenuItem("Timestretch (keep pitch)", nullptr, timestretch) && menuEditClip != nullptr)
                    menuEditClip->waveTimestretch = !timestretch;
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("Stretching the clip changes its speed. Off: like tape, the pitch follows.\nOn: stretched in time (granular), the pitch stays.");
                if(menuEditClip != nullptr) drawWaveClipTranspose(*menuEditClip, 150.0f);
                // As loud as it goes without clipping: the gain knob follows.
                const float menuPeak = ofxOceanodeTimelineWaveform::peak(clip, transportState.bpm);
                if(ImGui::MenuItem("Normalize sound", nullptr, clip.waveNormalizeGain != 1.0f, menuPeak > 1e-6f))
                    timeline.normalizeWaveClip(scope(timeline), track.id, clip.id);
                if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                    if(menuPeak > 1e-6f)
                        ImGui::SetTooltip("Brings the loudest peak to full scale with its own gain, apart from the clip gain\n(which still applies on top): %s%s",
                                          waveGainText(std::min(kWaveNormalizeGainMax, 1.0f / menuPeak)).c_str(),
                                          1.0f / menuPeak > kWaveNormalizeGainMax ? " (the most it goes)" : "");
                    else ImGui::SetTooltip("This clip has no sound to measure");
                }
                if(ImGui::MenuItem("Remove normalization", nullptr, false, clip.waveNormalizeGain != 1.0f))
                    timeline.clearWaveClipNormalization(scope(timeline), track.id, clip.id);
                // Where it overlaps a neighbour the two crossfade: the curve
                // of the crossfade nearest the click (kept by the clip coming in).
                const auto menuFades = ofxOceanodeTimelineWaveform::resolveFades(track, clip);
                const double toCrossIn = std::abs(clipMenuHitBeat - clip.startBeat);
                const double toCrossOut = std::abs(clip.startBeat + clip.durationBeats - clipMenuHitBeat);
                const bool menuCrossOut = menuFades.crossOut && (!menuFades.crossIn || toCrossOut < toCrossIn);
                auto* incoming = menuCrossOut ? timeline.getClip(scope(timeline), track.id, menuFades.crossOutClipId)
                               : menuFades.crossIn ? menuEditClip : nullptr;
                if(ImGui::BeginMenu("Crossfade curve", incoming != nullptr)) {
                    for(const auto& curve : ofxOceanodeTimelineWaveform::crossfadeCurves())
                        if(ImGui::MenuItem(curve.c_str(), nullptr, incoming->waveCrossfadeCurve == curve)) incoming->waveCrossfadeCurve = curve;
                    ImGui::EndMenu();
                }
                if(incoming == nullptr && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("Overlap this clip with another on its track: they crossfade over the overlap");
                // The node that plays this track's audio (the audio addon's).
                contextMenuSection("Source");
                {
                    auto* provider = timeline.getWaveAudioProvider();
                    auto* sourceParameter = provider == nullptr ? nullptr
                        : provider->waveTrackCanvasParameter(ofxOceanodeTimelineManager::timeSourceId(scopeRef()) + "|" + track.id);
                    if(ImGui::MenuItem("Show source in canvas", nullptr, false, sourceParameter != nullptr) && sourceParameter != nullptr)
                        container->showParameterInCanvas(*sourceParameter);
                    if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                        ImGui::SetTooltip("%s", sourceParameter != nullptr
                            ? "Select the node that plays this track's audio and centre the canvas on it."
                            : "No node plays this track: add a Timeline Wave Track node and choose this track (or Mix) in it.");
                }
                contextMenuSection("Automation");
                if(ImGui::MenuItem("Edit track volume automation")) {
                    timeline.createWaveVolumeLane(scope(timeline), track.id, clip.id);
                    editorState.editorTrackId = track.id;
                    editorState.editorClipId = clip.id;
                    editorState.editorLaneId.clear();
                    editorRowScope = {};
                    editorState.clipEditorOpen = true;
                }
            } else if(!track.isMorphTrack) {
                contextMenuSection("Lane");
                const auto selectedType = selectedLane == nullptr ? ofxOceanodeTimelineLaneType::Step : selectedLane->type;
                if(ImGui::BeginMenu("Lane type", selectedLane != nullptr)) {
                    for(int optionIndex = 0; optionIndex < kLaneTypeOptionCount; ++optionIndex) {
                        const auto candidateType = laneTypeFromOptionIndex(optionIndex);
                        const bool current = selectedLane != nullptr ? optionIndexForLane(*selectedLane) == optionIndex
                                                                     : selectedType == candidateType;
                        if(ImGui::MenuItem(kLaneTypeOptions[optionIndex], nullptr, current)) {
                            timeline.setClipLaneType(scope(timeline), track.id, clip.id, selectedLane->id, candidateType);
                            if(optionIndex == kToggleOptionIndex)
                                makeToggleLane(timeline.getLane(scope(timeline), track.id, clip.id, selectedLane->id));
                        }
                    }
                    ImGui::EndMenu();
                }
            }
            if(selectedLane != nullptr && !ofxOceanodeTimelineLaneUsesNoteRoles(selectedLane->type) && !track.bindings.empty() && ImGui::BeginMenu("Lane targets")) {
                for(const auto& candidate : track.bindings) {
                    const bool assigned = std::find(selectedLane->bindingIds.begin(), selectedLane->bindingIds.end(), candidate.id) != selectedLane->bindingIds.end();
                    if(ImGui::MenuItem(candidate.parameterPath.c_str(), nullptr, assigned, true)) {
                        if(assigned) timeline.removeBindingFromLane(scope(timeline), track.id, clip.id, selectedLane->id, candidate.id);
                        else timeline.addBindingToLane(scope(timeline), track.id, clip.id, selectedLane->id, candidate.id);
                    }
                }
                ImGui::EndMenu();
            }
            if(!track.bindings.empty() && ImGui::BeginMenu("New lane")) {
                for(const auto& candidate : track.bindings) {
                    const std::string label = compactParameterName(candidate.parameterPath);
                    if(ImGui::MenuItem(label.c_str())) {
                        const auto laneId = timeline.createLane(scope(timeline), track.id, clip.id, candidate.parameterPath, candidate.laneType);
                        if(!laneId.empty()) {
                            timeline.addBindingToLane(scope(timeline), track.id, clip.id, laneId, candidate.id);
                            pendingLaneId = laneId;
                        }
                    }
                    if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s", candidate.parameterPath.c_str());
                }
                ImGui::EndMenu();
            }
            // handleClip already made sure this clip's own key is part of
            // selectedClips by the time either popup that opens this menu
            // (this one, or the binding-row menu) is shown, so "Group"
            // always groups the clip(s) actually selected right now.
            const bool canGroupSelection = selectedClips.size() >= 2 && selectedClips.count({track.id, clip.id}) > 0;
            const bool isGrouped = timeline.getGroupForClip(scope(timeline), track.id, clip.id) != nullptr;
            if(canGroupSelection || isGrouped) contextMenuSection("Grouping");
            if(canGroupSelection) {
                const std::string groupLabel = "Group " + ofToString(selectedClips.size()) + " clips";
                if(ImGui::MenuItem(groupLabel.c_str())) {
                    timeline.groupClips(scope(timeline), std::vector<std::pair<std::string, std::string>>(
                        selectedClips.begin(), selectedClips.end()));
                    ImGui::CloseCurrentPopup();
                }
            }
            if(isGrouped) {
                if(ImGui::MenuItem("Ungroup clips")) {
                    timeline.ungroupClip(scope(timeline), track.id, clip.id);
                    ImGui::CloseCurrentPopup();
                }
            }
            // Two or more clips of this track selected, or else this clip's
            // group when all of it is on this track: they can become one
            // clip. Its own section: merging is not grouping.
            std::vector<std::pair<std::string, std::string>> mergeCandidates;
            if(selectedClips.size() >= 2 && selectedClips.count({track.id, clip.id}) > 0)
                mergeCandidates.assign(selectedClips.begin(), selectedClips.end());
            else if(const auto* group = timeline.getGroupForClip(scope(timeline), track.id, clip.id))
                mergeCandidates = group->members;
            if(mergeCandidates.size() >= 2 &&
               std::all_of(mergeCandidates.begin(), mergeCandidates.end(), [&](const auto& key) { return key.first == track.id; })) {
                contextMenuSection("Merge");
                const bool mergeable = !track.isWaveTrack && !track.isMacroTrack() && !track.isMorphTrack &&
                    std::all_of(mergeCandidates.begin(), mergeCandidates.end(), [&](const auto& key) {
                        const auto* selected = timeline.getClip(scope(timeline), track.id, key.second);
                        return selected != nullptr && !ofxOceanodeTimelineClipHasLfoLane(*selected) && !selected->isStateCapture;
                    });
                const std::string mergeLabel = "Merge " + ofToString(mergeCandidates.size()) + " clips";
                if(ImGui::MenuItem(mergeLabel.c_str(), nullptr, false, mergeable)) {
                    mergeTrackId = track.id;
                    mergeClipIds.clear();
                    for(const auto& key : mergeCandidates) mergeClipIds.push_back(key.second);
                    ImGui::CloseCurrentPopup();
                }
                if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("%s", mergeable
                        ? "One clip spanning them all. Lanes on the same parameters with the same kind of lane become one lane; others stay separate."
                        : "Wave, state-capture, macro and morphing clips, and clips with an LFO lane, cannot be merged.");
            }
            if(!track.isMorphTrack) {
                contextMenuSection("Copy");
                const bool several = selectedClips.size() > 1 && selectedClips.count({track.id, clip.id}) > 0;
                const std::string copyLabel = several ? "Copy " + ofToString(selectedClips.size()) + " clips" : "Copy clip";
                if(ImGui::MenuItem(copyLabel.c_str(), "Cmd+C")) copyClipsAt(timeline, track.id, clip.id);
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("Copies with its targets: paste it on a track of this or any other timeline\n"
                                      "(right-click the track where it should start), and the track takes the targets it lacks.");
            }
            contextMenuSection("Remove");
            if(ImGui::MenuItem("Delete clip")) {
                clipDeletionTrackId = track.id;
                clipDeletionClipId = clip.id;
                requestClipDeletion = true;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        };

        if(singleRowTrack) {
            const ImVec2 min = headerMin, max = headerMax, laneMin(min.x + kLabelWidth - timelineScrollX, min.y);
            dl->PushClipRect(ImVec2(zoneLeft, min.y), ImVec2(max.x, max.y), true);
            drawGrid(laneMin, max);
            if(track.isMarkerTrack) {
                // ---- A Marker Track: each marker's section (to the next
                // marker, the last one to the end) in its colour, then the
                // markers: a line, a flag with its number and title, and its
                // description under it. Click jumps there, drag moves it,
                // double-click or right-click edits it; double-click on
                // empty space adds one there. A click selects it too (a
                // white frame), Shift or Cmd/Ctrl-click more, and those
                // selected are dragged together.
                const auto& markers = track.trackMarkers;
                const ImVec2 mouse = ImGui::GetIO().MousePos;
                const float lineHeight = ImGui::GetFontSize();
                const bool laneHovered = hoverRect(min, max) && mouse.x >= zoneLeft && clipDragMode == ClipDragMode::None &&
                                         trackResizeId.empty();
                auto markerX = [&](size_t i) { return laneMin.x + beatOffset(markers[i].beat); };
                auto sectionEnd = [&](size_t i) { return i + 1 < markers.size() ? markerX(i + 1) : max.x; };
                for(size_t i = 0; i < markers.size(); ++i) {
                    const float x1 = markerX(i), x2 = sectionEnd(i);
                    if(x2 < zoneLeft || x1 > max.x) continue;
                    const auto& c = markers[i].color;
                    dl->AddRectFilled(ImVec2(std::max(x1, zoneLeft), min.y), ImVec2(std::min(x2, max.x), max.y),
                                      IM_COL32(c.r, c.g, c.b, 70));
                }
                int hoveredUid = -1;
                for(size_t i = 0; i < markers.size(); ++i) {
                    const auto& marker = markers[i];
                    const float x = markerX(i), right = sectionEnd(i);
                    if(right < zoneLeft || x > max.x + 1.0f) continue;
                    const std::string label = ofToString(i) + "  " + marker.title;
                    const ImVec2 textSize = ImGui::CalcTextSize(label.c_str());
                    // The flag never reaches past the next marker.
                    const float flagRight = std::max(x + 12.0f, std::min(x + textSize.x + 10.0f, right - 2.0f));
                    const ImVec2 flagMin(x, min.y + 2.0f), flagMax(flagRight, min.y + lineHeight + 6.0f);
                    const bool selected = trackMarkerSelTrackId == track.id && trackMarkerSelection.count(marker.uid) > 0;
                    // (One of several selected moves with the dragged one.)
                    const bool active = trackMarkerTrackId == track.id && trackMarkerDragUid >= 0 &&
                        (trackMarkerDragUid == marker.uid ||
                         (trackMarkerDragMoved && selected && trackMarkerSelection.count(trackMarkerDragUid) > 0));
                    const bool flagHovered = laneHovered &&
                        (hoverRect(flagMin, flagMax) || std::abs(mouse.x - x) <= 4.0f);
                    if(flagHovered) hoveredUid = marker.uid;
                    if(x >= zoneLeft) trackMarkerScreenRects.push_back({track.id, marker.uid, x, min.y, flagMax.x, flagMax.y, max.y});
                    const auto& c = marker.color;
                    const ImU32 ink = IM_COL32(c.r, c.g, c.b, 255);
                    dl->AddLine(ImVec2(x, min.y), ImVec2(x, max.y), ink, flagHovered || active || selected ? 3.0f : 2.0f);
                    dl->AddRectFilled(flagMin, flagMax, flagHovered || active ? IM_COL32(std::min(255, c.r + 40), std::min(255, c.g + 40),
                                                                                         std::min(255, c.b + 40), 255) : ink);
                    if(selected) dl->AddRect(flagMin, flagMax, IM_COL32(255, 255, 255, 255), 0.0f, 0, 2.0f);
                    // Dark text on a light flag, light on a dark one.
                    const float luminance = 0.299f * c.r + 0.587f * c.g + 0.114f * c.b;
                    const ImU32 flagText = luminance > 150.0f ? IM_COL32(20, 20, 25, 255) : IM_COL32(245, 245, 250, 255);
                    dl->PushClipRect(ImVec2(std::max(x, zoneLeft), min.y), ImVec2(std::min(right - 2.0f, max.x), max.y), true);
                    dl->AddText(ImVec2(x + 5.0f, min.y + 4.0f), flagText, label.c_str());
                    if(!marker.description.empty() && max.y - min.y > lineHeight * 2.0f + 10.0f)
                        // In the marker's colour, as its flag.
                        dl->AddText(ImVec2(x + 6.0f, flagMax.y + 3.0f), ink, marker.description.c_str());
                    dl->PopClipRect();
                    if(flagHovered && !ImGui::IsAnyItemActive() && trackMarkerDragUid < 0) {
                        constexpr const char* kMarkerHelp =
                            "Click: playhead here. Drag: move it.\n"
                            "Shift or Cmd/Ctrl-click for more: the selected ones drag together\n"
                            "and Delete removes them. Double-click or right-click: edit it.";
                        if(marker.description.empty())
                            ImGui::SetTooltip("Marker %d: %s\n%s", static_cast<int>(i), marker.title.c_str(), kMarkerHelp);
                        else
                            ImGui::SetTooltip("Marker %d: %s\n\n%s\n\n%s",
                                              static_cast<int>(i), marker.title.c_str(), marker.description.c_str(), kMarkerHelp);
                    }
                }
                if(hoveredUid >= 0 && !clipInteractionClaimedThisFrame) {
                    const auto& io = ImGui::GetIO();
                    const bool edits = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right);
                    const bool pressed = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
                    if(edits || pressed) {
                        clipInteractionClaimedThisFrame = true;
                        anyClipInteractionClaimedThisFrame = true;
                        if(trackMarkerSelTrackId != track.id) {
                            trackMarkerSelection.clear();
                            trackMarkerSelTrackId = track.id;
                            trackMarkerSelAnchor = -1;
                        }
                        trackMarkerSelectedThisFrame = true;
                    }
                    const bool wasSelected = trackMarkerSelection.count(hoveredUid) > 0;
                    if(edits) {
                        // (One of several selected: they stay selected, for
                        // the popup's "Delete selected".)
                        if(!wasSelected) trackMarkerSelection = {hoveredUid};
                        trackMarkerDragUid = -1;
                        openTrackMarkerPopup(track, hoveredUid, ImVec2(mouse.x + 12.0f, mouse.y));
                    } else if(pressed && (io.KeyShift || io.KeyCtrl || io.KeySuper)) {
                        // Shift: every marker from the last one clicked on
                        // this track to it; Cmd/Ctrl (or Shift with none):
                        // in or out of the selection. Nothing else.
                        const auto* anchor = trackMarkerSelAnchor >= 0
                            ? ofxOceanodeTimelineManager::findTrackMarker(track, trackMarkerSelAnchor) : nullptr;
                        const auto* clicked = ofxOceanodeTimelineManager::findTrackMarker(track, hoveredUid);
                        if(io.KeyShift && anchor != nullptr && clicked != nullptr) {
                            const double low = std::min(anchor->beat, clicked->beat), high = std::max(anchor->beat, clicked->beat);
                            for(const auto& marker : track.trackMarkers)
                                if(marker.beat >= low && marker.beat <= high) trackMarkerSelection.insert(marker.uid);
                        } else {
                            if(wasSelected) trackMarkerSelection.erase(hoveredUid);
                            else trackMarkerSelection.insert(hoveredUid);
                            trackMarkerSelAnchor = hoveredUid;
                        }
                    } else if(pressed) {
                        trackMarkerSelAnchor = hoveredUid;
                        // One of several selected: they stay selected, to be
                        // dragged together (a click without a drag selects
                        // it alone, on release). Another one: it alone, as a
                        // click on a clip leaves that clip alone selected.
                        if(!wasSelected) {
                            trackMarkerSelection = {hoveredUid};
                            selectedClips.clear();
                        }
                        trackMarkerTrackId = track.id;
                        trackMarkerDragUid = hoveredUid;
                        trackMarkerDragStartX = mouse.x;
                        trackMarkerDragGrabX = 0.0f;
                        trackMarkerDragMoved = false;
                        if(const auto* marker = ofxOceanodeTimelineManager::findTrackMarker(track, hoveredUid)) {
                            trackMarkerDragStartBeat = marker->beat;
                            // (Pressed on its flag, right of its line: the
                            // line keeps that distance to the mouse.)
                            trackMarkerDragGrabX = mouse.x - (laneMin.x + beatOffset(marker->beat));
                        }
                    }
                } else if(laneHovered && !clipInteractionClaimedThisFrame && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    // Double-click on empty space: a marker there.
                    clipInteractionClaimedThisFrame = true;
                    anyClipInteractionClaimedThisFrame = true;
                    requestNewTrackMarker = true;
                    newTrackMarkerTrackId = track.id;
                    newTrackMarkerBeat = snapBeat(std::max(0.0, beatAtOffset(mouse.x - laneMin.x)));
                    trackMarkerPopupAnchor = ImVec2(mouse.x + 12.0f, mouse.y);
                }
                if(trackMarkerDragUid >= 0 && trackMarkerTrackId == track.id) {
                    // Drawn above: moving it now changes only this track's markers.
                    if(ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                        if(std::abs(mouse.x - trackMarkerDragStartX) >= std::max(3.0f, ImGui::GetIO().MouseDragThreshold))
                            trackMarkerDragMoved = true;
                        if(trackMarkerDragMoved) {
                            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
                            const double beat = snapBeat(std::max(0.0, beatAtOffset(mouse.x - trackMarkerDragGrabX - laneMin.x)));
                            // One of several selected: the others go with
                            // it, at their distances (it is the one that snaps).
                            if(trackMarkerSelTrackId == track.id && trackMarkerSelection.size() > 1 &&
                               trackMarkerSelection.count(trackMarkerDragUid) > 0)
                                timeline.moveTrackMarkers(scope(timeline), track.id,
                                                          std::vector<int>(trackMarkerSelection.begin(), trackMarkerSelection.end()),
                                                          trackMarkerDragUid, beat);
                            else
                                timeline.moveTrackMarker(scope(timeline), track.id, trackMarkerDragUid, beat);
                        }
                    } else {
                        // A click (no drag) puts the playhead there, and
                        // leaves that marker alone selected.
                        if(!trackMarkerDragMoved) {
                            trackMarkerSelTrackId = track.id;
                            trackMarkerSelection = {trackMarkerDragUid};
                            selectedClips.clear();
                            seekShownTimeline(timeline, trackMarkerDragStartBeat);
                        }
                        trackMarkerDragUid = -1;
                    }
                }
            }
            // Two passes: every clip's box/label first, then every lane's content on
            // top, so overlapping clips' translucent boxes never dim curves drawn
            // earlier -- all curves in a collapsed track read equally bright.
            for(const auto& clip : track.clips) {
                drawClip(clip, clip.lanes.empty() ? nullptr : &clip.lanes.front(), laneMin, max, true, false);
            }
            for(const auto& clip : track.clips) {
                if(clip.lanes.empty() || track.isWaveTrack) {
                    drawClip(clip, clip.lanes.empty() ? nullptr : &clip.lanes.front(), laneMin, max, false, true);
                } else {
                    const size_t bands = std::min<size_t>(3, clip.lanes.size());
                    for(size_t laneIndex = 0; laneIndex < bands; ++laneIndex) {
                        // (Under the clip's title, unless that leaves the bands too little to draw in: a short row gives
                        // them its whole height, as a clip with one lane has.)
                        const float top = (max.y - min.y - 22.0f) / static_cast<float>(std::max<size_t>(1, bands)) < 14.0f ? min.y : min.y + 22.0f;
                        const float bandHeight = (max.y - top) / std::max<size_t>(1, bands);
                        const ImVec2 previewMin(laneMin.x, top + laneIndex * bandHeight);
                        const ImVec2 previewMax(max.x, top + (laneIndex + 1) * bandHeight);
                        drawClip(clip, &clip.lanes[laneIndex], previewMin, previewMax, false, true);
                    }
                }
            }
            // Each target's chased values in the gaps (as in the targets
            // view), in the band where the clip holding the value draws it.
            if(!track.isWaveTrack && !track.isMacroTrack() && !track.isMorphTrack && !track.isGlobalTrack &&
               timeline.isTrackAudible(track)) {
                const ImU32 chaseInk = IM_COL32(track.color.r, track.color.g, track.color.b, 170);
                for(const auto& binding : track.bindings)
                    for(const auto& segment : ofxOceanodeTimelineCurveChaseSegments(track, binding.id)) {
                        const auto& lanes = segment.clip->lanes;
                        const size_t bands = std::min<size_t>(3, lanes.size());
                        const size_t laneIndex = static_cast<size_t>(segment.lane - lanes.data());
                        if(laneIndex >= bands) continue;
                        // (Under the clip's title, unless that leaves the bands too little to draw in: a short row gives
                        // them its whole height, as a clip with one lane has.)
                        const float top = (max.y - min.y - 22.0f) / static_cast<float>(std::max<size_t>(1, bands)) < 14.0f ? min.y : min.y + 22.0f;
                        const float bandHeight = (max.y - top) / bands;
                        drawCurveChaseSegment(dl, segment, laneMin.x, top + laneIndex * bandHeight, top + (laneIndex + 1) * bandHeight,
                                              zoneLeft, max.x, chaseInk, beatOffset);
                    }
            }
            // A Macro Morphing Track's transitions, over the clips they join.
            if(track.isMorphTrack) drawMorphOverlaps(timeline, track, dl, laneMin, max, beatOffset);
            // The bottom edge resizes the track, before any clip under it
            // (not from a pad button reaching into it, on a short track).
            // With its clip editor docked under it, the line between them (in
            // the track's colour) is the handle: the strip is centred on it.
            const bool editorDocksBelow = scopeEditorOnTrack(track.id) && (track.isWaveTrack || !expandTrackForEditor);
            const ImVec2 resizeMin(headerMin.x, headerMax.y - (editorDocksBelow ? kTrackResizeHandleHeight * 0.5f : kTrackResizeHandleHeight));
            const ImVec2 resizeMax(headerMax.x, headerMax.y + (editorDocksBelow ? kEditorSeparatorHeight : 0.0f));
            const bool resizeHovered = resizableTrack && trackResizeId.empty() && clipDragMode == ClipDragMode::None &&
                                       hoverRect(resizeMin, resizeMax) && !overPadControl;
            const bool trackResizeHot = resizeHovered || trackResizeId == track.id;
            if(trackResizeHot) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
                if(!editorDocksBelow)
                    dl->AddLine(ImVec2(headerMin.x, headerMax.y - 1.0f), ImVec2(headerMax.x, headerMax.y - 1.0f),
                                IM_COL32(220, 220, 245, 220), 2.0f);
                if(resizeHovered)
                    ImGui::SetTooltip(track.isWaveTrack ? "Drag to resize this Wave track"
                                                        : "Drag to resize this track. Double-click for its default height.");
            }
            if(resizeHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !clipInteractionClaimedThisFrame) {
                clipInteractionClaimedThisFrame = true;
                anyClipInteractionClaimedThisFrame = true;
                if(!track.isWaveTrack && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    // Back to the view's default height (all the selected
                    // tracks, when it is one of them).
                    const bool several = selectedTracks.size() > 1 && selectedTracks.count(track.id);
                    for(const auto& id : several ? selectedTracks : std::set<std::string>{track.id})
                        if(auto* editTrack = timeline.getTrack(scope(timeline), id)) editTrack->trackHeight = 0.0f;
                    trackResizeId.clear();
                } else {
                    trackResizeId = track.id;
                    trackResizeStartMouseY = ImGui::GetIO().MousePos.y;
                    trackResizeStartHeight = track.isWaveTrack ? trackHeaderHeight : ownTrackHeight;
                    // Among several selected tracks it resizes them all.
                    trackResizeTracks.clear();
                    if(selectedTracks.size() > 1 && selectedTracks.count(track.id)) trackResizeTracks = selectedTracks;
                }
            }
            // Later clips are drawn on top, so hit-test in reverse order and
            // let the visually topmost overlapping clip own the gesture.
            // (Clips are never dropped on a Marker Track.)
            if(!track.isMarkerTrack) clipDropRows.push_back({track.id, std::string(), min.y, max.y});
            for(auto clipIt = track.clips.rbegin(); clipIt != track.clips.rend(); ++clipIt) {
                const auto* frontLane = clipIt->lanes.empty() ? nullptr : &clipIt->lanes.front();
                handleClip(*clipIt, frontLane, laneMin, max);
            }
            if(ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
               !clipInteractionClaimedThisFrame &&
               hoverRect(min, max) &&
               ImGui::GetIO().MousePos.x >= zoneLeft) {
                emptyTrackAreaClickedThisFrame = true;
            }
            // Let a right-click in empty arrangement space open the track
            // menu, with a new clip placed at the clicked beat. A clip
            // that was actually hit has already claimed the gesture above
            // and keeps its own clip menu.
            if(!clipInteractionClaimedThisFrame &&
               hoverRect(min, max) &&
               ImGui::IsMouseClicked(ImGuiMouseButton_Right) &&
               ImGui::GetIO().MousePos.x >= zoneLeft) {
                pendingTrackId = track.id;
                pendingWaveClipBeat = snapBeat(std::max(0.0,
                    beatAtOffset(ImGui::GetIO().MousePos.x - laneMin.x)));
                ImGui::OpenPopup(("##trackMenu" + track.id).c_str());
            }
            const float px = laneMin.x + beatOffset(transportState.beatPosition);
            if(px >= zoneLeft && px <= max.x) dl->AddLine(ImVec2(px, min.y), ImVec2(px, max.y), kPlayhead, 2);
            dl->PopClipRect();
            // BeginPopup can only succeed with a popup open at this level: skip the per-clip id strings otherwise.
            if(ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId))
                for(const auto& clip : track.clips) drawClipMenu(clip);
            if(trackResizeId == track.id) {
                if(ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                    // This track's row, and the other selected tracks' when
                    // it is one of them: all to the height it is dragged to.
                    // (Unselected rows above keep theirs: the edge follows
                    // the mouse unless selected rows above it change too.)
                    const float height = trackResizeStartHeight + ImGui::GetIO().MousePos.y - trackResizeStartMouseY;
                    auto resize = [&](const std::string& id) {
                        auto* editTrack = timeline.getTrack(scope(timeline), id);
                        if(editTrack == nullptr || editTrack->isFolder) return;
                        if(editTrack->isWaveTrack) editTrack->waveTrackHeight = ofClamp(height, kWaveTrackMinHeight, kWaveTrackMaxHeight);
                        else editTrack->trackHeight = ofClamp(height, trackMinHeight, kMaxTrackHeight);
                    };
                    if(trackResizeTracks.empty()) resize(track.id);
                    else for(const auto& id : trackResizeTracks) resize(id);
                }
                if(ImGui::IsMouseReleased(ImGuiMouseButton_Left)) trackResizeId.clear();
            }
            ImGui::SetCursorPosY(headerY + trackHeaderHeight);
            if(track.isWaveTrack) {
                if(scopeEditorOnTrack(track.id)) {
                    editorScreenTop = ImGui::GetCursorScreenPos().y;
                    drawEditorSeparator(track, contentWidth, trackResizeHot, folderIndent, &folderLevels);
                    drawWaveTrackEditor(timeline, track, contentWidth, endBeat, transportState.beatPosition);
                    editorScreenBottom = ImGui::GetCursorScreenPos().y;
                    editorScreenValid = true;
                    editorScreenSpans.emplace_back(editorScreenTop, editorScreenBottom);
                }
            } else if(scopeEditorOnTrack(track.id) && !expandTrackForEditor) {
                editorScreenTop = ImGui::GetCursorScreenPos().y;
                drawEditorSeparator(track, contentWidth, trackResizeHot, folderIndent, &folderLevels);
                drawLaneEditor(timeline, track, contentWidth, endBeat, transportState.beatPosition);
                editorScreenBottom = ImGui::GetCursorScreenPos().y;
                editorScreenValid = true;
                editorScreenSpans.emplace_back(editorScreenTop, editorScreenBottom);
            }
        } else {
            // Rows sharing a clip.id (a clip with more than one lane,
            // combining e.g. a curve and a step pattern on this track) are
            // bracketed together below so it reads as one entity rather
            // than a coincidence.
            std::unordered_map<std::string, std::vector<std::pair<float, float>>> multiLaneClipRowSpans;
            // Each movable unit (a parameter row, or a note group with its
            // member rows) with its screen extent, for reordering.
            struct RowUnit {
                std::vector<std::string> bindingIds;
                float top = 0.0f;
                float bottom = 0.0f;
            };
            std::vector<RowUnit> rowUnits;
            // Model changes requested from row menus are applied after the
            // rows are drawn (not while iterating them).
            int deferredMoveUnitFrom = -1;
            int deferredMoveUnitTo = -1;
            std::string deferredGroupId;
            enum class DeferredGroupAction { None, Ungroup, Remove, NewClip, LeaveGroup };
            DeferredGroupAction deferredGroupAction = DeferredGroupAction::None;
            std::string deferredLeaveBindingId;
            double deferredClipBeat = 0.0;
            bool deferredClipDrumGrid = false;
            // Row height drag (applied to the model before this frame's layout).
            if(rowResizeTrackId == track.id) {
                if(ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                    const float newHeight = ofClamp(rowResizeStartHeight + ImGui::GetIO().MousePos.y - rowResizeStartY, 20.0f, 300.0f);
                    if(auto* editTrack = timeline.getTrack(scope(timeline), track.id)) {
                        for(auto& editBinding : editTrack->bindings)
                            if(editBinding.id == rowResizeBindingId) editBinding.rowHeight = newHeight;
                        for(auto& editGroup : editTrack->noteGroups)
                            if(editGroup.id == rowResizeBindingId) editGroup.rowHeight = newHeight;
                    }
                    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
                } else {
                    rowResizeTrackId.clear();
                    rowResizeBindingId.clear();
                }
            }
            // Which row the open clip editor docks under: the row it was
            // opened from, else the first row automated by the edited clip.
            const bool editorOnThisTrack = scopeEditorOnTrack(track.id);
            std::string editorAnchorId;
            if(editorOnThisTrack) {
                auto hasBinding = [&](const std::string& id) {
                    return !id.empty() && std::any_of(track.bindings.begin(), track.bindings.end(),
                                                      [&](const auto& b) { return b.id == id; });
                };
                if(editorState.editorTrackId == track.id && hasBinding(editorAnchorBindingId)) editorAnchorId = editorAnchorBindingId;
                else {
                    const auto clipIt = std::find_if(track.clips.begin(), track.clips.end(),
                        [&](const auto& c) { return c.id == editorState.editorClipId; });
                    if(clipIt != track.clips.end()) {
                        for(const auto& b : track.bindings) {
                            if(laneForBinding(*clipIt, b.id) != nullptr) { editorAnchorId = b.id; break; }
                        }
                    }
                }
            }
            bool editorDrawn = false;
            std::pair<float, float> editorSpanScreen{0.0f, 0.0f};
            float rowY = headerY + kHeaderHeight;
            for(const auto& binding : track.bindings) {
                const auto* noteGroup = ofxOceanodeTimelineManager::findNoteGroupForBinding(track, binding.id);
                const auto groupMembers = noteGroup != nullptr ? noteGroup->members() : std::vector<std::string>();
                const bool firstGroupMember = noteGroup != nullptr && groupMembers.front() == binding.id;
                const bool lastGroupMember = noteGroup != nullptr && groupMembers.back() == binding.id;
                const bool anchorIsHere = noteGroup != nullptr
                    ? (lastGroupMember && noteGroup->contains(editorAnchorId))
                    : binding.id == editorAnchorId;
                auto dockEditorHere = [&]() {
                    if(!editorOnThisTrack || editorDrawn || !anchorIsHere) return;
                    // Dock the clip editor directly under the row it edits;
                    // the remaining rows continue below it.
                    ImGui::SetCursorPos(ImVec2(0, rowY));
                    const float editorTopScreen = ImGui::GetCursorScreenPos().y;
                    drawEditorSeparator(track, contentWidth, false, folderIndent, &folderLevels);
                    drawLaneEditor(timeline, track, contentWidth, endBeat, transportState.beatPosition);
                    rowY = ImGui::GetCursorPosY();
                    editorSpanScreen = {editorTopScreen, ImGui::GetCursorScreenPos().y};
                    editorScreenTop = editorSpanScreen.first;
                    editorScreenBottom = editorSpanScreen.second;
                    editorScreenValid = true;
                    editorScreenSpans.push_back(editorSpanScreen);
                    editorDrawn = true;
                };
                if(firstGroupMember) {
                    // ---- Note group row: one row for a piano roll's pitch/gate/velocity ----
                    const auto& group = *noteGroup;
                    const float groupHeight = ofClamp(group.rowHeight, 20.0f, 300.0f);
                    ImGui::SetCursorPos(ImVec2(0, rowY));
                    ImGui::InvisibleButton(("##noteGroup" + track.id + group.id).c_str(), ImVec2(contentWidth, groupHeight));
                    rowY += groupHeight;
                    const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax(), laneMin(min.x + kLabelWidth - timelineScrollX, min.y);
                    const ImVec2 labelMin(min.x + kParameterRowIndent, min.y); // rows sit indented under their track
                    rowUnits.push_back({groupMembers, min.y, max.y});
                    constexpr float kGroupResizeGrip = 5.0f;
                    const ImVec2 gripMin(labelMin.x, max.y - kGroupResizeGrip), gripMax(min.x + kLabelWidth, max.y);
                    const bool popupOpen = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
                    const bool gripHovered = rowResizeTrackId.empty() && bindingDragTrackId.empty() && !popupOpen &&
                        hoverRect(gripMin, gripMax);
                    dl->AddRectFilled(labelMin, max, mutedTrackColor(track.color, 0.17f));
                    dl->PushClipRect(ImVec2(zoneLeft, min.y), ImVec2(max.x, max.y), true);
                    drawGrid(laneMin, max);
                    dl->PopClipRect();
                    dl->AddRectFilled(labelMin, ImVec2(min.x + kLabelWidth, max.y), mutedTrackColor(track.color, 0.38f, 0.55f));
                    dl->AddLine(ImVec2(labelMin.x, max.y - 0.5f), ImVec2(min.x + kLabelWidth, max.y - 0.5f), IM_COL32(0, 0, 0, 140), 1.0f); // row divider, on the resize edge
                    // Expand arrow: shows the member parameter rows underneath.
                    const ImVec2 arrowMin(labelMin.x + 2.0f, min.y + 2.0f), arrowMax(labelMin.x + 20.0f, min.y + 24.0f);
                    const bool arrowHovered = !popupOpen && hoverRect(arrowMin, arrowMax);
                    const ImU32 arrowColor = arrowHovered ? IM_COL32(255, 255, 255, 255) : IM_COL32(215, 220, 230, 230);
                    const ImVec2 arrowCenter(labelMin.x + 11.0f, min.y + 13.0f);
                    if(group.expanded)
                        dl->AddTriangleFilled(ImVec2(arrowCenter.x - 5, arrowCenter.y - 3), ImVec2(arrowCenter.x + 5, arrowCenter.y - 3),
                                              ImVec2(arrowCenter.x, arrowCenter.y + 4), arrowColor);
                    else
                        dl->AddTriangleFilled(ImVec2(arrowCenter.x - 3, arrowCenter.y - 5), ImVec2(arrowCenter.x - 3, arrowCenter.y + 5),
                                              ImVec2(arrowCenter.x + 4, arrowCenter.y), arrowColor);
                    const bool arrowClicked = arrowHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
                    if(arrowClicked) {
                        if(auto* editGroup = timeline.getNoteGroup(scope(timeline), track.id, group.id)) editGroup->expanded = !editGroup->expanded;
                    }
                    // Name, and which parameters it drives.
                    const float labelRight = min.x + kLabelWidth - 6.0f;
                    dl->PushClipRect(ImVec2(labelMin.x + 20.0f, min.y), ImVec2(labelRight, max.y), true);
                    dl->AddText(ImVec2(labelMin.x + 22.0f, min.y + 6.0f), IM_COL32(245, 250, 255, 255), group.name.c_str());
                    struct RoleTag { const char* label; const std::string* id; };
                    const RoleTag roleTags[3] = {{"pitch", &group.pitchBindingId}, {"gate", &group.gateBindingId}, {"vel", &group.velocityBindingId}};
                    const bool tagsOnOwnLine = groupHeight >= 40.0f;
                    float tagX = tagsOnOwnLine ? labelMin.x + 22.0f : labelMin.x + 30.0f + ImGui::CalcTextSize(group.name.c_str()).x;
                    const float tagY = tagsOnOwnLine ? min.y + 23.0f : min.y + 6.0f;
                    for(const auto& tag : roleTags) {
                        if(tag.id->empty()) continue;
                        const auto* member = timeline.getBinding(scope(timeline), track.id, *tag.id);
                        const bool missing = member == nullptr || member->missingTarget;
                        const ImVec2 textSize = ImGui::CalcTextSize(tag.label);
                        const ImVec2 chipMin(tagX, tagY - 1.0f), chipMax(tagX + textSize.x + 8.0f, tagY + textSize.y + 1.0f);
                        dl->AddRectFilled(chipMin, chipMax, missing ? IM_COL32(170, 50, 50, 220) : IM_COL32(20, 20, 24, 120), 3.0f);
                        dl->AddText(ImVec2(tagX + 4.0f, tagY), missing ? IM_COL32(255, 225, 225, 255) : IM_COL32(215, 222, 235, 235), tag.label);
                        tagX = chipMax.x + 4.0f;
                    }
                    dl->PopClipRect();
                    const bool labelHovered = !popupOpen && hoverRect(min, ImVec2(min.x + kLabelWidth, max.y));
                    if(labelHovered && !arrowHovered && !gripHovered && rowResizeTrackId.empty() && bindingDragTrackId.empty()) {
                        std::string tip = group.name + " (piano roll)";
                        const char* roleNames[3] = {"Pitch", "Gate", "Velocity"};
                        for(int role = 0; role < 3; ++role) {
                            const auto* member = roleTags[role].id->empty() ? nullptr : timeline.getBinding(scope(timeline), track.id, *roleTags[role].id);
                            tip += std::string("\n") + roleNames[role] + ": " +
                                (member == nullptr ? std::string("none") : member->parameterPath + (member->missingTarget ? "  (missing)" : ""));
                        }
                        tip += "\nRight-click for targets, clips and more";
                        ImGui::SetTooltip("%s", tip.c_str());
                    }
                    // Resize from the bottom edge (double-click: default height).
                    if(gripHovered || (rowResizeTrackId == track.id && rowResizeBindingId == group.id)) {
                        dl->AddLine(ImVec2(gripMin.x, max.y - 1.5f), ImVec2(gripMax.x, max.y - 1.5f), IM_COL32(255, 210, 90, 220), 3.0f);
                        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
                    }
                    if(gripHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                        rowResizeTrackId = track.id;
                        rowResizeBindingId = group.id;
                        rowResizeStartY = ImGui::GetIO().MousePos.y;
                        rowResizeStartHeight = groupHeight;
                    }
                    if(gripHovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                        if(auto* editGroup = timeline.getNoteGroup(scope(timeline), track.id, group.id)) editGroup->rowHeight = 48.0f;
                        rowResizeTrackId.clear();
                        rowResizeBindingId.clear();
                    }
                    // Press on the name and drag vertically to move the whole group.
                    if(track.bindings.size() > groupMembers.size() && labelHovered && !arrowHovered && !gripHovered &&
                       rowResizeTrackId.empty() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                        bindingDragTrackId = track.id;
                        bindingDragId = groupMembers.front();
                        bindingDragStartY = ImGui::GetIO().MousePos.y;
                        bindingDragActive = false;
                    }
                    const std::string groupMenuId = "##noteGroupMenu" + track.id + group.id;
                    if(hoverRect(min, max) && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
                        const bool overTimelineZone = ImGui::GetIO().MousePos.x >= zoneLeft;
                        const double clickedBeat = overTimelineZone ? beatAtOffset(ImGui::GetIO().MousePos.x - laneMin.x) : 0.0;
                        bool overClip = false;
                        if(overTimelineZone) {
                            for(const auto& clip : track.clips) {
                                for(const auto& lane : clip.lanes) {
                                    if(!ofxOceanodeTimelineLaneUsesNoteRoles(lane.type)) continue;
                                    if(std::none_of(lane.bindingIds.begin(), lane.bindingIds.end(),
                                                    [&](const auto& id) { return group.contains(id); })) continue;
                                    if(clickedBeat >= clip.startBeat && clickedBeat <= clip.startBeat + clip.durationBeats) overClip = true;
                                }
                            }
                        }
                        if(!overClip) {
                            pendingStartBeat = snapBeat(std::max(0.0, overTimelineZone ? clickedBeat : transportState.beatPosition));
                            ImGui::OpenPopup(groupMenuId.c_str());
                        }
                    }
                    if(ImGui::BeginPopup(groupMenuId.c_str())) {
                        ImGui::TextUnformatted(group.name.c_str());
                        contextMenuSection("Create and edit");
                        {
                            // A kit gets a Drum Grid first; the piano roll stays available.
                            int kitVoices = 0;
                            bool kit = false;
                            timeline.noteGroupInstrument(track, group.id, kitVoices, kit);
                            if(kit && ImGui::MenuItem("New drum grid clip here")) {
                                deferredGroupId = group.id;
                                deferredGroupAction = DeferredGroupAction::NewClip;
                                deferredClipBeat = pendingStartBeat;
                                deferredClipDrumGrid = true;
                            }
                            if(ImGui::MenuItem("New piano roll clip here")) {
                                deferredGroupId = group.id;
                                deferredGroupAction = DeferredGroupAction::NewClip;
                                deferredClipBeat = pendingStartBeat;
                                deferredClipDrumGrid = false;
                            }
                        }
                        if(ImGui::MenuItem("Instrument / note routing...")) {
                            openNoteGroupSetup(timeline, nullptr, track.id, group.id);
                        }
                        contextMenuSection("View");
                        if(ImGui::MenuItem(group.expanded ? "Hide parameter rows" : "Show parameter rows")) {
                            if(auto* editGroup = timeline.getNoteGroup(scope(timeline), track.id, group.id)) editGroup->expanded = !editGroup->expanded;
                        }
                        {
                            const auto* pitchMember = timeline.getBinding(scope(timeline), track.id, groupMembers.front());
                            auto* canvasParameter = pitchMember == nullptr ? nullptr : timeline.resolverFor(scope(timeline)).find(pitchMember->parameterPath);
                            if(ImGui::MenuItem("Show in Canvas", nullptr, false, canvasParameter != nullptr) && canvasParameter != nullptr)
                                container->showParameterInCanvas(*canvasParameter);
                        }
                        contextMenuSection("Order");
                        const int unitIndex = static_cast<int>(rowUnits.size()) - 1;
                        if(ImGui::MenuItem("Move up", nullptr, false, unitIndex > 0)) {
                            deferredMoveUnitFrom = unitIndex;
                            deferredMoveUnitTo = unitIndex - 1;
                        }
                        if(ImGui::MenuItem("Move down", nullptr, false, groupMembers.back() != track.bindings.back().id)) {
                            deferredMoveUnitFrom = unitIndex;
                            deferredMoveUnitTo = unitIndex + 2; // slot after the next unit
                        }
                        contextMenuSection("Group");
                        if(ImGui::MenuItem("Remove note routing group (keep targets)")) {
                            deferredGroupId = group.id;
                            deferredGroupAction = DeferredGroupAction::Ungroup;
                        }
                        if(ImGui::MenuItem("Remove from Timeline")) {
                            deferredGroupId = group.id;
                            deferredGroupAction = DeferredGroupAction::Remove;
                        }
                        ImGui::EndPopup();
                    }
                    // The group's piano-roll clips, drawn once.
                    auto groupLane = [&](const ofxOceanodeTimelineClip& clip) -> const ofxOceanodeTimelineLane* {
                        for(const auto& lane : clip.lanes) {
                            if(!ofxOceanodeTimelineLaneUsesNoteRoles(lane.type)) continue;
                            if(std::any_of(lane.bindingIds.begin(), lane.bindingIds.end(),
                                           [&](const auto& id) { return group.contains(id); })) return &lane;
                        }
                        return nullptr;
                    };
                    dl->PushClipRect(ImVec2(zoneLeft, min.y), ImVec2(max.x, max.y), true);
                    for(const auto& clip : track.clips) {
                        if(const auto* lane = groupLane(clip)) drawClip(clip, lane, laneMin, max);
                    }
                    clipDropRows.push_back({track.id, groupMembers.front(), min.y, max.y});
                    currentRowBindingId = groupMembers.front();
                    for(auto clipIt = track.clips.rbegin(); clipIt != track.clips.rend(); ++clipIt) {
                        if(const auto* lane = groupLane(*clipIt)) handleClip(*clipIt, lane, laneMin, max);
                    }
                    currentRowBindingId.clear();
                    if(ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !clipInteractionClaimedThisFrame &&
                       hoverRect(min, max) && ImGui::GetIO().MousePos.x >= zoneLeft) {
                        emptyTrackAreaClickedThisFrame = true;
                    }
                    const float px = laneMin.x + beatOffset(transportState.beatPosition);
                    if(px >= zoneLeft && px <= max.x) dl->AddLine(ImVec2(px, min.y), ImVec2(px, max.y), kPlayhead, 2);
                    dl->PopClipRect();
                }
                if(noteGroup != nullptr && !noteGroup->expanded) {
                    if(lastGroupMember) dockEditorHere();
                    continue;
                }
                const float rowHeight = ofClamp(binding.rowHeight, 20.0f, 300.0f);
                ImGui::SetCursorPos(ImVec2(0, rowY));
                ImGui::InvisibleButton(("##binding" + track.id + binding.id).c_str(), ImVec2(contentWidth, rowHeight));
                rowY += rowHeight;
                const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax(), laneMin(min.x + kLabelWidth - timelineScrollX, min.y);
                const ImVec2 labelMin(min.x + kParameterRowIndent, min.y); // rows sit indented under their track
                if(noteGroup != nullptr && !rowUnits.empty()) rowUnits.back().bottom = max.y;
                else rowUnits.push_back({{binding.id}, min.y, max.y});
                // Member rows of an expanded note group: indented, and they
                // show only automation other than the group's piano roll.
                const float memberIndent = noteGroup != nullptr ? 14.0f : 0.0f;
                auto rowLane = [&](const ofxOceanodeTimelineClip& clip) -> const ofxOceanodeTimelineLane* {
                    const auto* lane = laneForBinding(clip, binding.id);
                    if(lane != nullptr && noteGroup != nullptr && ofxOceanodeTimelineLaneUsesNoteRoles(lane->type)) return nullptr;
                    return lane;
                };
                // Bottom edge of the label column: drag to resize the row.
                constexpr float kResizeGrip = 5.0f;
                const ImVec2 gripMin(labelMin.x, max.y - kResizeGrip), gripMax(min.x + kLabelWidth, max.y);
                const bool gripHovered = rowResizeTrackId.empty() && bindingDragTrackId.empty() &&
                    hoverRect(gripMin, gripMax) &&
                    !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
                dl->AddRectFilled(labelMin, max, mutedTrackColor(track.color, 0.17f));
                dl->PushClipRect(ImVec2(zoneLeft, min.y), ImVec2(max.x, max.y), true);
                drawGrid(laneMin, max);
                dl->PopClipRect();
                bool automated = false;
                for(const auto& clip : track.clips) automated = automated || rowLane(clip) != nullptr;
                dl->AddRectFilled(labelMin, ImVec2(min.x + kLabelWidth, max.y),
                                  mutedTrackColor(track.color, automated ? 0.34f : 0.23f, 0.48f));
                if(noteGroup != nullptr) {
                    // Tie the member row to its group row above.
                    dl->AddLine(ImVec2(labelMin.x + 7.0f, min.y), ImVec2(labelMin.x + 7.0f, lastGroupMember ? min.y + 14.0f : max.y),
                                IM_COL32(track.color.r, track.color.g, track.color.b, 200), 2.0f);
                    dl->AddLine(ImVec2(labelMin.x + 7.0f, min.y + 14.0f), ImVec2(labelMin.x + 12.0f, min.y + 14.0f),
                                IM_COL32(track.color.r, track.color.g, track.color.b, 200), 2.0f);
                }
                dl->AddLine(ImVec2(labelMin.x, max.y - 0.5f), ImVec2(min.x + kLabelWidth, max.y - 0.5f), IM_COL32(0, 0, 0, 140), 1.0f); // row divider, on the resize edge
                // Blend mode used to be findable only by right-clicking this
                // row (or the track header) and opening a nested "Blend
                // mode" submenu -- easy to lose track of, which is also why
                // the in-label "[Mode]" text this chip replaces wasn't a
                // real fix: it lived inside the PushClipRect below and
                // simply didn't render once parameterPath filled the label
                // column. This chip sits in its own fixed, never-clipped
                // spot at the row's right edge, always shows the current
                // mode, and opens the same options in a single click.
                const float blendChipWidth = 80.0f;
                const ImVec2 blendChipMin(min.x + kLabelWidth - blendChipWidth - 6.0f, min.y + 4.0f);
                const ImVec2 blendChipMax(min.x + kLabelWidth - 6.0f, min.y + std::min(rowHeight, kRowHeight) - 4.0f);
                const bool blendChipActive = binding.mode != ofxOceanodeTimelineAutomationMode::Replace;
                dl->AddRectFilled(blendChipMin, blendChipMax,
                                  blendChipActive ? IM_COL32(235, 165, 65, 220) : IM_COL32(90, 90, 95, 150), 3.0f);
                dl->PushClipRect(ImVec2(labelMin.x + 5.0f, min.y), ImVec2(blendChipMin.x - 4.0f, max.y), true);
                {
                    std::string rowLabel = binding.parameterPath;
                    if(noteGroup != nullptr) {
                        const char* role = noteGroup->pitchBindingId == binding.id ? "pitch"
                            : noteGroup->gateBindingId == binding.id ? "gate" : "vel";
                        rowLabel = std::string(role) + ": " + rowLabel;
                    }
                    if(binding.bypass) rowLabel += "  (bypassed)";
                    dl->AddText(ImVec2(labelMin.x + 7 + memberIndent, min.y + 6),
                                automated || noteGroup != nullptr ? IM_COL32(245, 250, 255, 255) : IM_COL32(180, 180, 180, 255),
                                rowLabel.c_str());
                }
                dl->PopClipRect();
                {
                    const std::string blendChipLabel = ofxOceanodeTimelineManager::modeToString(binding.mode) + " v";
                    dl->PushClipRect(blendChipMin, blendChipMax, true);
                    dl->AddText(ImVec2(blendChipMin.x + 4.0f, blendChipMin.y + 3.0f),
                               blendChipActive ? IM_COL32(30, 20, 5, 255) : IM_COL32(225, 225, 230, 235), blendChipLabel.c_str());
                    dl->PopClipRect();
                }
                if(hoverRect(blendChipMin, blendChipMax))
                    ImGui::SetTooltip("Blend mode -- how this parameter combines with other clips/tracks driving it");
                if(gripHovered || (rowResizeTrackId == track.id && rowResizeBindingId == binding.id)) {
                    dl->AddLine(ImVec2(gripMin.x, max.y - 1.5f), ImVec2(gripMax.x, max.y - 1.5f), IM_COL32(255, 210, 90, 220), 3.0f);
                    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
                }
                if(gripHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    rowResizeTrackId = track.id;
                    rowResizeBindingId = binding.id;
                    rowResizeStartY = ImGui::GetIO().MousePos.y;
                    rowResizeStartHeight = rowHeight;
                }
                if(gripHovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    // Double-click the edge to restore the default height.
                    if(auto* editTrack = timeline.getTrack(scope(timeline), track.id))
                        for(auto& editBinding : editTrack->bindings)
                            if(editBinding.id == binding.id) editBinding.rowHeight = kRowHeight;
                    rowResizeTrackId.clear();
                    rowResizeBindingId.clear();
                }
                // Press on the parameter name and drag vertically to reorder the
                // rows (a group's member rows move with their group).
                if(noteGroup == nullptr && track.bindings.size() > 1 && !gripHovered && rowResizeTrackId.empty() &&
                   hoverRect(min, ImVec2(blendChipMin.x - 2.0f, max.y)) &&
                   ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    bindingDragTrackId = track.id;
                    bindingDragId = binding.id;
                    bindingDragStartY = ImGui::GetIO().MousePos.y;
                    bindingDragActive = false;
                }
                const std::string blendChipPopupId = "##blendModeChip" + track.id + binding.id;
                if(hoverRect(blendChipMin, blendChipMax) && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    anyClipInteractionClaimedThisFrame = true; // not a clip click, but not empty timeline space either
                    ImGui::OpenPopup(blendChipPopupId.c_str());
                }
                if(ImGui::BeginPopup(blendChipPopupId.c_str())) {
                    // Flattened to just this one binding -- the track-header
                    // entry point still nests a per-binding submenu because
                    // it has to ask *which* binding first; this chip already
                    // belongs to exactly one.
                    drawBlendModeOptions(timeline, track.id, binding);
                    ImGui::EndPopup();
                }

                const std::string bindingMenuId = "##bindingMenu" + track.id + binding.id;
                if(hoverRect(min, max) && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
                    const bool overTimelineZone = ImGui::GetIO().MousePos.x >= zoneLeft;
                    const double clickedBeat = overTimelineZone
                        ? beatAtOffset(ImGui::GetIO().MousePos.x - laneMin.x)
                        : 0.0;
                    bool overClip = false;
                    if(overTimelineZone) {
                        for(const auto& clip : track.clips) {
                            if(laneForBinding(clip, binding.id) != nullptr &&
                               clickedBeat >= clip.startBeat && clickedBeat <= clip.startBeat + clip.durationBeats) {
                                overClip = true;
                                break;
                            }
                        }
                    }
                    if(!overClip) {
                        pendingStartBeat = snapBeat(std::max(0.0, clickedBeat));
                        ImGui::OpenPopup(bindingMenuId.c_str());
                    }
                }
                if(ImGui::BeginPopup(bindingMenuId.c_str())) {
                    const std::string parameterLabel = compactParameterName(binding.parameterPath);
                    ImGui::TextUnformatted(parameterLabel.c_str());
                    if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s", binding.parameterPath.c_str());
                    contextMenuSection("Navigation");
                    {
                        // Same as the Custom GUI's "Show in Canvas": select the owning node and centre on it.
                        // (By the path its timeline keeps: a macro's is from the macro's canvas.)
                        auto* boundParameter = timeline.resolverFor(scope(timeline)).find(binding.parameterPath);
                        if(ImGui::MenuItem("Show in Canvas", nullptr, false, boundParameter != nullptr) && boundParameter != nullptr)
                            container->showParameterInCanvas(*boundParameter);
                    }
                    contextMenuSection(noteGroup == nullptr ? "Order" : "Note routing");
                    if(noteGroup == nullptr) {
                        const int unitIndex = static_cast<int>(rowUnits.size()) - 1;
                        if(ImGui::MenuItem("Move up", nullptr, false, unitIndex > 0)) {
                            deferredMoveUnitFrom = unitIndex;
                            deferredMoveUnitTo = unitIndex - 1;
                        }
                        if(ImGui::MenuItem("Move down", nullptr, false, binding.id != track.bindings.back().id)) {
                            deferredMoveUnitFrom = unitIndex;
                            deferredMoveUnitTo = unitIndex + 2; // slot after the next unit
                        }
                    } else {
                        ImGui::TextDisabled("Part of \"%s\"", noteGroup->name.c_str());
                        if(ImGui::MenuItem("Remove from note routing group")) {
                            deferredGroupId = noteGroup->id;
                            deferredGroupAction = DeferredGroupAction::LeaveGroup;
                            deferredLeaveBindingId = binding.id;
                        }
                    }
                    contextMenuSection("Create");
                    if(const auto label = pasteLabel(timeline, true, true); !label.empty()) {
                        if(ImGui::MenuItem(label.c_str())) {
                            trackPaste = {true, true, track.id, pendingStartBeat};
                            ImGui::CloseCurrentPopup();
                        }
                    }
                    if(ImGui::MenuItem("New clip here")) {
                        pendingTrackId = track.id;
                        pendingClipBindingId = binding.id;
                        pendingClipLaneType = optionIndexForBinding(binding);
                        pendingClipName[0] = '\0';
                        pendingDurationBeats = timeline.beatsPerBarOf(scope(timeline));
                        pendingClipScope = {};
                        requestClipPopup = true;
                        ImGui::CloseCurrentPopup();
                    }
                    const bool canCaptureState = binding.valueType == typeid(float).name() ||
                        binding.valueType == typeid(int).name() || binding.valueType == typeid(bool).name() ||
                        binding.valueType == typeid(std::vector<float>).name() ||
                        binding.valueType == typeid(std::vector<int>).name() ||
                        binding.valueType == typeid(std::vector<bool>).name();
                    if(ImGui::MenuItem("Capture state as curve points", nullptr, false, canCaptureState)) {
                        timeline.captureStateAsCurvePoints(scope(timeline), track.id, binding.id, transportState.beatPosition);
                        ImGui::CloseCurrentPopup();
                    }
                    if(ImGui::MenuItem("What drives this target?")) {
                        inspectedTargetPath = binding.parameterPath;
                        targetInspectorOpen = true;
                    }
                    contextMenuSection("Automation");
                    // When more than one binding (possibly on other tracks)
                    // drives the same parameter, this decides how this one
                    // combines with the others -- e.g. a piano-roll gate set
                    // to Multiply onto a level curve driven by Replace.
                    if(ImGui::BeginMenu("Blend mode")) {
                        drawBlendModeOptions(timeline, track.id, binding);
                        ImGui::EndMenu();
                    }
                    if(ImGui::MenuItem("Bypass", nullptr, binding.bypass)) {
                        // Stop automating this parameter (clips stay; the value is left alone).
                        if(auto* editBinding = timeline.getBinding(scope(timeline), track.id, binding.id)) {
                            editBinding->bypass = !editBinding->bypass;
                            timeline.invalidateSchedule();
                        }
                    }
                    contextMenuSection("Remove");
                    if(ImGui::Selectable("Remove from Timeline")) {
                        removeBindingTrackId = track.id;
                        removeBindingId = binding.id;
                        requestRemoveBinding = true;
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::EndPopup();
                }
                dl->PushClipRect(ImVec2(zoneLeft, min.y), ImVec2(max.x, max.y), true);
                for(const auto& clip : track.clips) {
                    const auto* lane = rowLane(clip);
                    if(lane == nullptr) continue;
                    drawClip(clip, lane, laneMin, max);
                    const size_t sourceCount = std::count_if(clip.lanes.begin(), clip.lanes.end(), [&](const auto& source) {
                        return std::find(source.bindingIds.begin(), source.bindingIds.end(), binding.id) != source.bindingIds.end();
                    });
                    if(sourceCount > 1) {
                        const float badgeX = std::max(zoneLeft + 4.0f, laneMin.x + beatOffset(clip.startBeat) + 4.0f);
                        const std::string badge = ofToString(sourceCount) + " lanes -> this target";
                        if(rowHeight > 42.0f) dl->AddText(ImVec2(badgeX, max.y - 16.0f), IM_COL32(255, 235, 160, 255), badge.c_str());
                    }
                    if(clip.lanes.size() > 1) multiLaneClipRowSpans[clip.id].push_back({min.y, max.y});
                }
                // Where no clip plays this target, a dashed line at the value
                // playback chases there (ofxOceanodeTimelineCurveChaseSegments).
                if(timeline.isTrackAudible(track))
                    for(const auto& segment : ofxOceanodeTimelineCurveChaseSegments(track, binding.id))
                        drawCurveChaseSegment(dl, segment, laneMin.x, min.y, max.y, zoneLeft, max.x,
                                              IM_COL32(track.color.r, track.color.g, track.color.b, 170), beatOffset);
                clipDropRows.push_back({track.id, binding.id, min.y, max.y});
                currentRowBindingId = binding.id;
                for(auto clipIt = track.clips.rbegin(); clipIt != track.clips.rend(); ++clipIt) {
                    const auto* lane = rowLane(*clipIt);
                    if(lane != nullptr) handleClip(*clipIt, lane, laneMin, max);
                }
                currentRowBindingId.clear();
                if(ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
                   !clipInteractionClaimedThisFrame &&
                   hoverRect(min, max) &&
                   ImGui::GetIO().MousePos.x >= zoneLeft) {
                    emptyTrackAreaClickedThisFrame = true;
                }
                const float px = laneMin.x + beatOffset(transportState.beatPosition);
                if(px >= zoneLeft && px <= max.x) dl->AddLine(ImVec2(px, min.y), ImVec2(px, max.y), kPlayhead, 2);
                dl->PopClipRect();
                if(noteGroup == nullptr || lastGroupMember) dockEditorHere();
            }
            // Clip context menus (opened from any row's clip), once per track
            // (only with a popup open at this level, as above).
            if(ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId))
                for(const auto& clip : track.clips) drawClipMenu(clip);
            if(!multiLaneClipRowSpans.empty()) {
                const float contentOriginX = zoneLeft - timelineScrollX;
                const float rowRight = ImGui::GetWindowPos().x + contentWidth;
                for(const auto& [clipId, rowSpans] : multiLaneClipRowSpans) {
                    if(rowSpans.size() < 2) continue;
                    const auto clipIt = std::find_if(track.clips.begin(), track.clips.end(),
                        [&](const auto& c) { return c.id == clipId; });
                    if(clipIt == track.clips.end()) continue;
                    const float x1 = contentOriginX + beatOffset(clipIt->startBeat);
                    const float x2 = contentOriginX + beatOffset(clipIt->startBeat + clipIt->durationBeats);
                    if(x2 < zoneLeft || x1 > rowRight) continue;
                    const float barX = std::max(zoneLeft + 2.0f, x1 - 4.0f);
                    // One bar per group of rows on the same side of an inline clip editor.
                    for(int side = 0; side < 2; ++side) {
                        bool any = false;
                        float top = 0.0f, bottom = 0.0f;
                        for(const auto& span : rowSpans) {
                            const bool below = editorDrawn && span.first >= editorSpanScreen.second - 0.5f;
                            if(below != (side == 1)) continue;
                            top = any ? std::min(top, span.first) : span.first;
                            bottom = any ? std::max(bottom, span.second) : span.second;
                            any = true;
                        }
                        if(any) dl->AddLine(ImVec2(barX, top + 6.0f), ImVec2(barX, bottom - 6.0f), IM_COL32(255, 210, 90, 210), 2.0f);
                    }
                    for(const auto& span : rowSpans) {
                        const float midY = (span.first + span.second) * 0.5f;
                        dl->AddLine(ImVec2(barX, midY), ImVec2(barX + 4.0f, midY), IM_COL32(255, 210, 90, 210), 2.0f);
                    }
                }
            }
            // Moves a unit (a row, or a note group with its members) to an
            // insertion slot between units, by rewriting the binding order.
            auto moveUnit = [&](int from, int slot) {
                const int unitCount = static_cast<int>(rowUnits.size());
                if(from < 0 || from >= unitCount) return;
                slot = std::max(0, std::min(slot, unitCount));
                const int to = slot > from ? slot - 1 : slot;
                if(to == from) return;
                std::vector<RowUnit> order = rowUnits;
                const RowUnit moved = order[from];
                order.erase(order.begin() + from);
                order.insert(order.begin() + to, moved);
                std::vector<std::string> ids;
                for(const auto& unit : order) ids.insert(ids.end(), unit.bindingIds.begin(), unit.bindingIds.end());
                timeline.setBindingOrder(scope(timeline), track.id, ids);
            };
            if(deferredMoveUnitFrom >= 0) moveUnit(deferredMoveUnitFrom, deferredMoveUnitTo);
            if(deferredGroupAction != DeferredGroupAction::None) {
                switch(deferredGroupAction) {
                    case DeferredGroupAction::Ungroup:
                        timeline.removeNoteGroup(scope(timeline), track.id, deferredGroupId, false);
                        break;
                    case DeferredGroupAction::Remove:
                        if(editorState.clipEditorOpen && editorState.editorTrackId == track.id) editorState.clipEditorOpen = false;
                        timeline.removeNoteGroup(scope(timeline), track.id, deferredGroupId, true);
                        break;
                    case DeferredGroupAction::LeaveGroup:
                        if(const auto* group = timeline.getNoteGroup(scope(timeline), track.id, deferredGroupId)) {
                            auto roles = *group;
                            for(auto* role : {&roles.pitchBindingId, &roles.gateBindingId, &roles.velocityBindingId})
                                if(*role == deferredLeaveBindingId) role->clear();
                            timeline.setNoteGroupRoles(scope(timeline), track.id, deferredGroupId,
                                                       roles.pitchBindingId, roles.gateBindingId, roles.velocityBindingId);
                        }
                        break;
                    case DeferredGroupAction::NewClip: {
                        std::string laneId;
                        const std::string clipId = timeline.createNoteGroupClip(scope(timeline), 
                            track.id, deferredGroupId, std::string(), deferredClipBeat, timeline.beatsPerBarOf(scope(timeline)), &laneId,
                            deferredClipDrumGrid ? ofxOceanodeTimelineLaneType::DrumGrid : ofxOceanodeTimelineLaneType::PianoRoll);
                        if(!clipId.empty()) {
                            if(const auto* group = timeline.getNoteGroup(scope(timeline), track.id, deferredGroupId)) {
                                const auto members = group->members();
                                editorAnchorBindingId = members.empty() ? std::string() : members.front();
                            }
                            editorState.editorTrackId = track.id;
                            editorState.editorClipId = clipId;
                            editorState.editorLaneId = laneId;
                            editorRowScope = {};
                            editorState.clipEditorOpen = true;
                        }
                        break;
                    }
                    default: break;
                }
            }
            // Row drag: show where the row (or group) will land, apply on release.
            if(bindingDragTrackId == track.id && !track.bindings.empty()) {
                const float mouseY = ImGui::GetIO().MousePos.y;
                const int unitCount = static_cast<int>(rowUnits.size());
                auto dropSlot = [&]() {
                    int slot = 0;
                    for(const auto& unit : rowUnits) if(mouseY > (unit.top + unit.bottom) * 0.5f) ++slot;
                    return std::min(slot, unitCount);
                };
                if(ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                    if(std::abs(mouseY - bindingDragStartY) > 4.0f) bindingDragActive = true;
                    if(bindingDragActive && unitCount > 0) {
                        const int slot = dropSlot();
                        const float lineY = slot < unitCount ? rowUnits[slot].top : rowUnits.back().bottom;
                        const float left = ImGui::GetWindowPos().x;
                        dl->AddLine(ImVec2(left, lineY), ImVec2(left + contentWidth, lineY),
                                    IM_COL32(255, 210, 90, 235), 2.0f);
                        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
                    }
                } else {
                    if(bindingDragActive) {
                        int from = -1;
                        for(int i = 0; i < unitCount; ++i) {
                            const auto& ids = rowUnits[i].bindingIds;
                            if(std::find(ids.begin(), ids.end(), bindingDragId) != ids.end()) from = i;
                        }
                        moveUnit(from, dropSlot());
                    }
                    bindingDragTrackId.clear();
                    bindingDragId.clear();
                    bindingDragActive = false;
                }
            }
            ImGui::SetCursorPosY(rowY);
            if(editorOnThisTrack && !editorDrawn) {
                editorScreenTop = ImGui::GetCursorScreenPos().y;
                drawEditorSeparator(track, contentWidth, false, folderIndent, &folderLevels);
                drawLaneEditor(timeline, track, contentWidth, endBeat, transportState.beatPosition);
                editorScreenBottom = ImGui::GetCursorScreenPos().y;
                editorScreenValid = true;
                editorScreenSpans.emplace_back(editorScreenTop, editorScreenBottom);
            }
        }
        if((track.isMacroTrack() || track.isMorphTrack) && track.macroUnfolded) {
            // The timeline shown places the macro track's own clips as they are.
            RowPlacement shownTimeline;
            shownTimeline.at = {&scope(timeline), inMacroScope() ? scopes.back().container : nullptr, {}, std::string()};
            shownTimeline.from = -std::numeric_limits<double>::infinity();
            shownTimeline.to = std::numeric_limits<double>::infinity();
            shownTimeline.shown = &scope(timeline);
            drawUnfoldedRows(track, scope(timeline), {shownTimeline}, &shownTimeline, 0, folderIndent + kUnfoldedIndent, track.id, insideLevels);
            // A Macro Morphing Track's sources that are not playing at the
            // playhead: their tracks as they are kept, read-only (their
            // parameters exist only while the source plays). A double-click
            // takes the playhead to the source, where its rows are editable.
            if(track.isMorphTrack) {
                const float idleOriginX = zoneLeft - timelineScrollX;
                const float idleRight = ImGui::GetWindowPos().x + ImGui::GetWindowWidth();
                // Under an "Other tracks" folder row of their own, one step in
                // from the track: folded, they all go away together.
                const float folderTab = folderIndent + kUnfoldedIndent;
                const float tab = folderTab + kUnfoldedIndent;
                const float indent = std::min(kLabelWidth - 140.0f, tab);
                const ImVec2 mouse = ImGui::GetIO().MousePos;
                const auto idleSources = timeline.morphIdleSources(scope(timeline), track);
                // (Only the sources that have a clip on the track get rows.)
                auto placed = [&](const std::string& sourceId) {
                    return std::any_of(track.clips.begin(), track.clips.end(), [&](const auto& clip) { return clip.morphSource == sourceId; });
                };
                size_t idleCount = 0;
                for(const auto& idle : idleSources) if(placed(idle.id)) ++idleCount;
                const ImU32 othersHeader = mutedTrackColor(track.color, 0.28f, 0.5f);
                if(idleCount > 0) {
                    ImGui::SetCursorPos(ImVec2(0, ImGui::GetCursorPosY()));
                    ImGui::Dummy(ImVec2(contentWidth, kRowHeight));
                    const ImVec2 rowMin = ImGui::GetItemRectMin(), rowMax = ImGui::GetItemRectMax();
                    ImGui::SetCursorScreenPos(ImVec2(rowMin.x, rowMax.y));
                    const float folderPad = std::min(kLabelWidth - 140.0f, folderTab);
                    const ImVec2 padMax(rowMin.x + kLabelWidth, rowMax.y);
                    dl->AddRectFilled(rowMin, rowMax, mutedTrackColor(track.color, 0.08f));
                    drawGutter(dl, rowMin, rowMax.y, folderPad, insideLevels);
                    dl->AddRectFilled(ImVec2(rowMin.x + folderPad, rowMin.y), padMax, othersHeader);
                    const PadRow pad = padRow(rowMin, rowMax, folderPad);
                    drawFoldArrow(dl, ImVec2(pad.arrowX, pad.y), !track.morphOthersFolded);
                    const std::string label = "Other tracks  (" + ofToString(idleCount) + ")";
                    dl->PushClipRect(ImVec2(pad.swatchX, rowMin.y), ImVec2(pad.right, rowMax.y), true);
                    dl->AddText(ImVec2(pad.swatchX, pad.y), IM_COL32(210, 210, 210, 255), label.c_str());
                    dl->PopClipRect();
                    // Where the clips of those sources are on the track.
                    dl->PushClipRect(ImVec2(zoneLeft, rowMin.y), ImVec2(idleRight, rowMax.y), true);
                    for(const auto& clip : track.clips) {
                        if(std::none_of(idleSources.begin(), idleSources.end(), [&](const auto& idle) { return idle.id == clip.morphSource; })) continue;
                        const float x1 = idleOriginX + beatOffset(clip.startBeat);
                        const float x2 = idleOriginX + beatOffset(clip.startBeat + clip.durationBeats);
                        dl->AddRectFilled(ImVec2(x1, rowMin.y + 3.0f), ImVec2(x2, rowMax.y - 3.0f),
                                          IM_COL32(track.color.r, track.color.g, track.color.b, 40));
                    }
                    dl->PopClipRect();
                    auto foldOthers = [&](bool folded) {
                        if(auto* editTrack = timeline.getTrack(scope(timeline), track.id)) editTrack->morphOthersFolded = folded;
                    };
                    if(hoverRect(rowMin, padMax)) {
                        if(!ImGui::IsAnyItemActive())
                            ImGui::SetTooltip("The sources that are not playing at the playhead, with their tracks.\n"
                                              "Click the arrow to fold them all away.");
                        if(ImGui::IsMouseClicked(ImGuiMouseButton_Left) && mouse.x < rowMin.x + folderPad + kPadArrowSlot)
                            foldOthers(!track.morphOthersFolded);
                    }
                    // A click on the folded row's summary unfolds it.
                    if(track.morphOthersFolded && mouse.x >= zoneLeft && hoverRect(ImVec2(zoneLeft, rowMin.y), rowMax) &&
                       ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !anyClipInteractionClaimedThisFrame) {
                        anyClipInteractionClaimedThisFrame = true;
                        foldOthers(false);
                    }
                }
                // (Their rows are inside that folder: its colour down their indentation.)
                std::vector<ImU32> otherLevels = insideLevels;
                otherLevels.push_back(othersHeader);
                for(const auto& idle : idleSources) {
                    if(track.morphOthersFolded) break;
                    // Where its clips are, and the one nearest to the playhead.
                    std::vector<const ofxOceanodeTimelineClip*> sourceClips;
                    for(const auto& clip : track.clips) if(clip.morphSource == idle.id) sourceClips.push_back(&clip);
                    if(sourceClips.empty()) continue;
                    const ofxOceanodeTimelineClip* nearest = sourceClips.front();
                    for(const auto* clip : sourceClips)
                        if(std::abs(clip->startBeat - transportState.beatPosition) < std::abs(nearest->startBeat - transportState.beatPosition))
                            nearest = clip;
                    auto goToSource = [&]() {
                        anyClipInteractionClaimedThisFrame = true;
                        // (Just inside the clip, past a transition into it when there is one.)
                        ofxOceanodeTimelineMorphOverlap into;
                        const double from = morphOverlapInto(track, nearest->id, into) ? into.toBeat : nearest->startBeat;
                        seekShownTimeline(timeline, std::min(from + 1e-3, nearest->startBeat + nearest->durationBeats - 1e-3));
                    };
                    // ---- The source's own row ----
                    size_t trackCount = 0;
                    for(const auto* inner : idle.timelines)
                        for(const auto& counted : inner->tracks) if(!counted.isFolder) ++trackCount;
                    ImGui::SetCursorPos(ImVec2(0, ImGui::GetCursorPosY()));
                    ImGui::Dummy(ImVec2(contentWidth, kRowHeight));
                    {
                        const ImVec2 rowMin = ImGui::GetItemRectMin(), rowMax = ImGui::GetItemRectMax();
                        ImGui::SetCursorScreenPos(ImVec2(rowMin.x, rowMax.y));
                        const ImVec2 padMax(rowMin.x + kLabelWidth, rowMax.y);
                        dl->AddRectFilled(rowMin, rowMax, mutedTrackColor(track.color, 0.07f));
                        drawGutter(dl, rowMin, rowMax.y, indent, otherLevels);
                        dl->AddRectFilled(ImVec2(rowMin.x + indent, rowMin.y), padMax, mutedTrackColor(track.color, 0.22f, 0.5f));
                        const PadRow pad = padRow(rowMin, rowMax, indent);
                        const std::string label = idle.name + (timeline.morphSourceDirty(scope(timeline), idle.id) ? " *" : "") +
                                                  "  (" + ofToString(trackCount) + ", not playing here)";
                        dl->PushClipRect(ImVec2(pad.swatchX, rowMin.y), ImVec2(pad.right, rowMax.y), true);
                        dl->AddText(ImVec2(pad.swatchX, pad.y), IM_COL32(170, 170, 170, 255), label.c_str());
                        dl->PopClipRect();
                        // Where its clips are on the track.
                        dl->PushClipRect(ImVec2(zoneLeft, rowMin.y), ImVec2(idleRight, rowMax.y), true);
                        for(const auto* clip : sourceClips) {
                            const float x1 = idleOriginX + beatOffset(clip->startBeat);
                            const float x2 = idleOriginX + beatOffset(clip->startBeat + clip->durationBeats);
                            dl->AddRectFilled(ImVec2(x1, rowMin.y + 3.0f), ImVec2(x2, rowMax.y - 3.0f),
                                              IM_COL32(track.color.r, track.color.g, track.color.b, 40));
                        }
                        dl->PopClipRect();
                        if(hoverRect(rowMin, rowMax) && clipDragMode == ClipDragMode::None) {
                            if(!ImGui::IsAnyItemActive())
                                ImGui::SetTooltip("%s\nThis source is not playing at the playhead: its tracks are shown as they are kept.\n"
                                                  "Double-click to move the playhead onto it and edit them.", idle.name.c_str());
                            if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !anyClipInteractionClaimedThisFrame) goToSource();
                        }
                    }
                    // ---- Its tracks: their clips where the source's clips play them ----
                    const float rowIndent = std::min(kLabelWidth - 140.0f, tab + kUnfoldedIndent);
                    const double visibleFrom = beatAtOffset(zoneLeft - idleOriginX), visibleTo = beatAtOffset(idleRight - idleOriginX);
                    for(const auto* inner : idle.timelines) {
                        for(const auto& innerTrack : inner->tracks) {
                            if(innerTrack.isFolder) continue;
                            ImGui::SetCursorPos(ImVec2(0, ImGui::GetCursorPosY()));
                            ImGui::Dummy(ImVec2(contentWidth, kRowHeight));
                            const ImVec2 rowMin = ImGui::GetItemRectMin(), rowMax = ImGui::GetItemRectMax();
                            ImGui::SetCursorScreenPos(ImVec2(rowMin.x, rowMax.y));
                            const ImVec2 padMax(rowMin.x + kLabelWidth, rowMax.y);
                            dl->AddRectFilled(rowMin, rowMax, mutedTrackColor(innerTrack.color, 0.06f));
                            drawGutter(dl, rowMin, rowMax.y, rowIndent, otherLevels);
                            dl->AddRectFilled(ImVec2(rowMin.x + rowIndent, rowMin.y), padMax, mutedTrackColor(innerTrack.color, 0.18f, 0.5f));
                            const PadRow pad = padRow(rowMin, rowMax, rowIndent);
                            dl->PushClipRect(ImVec2(pad.swatchX, rowMin.y), ImVec2(pad.right, rowMax.y), true);
                            dl->AddText(ImVec2(pad.swatchX, pad.y), IM_COL32(150, 150, 150, 255), innerTrack.name.c_str());
                            dl->PopClipRect();
                            dl->PushClipRect(ImVec2(zoneLeft, rowMin.y), ImVec2(idleRight, rowMax.y), true);
                            for(const auto* clip : sourceClips)
                                for(const auto& placement : macroClipPlacements(*clip, 0.0, visibleFrom, visibleTo))
                                    for(const auto& innerClip : innerTrack.clips) {
                                        const double from = std::max(placement.from, placement.map.toTimeline(innerClip.startBeat));
                                        const double to = std::min(placement.to, placement.map.toTimeline(innerClip.startBeat + innerClip.durationBeats));
                                        if(to <= from) continue;
                                        const float x1 = idleOriginX + beatOffset(from), x2 = idleOriginX + beatOffset(to);
                                        dl->AddRectFilled(ImVec2(x1 + 1.0f, rowMin.y + 4.0f), ImVec2(x2 - 1.0f, rowMax.y - 4.0f),
                                                          IM_COL32(innerTrack.color.r, innerTrack.color.g, innerTrack.color.b,
                                                                   innerClip.muted ? 35 : 95));
                                    }
                            dl->PopClipRect();
                            if(hoverRect(rowMin, rowMax) && clipDragMode == ClipDragMode::None) {
                                if(!ImGui::IsAnyItemActive())
                                    ImGui::SetTooltip("%s, of %s\nNot playing at the playhead: shown, not editable.\n"
                                                      "Double-click to move the playhead onto this source and edit it.",
                                                      innerTrack.name.c_str(), idle.name.c_str());
                                if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !anyClipInteractionClaimedThisFrame) goToSource();
                            }
                        }
                    }
                }
            }
            // Dropping a dragged header on its rows drops it on the macro track.
            for(auto& row : trackHeaderRows)
                if(row.trackId == track.id) row.maxY = ImGui::GetCursorScreenPos().y;
        }
    }
    rememberTrackEditor();
    unfoldedSequences = unfoldedSequencesDrawn;
    // Folded away (or its macro gone): the clip editor of an unfolded row closes
    // (one opened by a gesture of this frame docks from the next one on).
    if(innerEditorOpen() && !innerEditorDocked && editorRowOpenedFrame != ImGui::GetFrameCount()) {
        editorState.clipEditorOpen = false;
        editorRowScope = {};
    }

    // With every row laid out: a header drag, the selection box, range and
    // empty clicks; then the edits the rows asked for (ofxOceanodeTimelineControllerRowEdits.inl).
    handleTrackAreaGestures(timeline, arrangement, transportState, endBeat, zoneLeft, timelineScrollX, emptyTrackAreaClickedThisFrame,
                            trackPadClickedThisFrame);
    serviceEditRequests(timeline, transportState, endBeat);

    // Clip menu actions and drags, finished here (ofxOceanodeTimelineControllerClipDrags.inl).
    serviceClipDrags(timeline, transportState, endBeat);

    // Absolute positioning is used throughout the ruler, tracks and docked
    // editor. Always finish the scrolling child with a submitted item so a
    // state change on this frame (collapse/close/delete) cannot leave ImGui's
    // final cursor position uncommitted.
    updateNativeAudioDropPreview();
    if(!editLocked) updateBrowserSampleDrag();
    if(!editLocked) drawAudioDropPreview(timeline);
    drawZoomAnchor();
    viewportLock.reset();
    if(editLocked) {
        // Nothing above took the mouse, and a press on a window nothing
        // takes drags the window: the locked area takes it, and says why.
        const ImRect area = ImGui::GetCurrentWindow()->InnerRect;
        const ImVec2 cursor = ImGui::GetCursorPos();
        ImGui::SetCursorScreenPos(area.Min);
        ImGui::InvisibleButton("##editLockedArea", ImVec2(std::max(1.0f, area.GetWidth()), std::max(1.0f, area.GetHeight())),
                               ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
        if(ImGui::IsItemActive()) ImGui::SetTooltip("Locked: unlock with the padlock in the toolbar to edit.");
        // Washed out, so it reads as locked at a glance: one translucent
        // rectangle, in a window of its own begun last so it also lies over
        // the editors' panels (windows of their own, drawn after this one's list).
        ImGui::SetCursorScreenPos(area.Min);
        if(ImGui::BeginChild("##editLockedWash", area.GetSize(), false,
                             ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar |
                             ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing))
            ImGui::GetWindowDrawList()->AddRectFilled(area.Min, area.Max, IM_COL32(26, 27, 31, 125));
        ImGui::EndChild();
        ImGui::SetCursorPos(cursor);
    }
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
    ImGui::EndChild();

    // Horizontal scrolling is manual (timelineScrollX) so the label column
    // can stay pinned (see the comment above BeginChild), which meant losing
    // ImGui's native scrollbar along with native ScrollX. This redraws an
    // equivalent scrollbar by hand, in the strip reserved below the viewport,
    // spanning only the content zone (the label column never scrolls).
    {
        const ImVec2 viewportMin = ImGui::GetItemRectMin();
        const ImVec2 viewportMax = ImGui::GetItemRectMax();
        const float trackLeft = viewportMin.x + kLabelWidth;
        const float trackRight = viewportMax.x;
        const float trackWidth = std::max(1.0f, trackRight - trackLeft);
        ImDrawList* footerDl = ImGui::GetWindowDrawList();
        const ImVec2 trackMin(trackLeft, viewportMax.y);
        const ImVec2 trackMax(trackRight, viewportMax.y + scrollbarHeight);
        footerDl->AddRectFilled(trackMin, trackMax, IM_COL32(20, 20, 20, 255));

        const float thumbWidth = maxTimelineScrollX <= 0.0f ? trackWidth
            : std::max(24.0f, trackWidth * trackWidth / (trackWidth + maxTimelineScrollX));
        const float thumbTravel = std::max(0.0f, trackWidth - thumbWidth);
        const float thumbX = trackLeft + (maxTimelineScrollX > 0.0f
            ? thumbTravel * ofClamp(timelineScrollX / maxTimelineScrollX, 0.0f, 1.0f) : 0.0f);
        const ImVec2 thumbMin(thumbX, trackMin.y + 2.0f);
        const ImVec2 thumbMax(thumbX + thumbWidth, trackMax.y - 2.0f);

        scrollbarThumb = {thumbMin.x, thumbMin.y, thumbMax.x, thumbMax.y};

        // The zoom slider: pinned under the track headers, level with the
        // scrollbar, so it never scrolls away with the tracks. It zooms around
        // the playhead while that is in view, else the view's centre. With
        // Cmd (or Ctrl), as a wheel zoom: the playhead comes to the middle of
        // the view and the zoom happens there. Its colours are the style's
        // own, like the Canvas header's zoom slider.
        {
            constexpr float kZoomSliderMargin = 4.0f;
            float sliderScale = ofClamp(pixelsPerSecond, minimumZoomScale, maximumZoomScale);
            ImGui::SetCursorScreenPos(ImVec2(viewportMin.x + kZoomSliderMargin, viewportMax.y));
            ImGui::SetNextItemWidth(std::max(1.0f, kLabelWidth - 2.0f * kZoomSliderMargin));
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                                ImVec2(0.0f, std::max(0.0f, (scrollbarHeight - ImGui::GetFontSize()) * 0.5f)));
            if(ImGui::SliderFloat("##timelineZoomSlider", &sliderScale, minimumZoomScale, maximumZoomScale, "",
                                  ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_NoInput)) {
                const bool centerPlayhead = (ImGui::GetIO().KeyCtrl || ImGui::GetIO().KeySuper) &&
                                            transportState.beatPosition > kHiddenPlayheadBeat + 1.0;
                if(centerPlayhead) {
                    timelineScrollX += playheadViewX() - visibleWidth * 0.5f;
                    zoomAt(sliderScale, playheadViewX());
                } else zoomAt(sliderScale, playheadAnchor());
            }
            ImGui::PopStyleVar();
            if(ImGui::IsItemHovered() && !ImGui::IsItemActive())
                ImGui::SetTooltip("Zoom. With Cmd/Ctrl: around the playhead, brought to the middle of the view.");
        }

        ImGui::SetCursorScreenPos(trackMin);
        ImGui::InvisibleButton("##timelineHScrollbar", ImVec2(trackWidth, scrollbarHeight));
        const bool thumbHovered = ImGui::IsItemHovered();
        const bool thumbActive = ImGui::IsItemActive();
        // A handle at each end of the thumb zooms; the middle scrolls.
        constexpr float kHandleWidth = 6.0f;
        const float mouseX = ImGui::GetIO().MousePos.x;
        const bool overThumb = hoverRect(thumbMin, thumbMax);
        const bool overStart = overThumb && mouseX < thumbMin.x + kHandleWidth;
        const bool overEnd = overThumb && mouseX > thumbMax.x - kHandleWidth;
        if(ImGui::IsItemClicked()) {
            // The scrollbar spans the timeline (or the view, when it all fits), in seconds.
            scrollbarDragSeconds = (maxTimelineScrollX + visibleWidth) / std::max(kMinPixelsPerSecond, pixelsPerSecond);
            if(overStart || overEnd) {
                scrollbarDrag = overStart ? ScrollbarDrag::Start : ScrollbarDrag::End;
                scrollbarFixedSeconds = (timelineScrollX + (overStart ? visibleWidth : 0.0f)) / pixelsPerSecond;
            } else if(overThumb) {
                scrollbarDrag = ScrollbarDrag::Body;
            } else if(maxTimelineScrollX > 0.0f) {
                // A click beside the thumb jumps it there.
                const float targetThumbX = ofClamp(mouseX - thumbWidth * 0.5f, trackLeft, trackLeft + thumbTravel);
                timelineScrollX = ofClamp((targetThumbX - trackLeft) / std::max(1.0f, thumbTravel) * maxTimelineScrollX,
                                          0.0f, maxTimelineScrollX);
            }
        }
        if(!thumbActive) scrollbarDrag = ScrollbarDrag::None;
        if(thumbActive && scrollbarDrag == ScrollbarDrag::Body && maxTimelineScrollX > 0.0f &&
           ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
            timelineScrollX = ofClamp(timelineScrollX +
                ImGui::GetIO().MouseDelta.x / std::max(1.0f, thumbTravel) * maxTimelineScrollX,
                0.0f, maxTimelineScrollX);
        }
        if(thumbActive && (scrollbarDrag == ScrollbarDrag::Start || scrollbarDrag == ScrollbarDrag::End)) {
            // The dragged end goes under the mouse; the view's other edge keeps its time.
            const double atMouse = ofClamp((mouseX - trackLeft) / trackWidth, 0.0f, 1.0f) * scrollbarDragSeconds;
            const double shown = std::max(1e-3, scrollbarDrag == ScrollbarDrag::End ? atMouse - scrollbarFixedSeconds
                                                                                     : scrollbarFixedSeconds - atMouse);
            pixelsPerSecond = ofClamp(static_cast<float>(visibleWidth / shown), minimumZoomScale, maximumZoomScale);
            timelineScrollX = std::max(0.0f, static_cast<float>(scrollbarDrag == ScrollbarDrag::End
                ? scrollbarFixedSeconds * pixelsPerSecond
                : scrollbarFixedSeconds * pixelsPerSecond - visibleWidth));
            if(pixelsPerSecond == minimumZoomScale) timelineScrollX = 0.0f;
        }
        if(overStart || overEnd || scrollbarDrag == ScrollbarDrag::Start || scrollbarDrag == ScrollbarDrag::End)
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        footerDl->AddRectFilled(thumbMin, thumbMax,
                                thumbActive ? IM_COL32(150, 150, 160, 255)
                                            : thumbHovered ? IM_COL32(120, 120, 130, 255) : IM_COL32(90, 90, 100, 255), 3.0f);
        // The handles, lit while hovered or dragged.
        auto drawHandle = [&](float x1, bool lit) {
            footerDl->AddRectFilled(ImVec2(x1, thumbMin.y), ImVec2(x1 + kHandleWidth, thumbMax.y),
                                    lit ? IM_COL32(215, 215, 225, 255) : IM_COL32(150, 150, 160, 255), 3.0f);
        };
        drawHandle(thumbMin.x, overStart || scrollbarDrag == ScrollbarDrag::Start);
        drawHandle(thumbMax.x - kHandleWidth, overEnd || scrollbarDrag == ScrollbarDrag::End);
        // FX Tracks' Effects windows (each its own window; the selected clip's draws in it).
        // They edit their track: read-only under the edit lock, as the rows are.
        {
            const ReadOnlyInputGuard readOnly(editLocked);
            std::vector<std::string> fxIds;   // (ids first: the windows edit the tracks)
            for(const auto& fxTrack : scope(timeline).tracks) if(fxTrack.isFxTrack) fxIds.push_back(fxTrack.id);
            for(const auto& fxId : fxIds) {
                std::string fxClip;
                for(const auto& [trackId, clipId] : selectedClips) if(trackId == fxId) { fxClip = clipId; break; }
                ofxOceanodeTimelineFxTrackUi::drawWindow(timeline, scope(timeline), fxId, container.get(), fxClip);
            }
        }
        drawSampleBrowserWindow();
        // The track graph, in the strip reserved under the scrollbar.
        if(channelPanelReserve > 0.0f) {
            // (It makes, replaces and removes a track's nodes: locked with the tracks.)
            const ReadOnlyInputGuard readOnly(editLocked);
            ImGui::SetCursorScreenPos(ImVec2(viewportMin.x, trackMax.y));
            if(!channelPanelTrack.empty()) drawChannelPanel(timeline, channelPanelReserve);
            else drawDialoguePanel(timeline, channelPanelReserve);
        }
    }

    serviceClipFileRequest(timeline);

    if(requestClipPopup) { ImGui::OpenPopup("New Timeline Clip"); requestClipPopup = false; }
    drawClipPopup(timeline);
    if(requestClipRenamePopup) {
        ImGui::OpenPopup("Rename Timeline Clip");
        requestClipRenamePopup = false;
    }
    drawClipRenamePopup(timeline);
    // A track or folder rename asked in this window (a double-click on its
    // pad, its menu's Rename): opened by the window itself. Left to
    // drawPendingTrackPopup alone it only opened in the window that last
    // took a canvas request, and in none before the first one.
    if(requestRenamePopup) {
        ImGui::OpenPopup(pendingNewTrackDialog ? "New Timeline Track" : "Rename Timeline Track");
        requestRenamePopup = false;
    }
    drawRenamePopup(timeline);
    drawTrackMarkerPopup(timeline);
    drawMarkerRenamePopup(timeline);
    servicePendingJump(timeline);
    drawClipImportPopup(timeline);
    drawPasteNoticePopup();
    drawClipSettingsWindow(timeline, endBeat);
    // (Drawn from drawBeforeWindows, outside this window: see the header.)
    pianoWindowEndBeat = endBeat;
    pianoWindowBeat = transportState.beatPosition;
    {
        // A Morph track's scenes are its content: locked with the clips.
        const ReadOnlyInputGuard readOnly(editLocked);
        drawMorphWindows(timeline);
    }
    finishHistoryGesture(timeline);
}

// Copy and paste, clip and MIDI files, the new-track popups.
#include "ofxOceanodeTimelineControllerPaste.inl"

// Jumps, markers and the ruler.
#include "ofxOceanodeTimelineControllerRuler.inl"

// The clip editors and their windows.
#include "ofxOceanodeTimelineControllerClipEditors.inl"

// The dialogs that make and name clips.
#include "ofxOceanodeTimelineControllerClipDialogs.inl"
#include "ofxOceanodeTimelineControllerDialogue.inl"

// A track's chances in one place (the track menu's Chance, and the roll's
// Chance tab): its phrases, its notes, and the other tracks it reads.
void ofxOceanodeTimelineController::drawTrackChance(ofxOceanodeTimelineManager& timeline, ofxOceanodeTimelineSequence& relationSequence,
                                                    const std::string& trackId) {
    namespace controls = ofxOceanodeTimelineChanceControls;
    const auto* shown = timeline.getTrack(relationSequence, trackId);
    if(shown == nullptr) return;
    auto hasNotes = [](const ofxOceanodeTimelineTrack& t) {
        return !t.noteGroups.empty() || (t.isWaveTrack && !t.clips.empty()) || std::any_of(t.clips.begin(), t.clips.end(), [](const auto& c) {
            return std::any_of(c.lanes.begin(), c.lanes.end(), [](const auto& l) { return ofxOceanodeTimelineLaneUsesNoteRoles(l.type); });
        });
    };
    // (A Drum Grid track has hits where a Piano Roll has notes; a Wave track's clips are decided whole.)
    const bool drums = std::any_of(shown->clips.begin(), shown->clips.end(), [](const auto& c) {
        return std::any_of(c.lanes.begin(), c.lanes.end(), [](const auto& l) { return l.type == ofxOceanodeTimelineLaneType::DrumGrid; });
    });
    const bool wave = shown->isWaveTrack;
    ImGui::PushID("trackChance");
    // ---- Phrases
    ImGui::SeparatorText("Phrases");
    {
        double shortest = shown->phraseMin, longest = shown->phraseMax;
        float chance = shown->phraseChance;
        int seed = shown->phraseSeed;
        bool changed = false;
        int own = longest > 0.0 ? 1 : 0;
        ImGui::SetNextItemWidth(160.0f);
        if(ImGui::Combo("A phrase is", &own, "A clip\0Its own length\0")) {
            changed = true;
            if(own == 0) { shortest = 0.0; longest = 0.0; } else { shortest = 4.0; longest = 8.0; }
        }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("What plays or rests as a whole.\nA clip: each clip of the track is a phrase.\n"
                                                     "Its own length: the timeline is cut into phrases of the track's own, whatever its clips are.");
        if(own == 1) {
            float lo = static_cast<float>(shortest), hi = static_cast<float>(longest);
            ImGui::SetNextItemWidth(160.0f);
            if(ImGui::DragFloatRange2("Length", &lo, &hi, 0.1f, 1.0f, 256.0f, "%.0f beats", "%.0f beats", ImGuiSliderFlags_AlwaysClamp)) { shortest = lo; longest = std::max(lo, hi); changed = true; }
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Each phrase's length, drawn between these (the same on both sides: every phrase that long).");
            ImGui::SetNextItemWidth(160.0f);
            if(ImGui::InputInt("Seed", &seed)) changed = true;
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("0: the lengths are drawn again in every pass. Above 0: the same cut every time.");
        }
        ImGui::SetNextItemWidth(160.0f);
        changed |= ImGui::SliderFloat("Phrase chance", &chance, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("The chance a phrase plays at all in a pass (its notes).");
        if(changed) timeline.setTrackPhrases(relationSequence, trackId, shortest, longest, chance, seed);
    }
    // ---- The knobs on the track's Macro pad
    ImGui::SeparatorText(drums ? "Hits" : "Notes");
    {
        struct Knob { const char* name; const char* label; const char* help; };
        const Knob knobs[] = {
            {controls::kChance, drums ? "Hit chance" : "Note chance", drums ? "The chance of every hit of the track (the Chance knob on its Macro pad)."
                                                                           : "The chance of every note of the track (the Chance knob on its Macro pad)."},
            {controls::kLevelChance, "Swell chance", "The chance a note's level shape moves it, and of the track's other lanes (Level Chance)."},
            {controls::kClipChance, "Clip chance", "Scales the chance of each clip; with phrases of the track's own, of each phrase (Clip Chance)."},
            {controls::kRelation, "Other tracks", "How much the other tracks below can take (the Relation knob): 0 frees the track from them."}};
        bool any = false;
        for(const auto& knob : knobs) {
            float value = 1.0f;
            if(!timeline.trackChanceControl(relationSequence, trackId, knob.name, value)) continue;
            any = true;
            ImGui::SetNextItemWidth(160.0f);
            if(ImGui::SliderFloat(knob.label, &value, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp)) timeline.setTrackChanceControl(relationSequence, trackId, knob.name, value);
            // Its knob's own menu (Add to Timeline, ...), as on the track's Macro pad.
            if(ImGui::BeginPopupContextItem((std::string("##chanceKnobMenu") + knob.name).c_str())) {
                auto* extension = container != nullptr ? container->getAutomationExtension() : nullptr;
                if(auto* parameter = timeline.trackChanceParameter(relationSequence, trackId, knob.name); parameter != nullptr && extension != nullptr)
                    extension->drawParameterMenu(*parameter);
                else ImGui::TextDisabled("Not automatable.");
                ImGui::EndPopup();
            }
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s", knob.help);
        }
        if(!any) {
            ImGui::TextDisabled("No chance knobs on this track's Macro pad");
            ofxOceanodeTimelineManager::TimelineRef ref;
            if(shown->isChannelTrack() && timeline.refOf(relationSequence, ref) && ImGui::SmallButton("Add them")) timeline.requestChanceControls(ref, trackId);
        }
    }
    // ---- The other tracks it reads
    ImGui::SeparatorText("Other tracks");
    {
        const auto& track = *shown;
                        // (Copies: a click edits the list being walked.)
        const auto relations = track.relations;
        std::vector<std::pair<std::string, std::string>> others;
        for(const auto& other : relationSequence.tracks)
            if(other.id != trackId && hasNotes(other)) others.emplace_back(other.id, other.name);
        for(int mode = 0; mode < 3; ++mode)
            if(ImGui::BeginMenu(mode == 0 ? "Avoid" : mode == 1 ? "Follow" : "Answer")) {
                if(others.empty()) ImGui::TextDisabled("No other track with notes");
                for(const auto& [id, name] : others) {
                    const auto found = std::find_if(relations.begin(), relations.end(), [&](const auto& r) { return r.trackId == id; });
                    const bool on = found != relations.end() && found->mode == mode;
                    // A tick per track: any number of them; a click on a ticked one takes it away.
                    if(ImGui::MenuItem((name + "##relation" + id).c_str(), nullptr, on)) timeline.setTrackRelation(relationSequence, trackId, id, on ? -1 : mode);
                }
                ImGui::EndMenu();
            }
        for(size_t relationIndex = 0; relationIndex < relations.size(); ++relationIndex) {
            const auto& relation = relations[relationIndex];
            const auto* other = timeline.getTrack(relationSequence, relation.trackId);
            if(other == nullptr) continue;
            // (which reading of that track this is)
            int which = 0, readings = 0;
            for(size_t n = 0; n < relations.size(); ++n)
                if(relations[n].trackId == relation.trackId) { if(n < relationIndex) ++which; ++readings; }
            ImGui::PushID(static_cast<int>(relationIndex));
            ImGui::Separator();
            ImGui::TextDisabled("%s %s", relation.mode == 1 ? "Follows" : relation.mode == 2 ? "Answers" : "Avoids", other->name.c_str());
            if(relation.mode == 2) {
                float after = static_cast<float>(relation.after);
                ImGui::SetNextItemWidth(160.0f);
                if(ImGui::DragFloat("After (beats)", &after, 0.05f, 0.05f, 64.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp)) timeline.setTrackRelationAfter(relationSequence, trackId, relation.trackId, after, which);
                if(ImGui::IsItemHovered()) ImGui::SetTooltip("An answer: this track plays where the other has just stopped.\nIt sounded this long before, and does not now.");
            }
            float amount = relation.amount, low = relation.low, high = relation.high;
            ImGui::SetNextItemWidth(160.0f);
            bool changed = ImGui::SliderFloat("Amount", &amount, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::SetNextItemWidth(160.0f);
            changed |= ImGui::DragFloatRange2("Level", &low, &high, 0.005f, 0.0f, 1.0f, "%.2f", "%.2f", ImGuiSliderFlags_AlwaysClamp);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("The other track's level that counts as silence (left) and as full (right).\nA narrow range from 0: any sound of it counts as full.");
            if(changed) timeline.setTrackRelationRange(relationSequence, trackId, relation.trackId, amount, low, high, which);
            int reads = relation.reads, acts = relation.acts;
            ImGui::SetNextItemWidth(160.0f);
            if(ImGui::Combo("Reads", &reads, "Level\0Whole phrases\0Held notes\0")) timeline.setTrackRelationReads(relationSequence, trackId, relation.trackId, reads, which);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("What counts of the other track.\nLevel: the level of its notes, as their level shape moves it.\n"
                                                         "Whole phrases: whether a phrase of it is playing there, its rests included (a phrase is a clip, or what its own Chance tab says).\n"
                                                         "Held notes: the velocity of the note held there, for as long as it lasts\n(a note whose swell stays down does not count).");
            ImGui::SetNextItemWidth(160.0f);
            if(wave) ImGui::TextDisabled("Holds back: each clip, as a whole");
            else if(drums) {
                // (a Drum Grid has no swell: a Relation on it decides each hit)
                int hitActs = acts == 1 ? 1 : 0;
                if(ImGui::Combo("Holds back", &hitActs, "Each hit\0The whole phrase\0")) timeline.setTrackRelationActs(relationSequence, trackId, relation.trackId, hitActs, which);
                if(ImGui::IsItemHovered()) ImGui::SetTooltip("What of this track it decides.\nEach hit: the hit's chance, where it starts.\n"
                                                             "The whole phrase: read once where the phrase starts; it plays or does not.");
            }
            else if(ImGui::Combo("Holds back", &acts, "Each note\0The whole phrase\0The swell\0")) timeline.setTrackRelationActs(relationSequence, trackId, relation.trackId, acts, which);
            if(!wave && !drums && ImGui::IsItemHovered()) ImGui::SetTooltip("What of this track it decides.\nEach note: the note's chance, where it starts.\n"
                                                         "The whole phrase: read once where the phrase starts; it plays or does not.\n"
                                                         "The swell: the chance of the lane's level shape; the notes sound, at their low level.\n"
                                                         "Two tracks may hold Relations with each other: each hears what the other started earlier,\nand of two that start together the higher track goes first.");
            // A track may be read more than once (its level and its held notes, say): what each
            // reading leaves is multiplied.
            bool removed = false;
            if(which == readings - 1 && readings < 3 && ImGui::SmallButton("Read it another way too")) timeline.addTrackRelationReading(relationSequence, trackId, relation.trackId);
            if(readings > 1) { ImGui::SameLine(); removed = ImGui::SmallButton("Remove this reading"); }
            if(removed) { timeline.removeTrackRelationReading(relationSequence, trackId, relation.trackId, which); ImGui::PopID(); break; }
            ImGui::PopID();
        }
    }
    ImGui::PopID();
}
