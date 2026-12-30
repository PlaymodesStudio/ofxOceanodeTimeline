// The editor's timelines: which one it shows (any canvas's, any of its
// timelines), the player bar of one that plays on its own, the timelines
// menu, and the further Timeline windows the main controller hosts.

#include "ofxOceanodeTimelineController.h"
#include "ofxOceanodeTimelineKnob.h"
#include "Nodes/ofxOceanodeNodeModel.h"
#include <cstring>
#include <unordered_set>
#include <set>
#include "Editors/ofxOceanodeTimelineLaneEditorUi.h"

#include "Managers/ofxOceanodeContainer.h"
#include "Nodes/ofxOceanodeNodeMacro.h"
#include "Managers/ofxOceanodeCustomGuiExtension.h"
#include "ofxOceanodeShared.h"
#ifdef OFXOCEANODE_USE_MIDI
#include "Managers/ofxOceanodeMidiClock.h"
#endif
#include "ofxOceanodeMenu.h"
#include "ofxOceanodeColors.h"
#include "ofxOceanodeTimelineRender.h"
#include "Timeline/ofxOceanodeTimelineHarmony.h"
#include "Editors/ofxOceanodeTimelineEditorView.h"
#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <sstream>
#include <map>
#include <set>
#include <cctype>

// Lower case, ASCII only. (ofToLower builds a std::locale on every call:
// far too slow for a name compared each frame, or a sort's comparisons.)
static inline std::string asciiLower(std::string text) {
    for(char& ch : text) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return text;
}

using TimelineRef = ofxOceanodeTimelineManager::TimelineRef;

namespace {
bool rootCanvas(const std::string& canvas) { return canvas.empty() || canvas == "Canvas" || canvas == "0"; }
bool sameRef(TimelineRef a, TimelineRef b) {
    if(rootCanvas(a.canvas)) a.canvas.clear();
    if(rootCanvas(b.canvas)) b.canvas.clear();
    return a == b;
}
const char* kQuantizeLabels[] = {"Now", "Next beat", "Next bar"};
} // namespace

ofxOceanodeTimelineController::ofxOceanodeTimelineController(std::shared_ptr<ofxOceanodeContainer> container, int window)
: ofxOceanodeBaseController("Timeline " + std::to_string(window)), container(std::move(container)), windowId(window) {}

void ofxOceanodeTimelineController::enterTimelineScope(ofxOceanodeTimelineManager& timeline, const TimelineRef& given) {
    const auto ref = ofxOceanodeTimelineManager::normalizedRef(given);
    if(ref.timeline.empty()) { showCanvas(timeline, ref.canvas); return; }
    auto* sequence = timeline.timelineFor(ref);
    if(sequence == nullptr || timeline.canvasContainer(ref.canvas) == nullptr) return;
    if(sequence == shownSequence && shownRef == ref) return; // already shown
    setShown(timeline, ref, sequence);
}

void ofxOceanodeTimelineController::setShown(ofxOceanodeTimelineManager& timeline, const TimelineRef& given,
                                             ofxOceanodeTimelineSequence* sequence) {
    const auto ref = ofxOceanodeTimelineManager::normalizedRef(given);
    shownRef = ref;
    shownSequence = sequence;
    // The breadcrumb: the macro canvases from the root down to the one shown.
    scopes.clear();
    for(size_t at = 0; !ref.canvas.empty();) {
        const size_t next = ref.canvas.find(" / ", at);
        const bool last = next == std::string::npos;
        const std::string prefix = ref.canvas.substr(0, next);
        if(auto* macro = timeline.canvasContainer(prefix))
            scopes.push_back({last ? sequence : nullptr, macro, timeline.getMacroSequenceLabel(*macro),
                              last ? ref : TimelineRef{prefix, std::string()}});
        if(last) break;
        at = next + 3;
    }
    resetEditorForScope();
}

// ---- The scope bar: which timeline this window shows ----
// One row at the top of the window, tinted by the kind of canvas the
// timeline shown belongs to: its name on a badge that opens the navigator
// (every timeline as a tree), its actions, then its player (its clock
// source). The toolbar below drives the timeline shown: its own transport,
// or the global one it is linked to.
namespace {
using ClockSource = ofxOceanodeTimelineManager::ClockSource;
enum class ScopeKind { Root, Macro };
ScopeKind scopeKindOf(const TimelineRef& ref) { return rootCanvas(ref.canvas) ? ScopeKind::Root : ScopeKind::Macro; }
ImU32 scopeColor(ScopeKind kind) {
    switch(kind) {
        case ScopeKind::Root: return IM_COL32(50, 165, 150, 255);
        case ScopeKind::Macro: return IM_COL32(160, 100, 210, 255);
    }
    return IM_COL32(120, 120, 120, 255);
}
// A timeline's colour: its own when it has one, else its kind's.
ImU32 timelineAccent(ofxOceanodeTimelineManager& timeline, const TimelineRef& ref) {
    ofColor color;
    return timeline.customTimelineColor(ref, color) ? IM_COL32(color.r, color.g, color.b, 255) : scopeColor(scopeKindOf(ref));
}
const char* clockSourceExplanation(ClockSource source) {
    switch(source) {
        case ClockSource::Global: return "Linked to the global transport: it plays, stops and seeks with it, at the global tempo,\n"
                                         "looping on its own (the global transport itself never loops).";
        case ClockSource::Free: return "Free: its own transport on the shared clock, played, stopped and seeked by itself, at its own tempo.";
        case ClockSource::Dependent: return "Relative: placed as clips in another timeline, it plays where they place it, at that\n"
                                            "timeline's tempo. Play previews it alone (never the timeline placing it).";
    }
    return "";
}
std::string scopeExplanation(ScopeKind kind, ClockSource source) {
    std::string what;
    switch(kind) {
        case ScopeKind::Root: what = "A timeline of the main canvas."; break;
        case ScopeKind::Macro: what = "A timeline of this macro, saved with the macro."; break;
    }
    return what + "\n" + clockSourceExplanation(source);
}
ImU32 withAlpha(ImU32 color, int alpha) { return (color & 0x00FFFFFF) | (static_cast<ImU32>(alpha) << 24); }
// The scope bar's name badge is this wide whatever the name, so what
// follows it on the row stays where it is from one timeline to the next.
constexpr float kScopeBadgeWidth = 160.0f;
} // namespace

// The scope bar: the shown timeline's name and its "..." menu, then (drawn by
// the caller on the same row, before endScopeBar) its transport. Returns the
// band's top; the row's style stays pushed until endScopeBar.
float ofxOceanodeTimelineController::beginScopeBar(ofxOceanodeTimelineManager& timeline) {
    const auto shown = scopeRef();
    const ScopeKind kind = scopeKindOf(shown);
    const bool exists = timeline.timelineExists(shown);
    const ClockSource source = timeline.clockSourceOf(shown);
    const ImU32 accent = timelineAccent(timeline, shown);
    // The band is filled on channel 0 once the row's height is known.
    auto* dl = ImGui::GetWindowDrawList();
    dl->ChannelsSplit(2);
    dl->ChannelsSetCurrent(1);
    ImGui::PushID("scopeBar");
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 3.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 4.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f, 3.0f));
    const float pad = 4.0f;
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + pad);
    const float top = ImGui::GetCursorScreenPos().y - pad;
    const float rowHeight = ImGui::GetFrameHeight();
    // The badge: the shown timeline's name on its colour, at a fixed width
    // (a name too long for it is shortened, and whole in the tooltip).
    // Click: the navigator, every timeline as a tree, this one marked.
    {
        const std::string fullName = exists ? timeline.timelineName(shown) : std::string("No timeline");
        const float arrow = ImGui::GetFontSize() * 0.5f;
        const ImVec2 size(kScopeBadgeWidth, rowHeight);
        // Room for the name: 7 px in from the left, 6 px before the arrow, itself 7 px in from the right.
        const std::string name = ofxOceanodeTimelineLaneEditorUi::fitText(fullName, size.x - arrow - 20.0f);
        const bool shortened = name != fullName;
        const ImVec2 textSize = ImGui::CalcTextSize(name.c_str());
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        if(ImGui::InvisibleButton("##timelinesNavigatorButton", size)) ImGui::OpenPopup("##timelinesNavigator");
        const bool hot = ImGui::IsItemHovered() || ImGui::IsPopupOpen("##timelinesNavigator");
        dl->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), accent, 3.0f);
        if(hot) dl->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), IM_COL32(255, 255, 255, 30), 3.0f);
        // Dark text, light on a dark colour picked for it.
        const ImVec4 rgb = ImGui::ColorConvertU32ToFloat4(accent);
        const bool darkAccent = rgb.x * 0.299f + rgb.y * 0.587f + rgb.z * 0.114f < 0.45f;
        const ImU32 ink = darkAccent ? IM_COL32(235, 238, 245, 255) : IM_COL32(15, 18, 24, 255);
        dl->AddText(ImVec2(pos.x + 7.0f, pos.y + (size.y - textSize.y) * 0.5f), ink, name.c_str());
        ImGui::RenderArrow(dl, ImVec2(pos.x + size.x - arrow - 7.0f, pos.y + (size.y - arrow) * 0.5f), ink, ImGuiDir_Down, 0.5f);
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("%s%s%s\nClick: every timeline, and where this one is.",
                              shortened ? fullName.c_str() : "", shortened ? "\n" : "",
                              exists ? scopeExplanation(kind, source).c_str() : "No timeline on this canvas yet: make one with the ... menu.");
        if(ImGui::BeginPopup("##timelinesNavigator")) {
            drawTimelinesTree(timeline, shown);
            ImGui::EndPopup();
        }
    }
    ImGui::SameLine(0.0f, 4.0f);
    drawTimelineActions(timeline);
    ImGui::PopID();
    return top;
}

void ofxOceanodeTimelineController::endScopeBar(ofxOceanodeTimelineManager& timeline, float top) {
    const float pad = 4.0f;
    const float rowHeight = ImGui::GetFrameHeight();
    const ImU32 accent = timelineAccent(timeline, scopeRef());
    auto* dl = ImGui::GetWindowDrawList();
    ImGui::PopStyleVar(3);
    {
        const float bottom = top + pad + rowHeight + pad;
        const float bandLeft = ImGui::GetWindowPos().x;
        const float bandRight = bandLeft + ImGui::GetWindowWidth();
        dl->ChannelsSetCurrent(0);
        dl->AddRectFilled(ImVec2(bandLeft, top), ImVec2(bandRight, bottom), IM_COL32(22, 23, 27, 255));
        dl->AddRectFilled(ImVec2(bandLeft, top), ImVec2(bandRight, bottom), withAlpha(accent, 34));
        dl->AddRectFilled(ImVec2(bandLeft, top), ImVec2(bandLeft + 4.0f, bottom), accent);
        dl->AddLine(ImVec2(bandLeft, bottom), ImVec2(bandRight, bottom), withAlpha(accent, 120), 1.0f);
        dl->ChannelsMerge();
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + pad);
    }
    drawTimelineRenamePopup(timeline);
}

void ofxOceanodeTimelineController::drawTimelineRenamePopup(ofxOceanodeTimelineManager& timeline) {
    if(requestTimelineRename) {
        ImGui::OpenPopup("Rename timeline##timelineRename");
        requestTimelineRename = false;
    }
    centerNextModal();
    if(ImGui::BeginPopupModal("Rename timeline##timelineRename", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if(ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        const bool enter = ImGui::InputText("Name##timelineRenameInput", timelineNameBuffer, sizeof(timelineNameBuffer),
                                            ImGuiInputTextFlags_EnterReturnsTrue);
        if(enter || ImGui::Button("Rename")) {
            timeline.renameTimeline(timelineRenameRef, timelineNameBuffer);
            for(auto& scope : scopes) if(sameRef(scope.ref, timelineRenameRef)) scope.label = timelineNameBuffer;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if(ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

// ---- New Timeline: its name, colour and owner, asked for every new one ----

void ofxOceanodeTimelineController::openNewTimelineDialog(ofxOceanodeTimelineManager& timeline,
                                                          const ofxOceanodeTimelineManager::NewTimelineRequest& request) {
    newTimelineRequest = request;
    if(request.duplicate) {
        newTimelineRequest.duplicateOf = ofxOceanodeTimelineManager::normalizedRef(request.duplicateOf);
        newTimelineOwners = {newTimelineRequest.duplicateOf.canvas}; // a copy stays on its canvas
    } else {
        newTimelineOwners = request.canvases.empty() ? timeline.allCanvases() : request.canvases;
    }
    for(auto& canvas : newTimelineOwners) if(rootCanvas(canvas)) canvas.clear();
    newTimelineOwnerLabels.clear();
    for(const auto& canvas : newTimelineOwners) {
        if(canvas.empty()) { newTimelineOwnerLabels.push_back("Main canvas"); continue; }
        // The macro's path, with its title when it has one of its own.
        auto* macro = timeline.canvasContainer(canvas);
        const std::string title = macro != nullptr ? timeline.getMacroSequenceLabel(*macro) : std::string();
        const auto last = canvas.rfind(" / ");
        const std::string tail = last == std::string::npos ? canvas : canvas.substr(last + 3);
        newTimelineOwnerLabels.push_back(title.empty() || title == tail ? canvas : canvas + "  (" + title + ")");
    }
    const std::string wanted = rootCanvas(request.canvas) ? std::string() : request.canvas;
    const auto at = std::find(newTimelineOwners.begin(), newTimelineOwners.end(), wanted);
    newTimelineOwner = at == newTimelineOwners.end() ? 0 : static_cast<int>(at - newTimelineOwners.begin());
    newTimelineNameEdited = false;
    newTimelineColorEdited = false;
    suggestNewTimelineDefaults(timeline);
    requestNewTimelinePopup = true;
}

void ofxOceanodeTimelineController::suggestNewTimelineDefaults(ofxOceanodeTimelineManager& timeline) {
    if(newTimelineOwners.empty()) return;
    const std::string& canvas = newTimelineOwners[newTimelineOwner];
    std::string name;
    ImU32 color = scopeColor(canvas.empty() ? ScopeKind::Root : ScopeKind::Macro);
    if(newTimelineRequest.duplicate) {
        const auto& source = newTimelineRequest.duplicateOf;
        name = timeline.timelineName(source) + " copy";
        ofColor sourceColor;
        if(timeline.customTimelineColor(source, sourceColor)) color = IM_COL32(sourceColor.r, sourceColor.g, sourceColor.b, 255);
    } else {
        name = timeline.suggestTimelineName(canvas); // what createTimeline would call it
    }
    if(!newTimelineNameEdited) std::snprintf(newTimelineName, sizeof(newTimelineName), "%s", name.c_str());
    if(!newTimelineColorEdited) {
        const ImVec4 rgb = ImGui::ColorConvertU32ToFloat4(color);
        newTimelineColor[0] = rgb.x;
        newTimelineColor[1] = rgb.y;
        newTimelineColor[2] = rgb.z;
    }
}

void ofxOceanodeTimelineController::drawNewTimelinePopup(ofxOceanodeTimelineManager& timeline) {
    ofxOceanodeTimelineManager::NewTimelineRequest request;
    if(timeline.consumeNewTimelineRequest(request)) openNewTimelineDialog(timeline, request);
    if(requestNewTimelinePopup) {
        ImGui::OpenPopup("New Timeline##newTimeline");
        requestNewTimelinePopup = false;
    }
    centerNextModal();
    if(!ImGui::BeginPopupModal("New Timeline##newTimeline", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    if(newTimelineOwners.empty()) { ImGui::CloseCurrentPopup(); ImGui::EndPopup(); return; }
    const bool duplicate = newTimelineRequest.duplicate;
    if(duplicate) ImGui::TextDisabled("A copy of %s", timeline.timelineName(newTimelineRequest.duplicateOf).c_str());
    else if(newTimelineRequest.parameter != nullptr)
        ImGui::TextDisabled("For %s: its track, clip and lane are asked next", newTimelineRequest.parameter->getName().c_str());
    const float fieldWidth = 320.0f;
    if(ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(fieldWidth);
    const bool entered = ImGui::InputText("Name##newTimelineName", newTimelineName, sizeof(newTimelineName),
                                          ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
    if(ImGui::IsItemEdited()) newTimelineNameEdited = true;
    if(ImGui::ColorEdit3("Color##newTimelineColor", newTimelineColor,
                         ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_PickerHueWheel))
        newTimelineColorEdited = true;
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Its window's scope bar is tinted with it (change it later from the timelines menu).");
    if(newTimelineColorEdited) {
        ImGui::SameLine();
        if(ImGui::SmallButton("Default##newTimelineColorDefault")) {
            newTimelineColorEdited = false;
            suggestNewTimelineDefaults(timeline);
        }
    }
    ImGui::SetNextItemWidth(fieldWidth);
    ImGui::BeginDisabled(newTimelineOwners.size() < 2);
    if(ImGui::BeginCombo("Owner##newTimelineOwner", newTimelineOwnerLabels[newTimelineOwner].c_str(), ImGuiComboFlags_HeightLarge)) {
        for(int i = 0; i < static_cast<int>(newTimelineOwners.size()); ++i) {
            if(ImGui::Selectable((newTimelineOwnerLabels[i] + "##owner" + std::to_string(i)).c_str(), i == newTimelineOwner) &&
               i != newTimelineOwner) {
                newTimelineOwner = i;
                suggestNewTimelineDefaults(timeline);
            }
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip(duplicate ? "A copy stays on the canvas of the timeline it copies."
                                    : "The canvas it belongs to: the main canvas or a macro's.\n"
                                      "A timeline drives what is inside its canvas.");
    const std::string& canvas = newTimelineOwners[newTimelineOwner];
    const bool named = newTimelineName[0] != '\0';
    const bool ownerThere = timeline.canvasContainer(canvas) != nullptr;
    if(!ownerThere) ImGui::TextColored(ImVec4(0.95f, 0.55f, 0.4f, 1.0f), "That canvas is gone.");
    ImGui::Spacing();
    ImGui::BeginDisabled(!named || !ownerThere);
    const bool create = ImGui::Button(duplicate ? "Duplicate" : "Create") || (entered && named && ownerThere);
    ImGui::EndDisabled();
    ImGui::SameLine();
    const bool cancel = ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    if(create && named && ownerThere) {
        TimelineRef made;
        if(duplicate) {
            const auto id = timeline.duplicateTimeline(newTimelineRequest.duplicateOf, newTimelineName);
            if(!id.empty()) made = {newTimelineRequest.duplicateOf.canvas, id};
        } else {
            made = timeline.addTimeline(canvas, newTimelineName);
        }
        if(!made.timeline.empty()) { // {}: not made (the canvas is gone)
            if(newTimelineColorEdited) {
                if(const auto* play = timeline.playSettings(made)) {
                    auto settings = *play;
                    settings.customColor = true;
                    settings.color = ofColor(static_cast<unsigned char>(ofClamp(newTimelineColor[0] * 255.0f, 0.0f, 255.0f)),
                                             static_cast<unsigned char>(ofClamp(newTimelineColor[1] * 255.0f, 0.0f, 255.0f)),
                                             static_cast<unsigned char>(ofClamp(newTimelineColor[2] * 255.0f, 0.0f, 255.0f)));
                    timeline.setPlaySettings(made, settings);
                }
            }
            // The parameter it was made for goes on through the same dialog
            // as on any timeline: a new track, its clip and the type of lane
            // that drives it are asked there, never assumed.
            if(auto* parameter = newTimelineRequest.parameter; parameter != nullptr && !duplicate)
                if(auto* sequence = timeline.timelineFor(made)) {
                    const std::string path = timeline.resolverFor(*sequence).pathOf(*parameter);
                    if(!path.empty())
                        timeline.requestParameterClip({made, std::string(), path,
                                                       ofxOceanodeTimelineManager::ParameterClipRequest::Kind::Clip});
                }
            // In a window of its own, brought forward: the one it was asked
            // from while that shows no timeline (a canvas's empty state), else a new one.
            const auto* asking = timeline.findTimelineWindow(newTimelineRequest.window);
            int shownIn = 0;
            if(asking != nullptr && asking->ref.timeline.empty()) {
                timeline.setTimelineWindowRef(newTimelineRequest.window, made);
                shownIn = newTimelineRequest.window;
            } else shownIn = timeline.openTimelineWindow(made);
            focusTimelineWindow(timeline, shownIn);
        }
        newTimelineRequest = {};
        ImGui::CloseCurrentPopup();
    } else if(cancel) {
        newTimelineRequest = {};
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

// ---- The timelines tree: every canvas's timelines, nested as the canvases are ----
namespace {
const char* clockSourceLabel(ClockSource source) {
    switch(source) {
        case ClockSource::Global: return "Global";
        case ClockSource::Free: return "Free";
        case ClockSource::Dependent: return "Relative";
    }
    return "";
}
std::string parentPath(const std::string& canvas) {
    const auto at = canvas.rfind(" / ");
    return at == std::string::npos ? std::string() : canvas.substr(0, at);
}
} // namespace

void ofxOceanodeTimelineController::drawTimelinesTree(ofxOceanodeTimelineManager& timeline, const TimelineRef& shown) {
    // Every timeline under its owner canvas ("" the root), each canvas under
    // the one around it: the macros between them too, so the nesting is
    // the canvases' own.
    const auto refs = timeline.allTimelines();
    std::map<std::string, std::vector<TimelineRef>> timelinesOf; // in allTimelines' order
    std::map<std::string, std::vector<std::string>> childrenOf;
    std::set<std::string> known{std::string()};
    for(const auto& ref : refs) {
        const std::string canvas = rootCanvas(ref.canvas) ? std::string() : ref.canvas;
        timelinesOf[canvas].push_back({canvas, ref.timeline});
        for(std::string at = canvas; !at.empty() && known.insert(at).second; at = parentPath(at))
            childrenOf[parentPath(at)].push_back(at);
    }
    for(auto& entry : childrenOf) std::sort(entry.second.begin(), entry.second.end());
    const auto rootState = container->getTransportState();
    auto rootTransport = container->getTransport();

    const ImGuiTableFlags tableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                       ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_PadOuterX;
    // The Nodes list's stripes rather than the theme's table colours.
    ImGui::PushStyleColor(ImGuiCol_TableRowBg, OceanodeColors::ZebraEven);
    ImGui::PushStyleColor(ImGuiCol_TableRowBgAlt, OceanodeColors::ZebraOdd);
    // The header row in the windows' title colour.
    ImGui::PushStyleColor(ImGuiCol_TableHeaderBg, ImGui::GetStyleColorVec4(ImGuiCol_TitleBg));
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(8.0f, 3.0f));
    if(!ImGui::BeginTable("##timelinesTree", 5, tableFlags)) { ImGui::PopStyleVar(); ImGui::PopStyleColor(3); return; }
    ImGui::TableSetupColumn("Timeline");
    ImGui::TableSetupColumn("Clock");
    ImGui::TableSetupColumn("BPM");
    ImGui::TableSetupColumn("Meter");
    ImGui::TableSetupColumn("Tempo from");
    ImGui::TableHeadersRow();

    const ImVec4 dim = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
    const ImVec4 playing(0.47f, 0.92f, 0.63f, 1.0f);
    bool picked = false;
    // One timeline's row: a leaf, picked with a click.
    auto timelineRow = [&](const TimelineRef& ref) {
        const ClockSource source = timeline.clockSourceOf(ref);
        const bool free = source == ClockSource::Free;
        // Linked to the global transport: its tempo and meter are the
        // global ones, on the manager (its loop is its own).
        const bool global = source == ClockSource::Global;
        const auto* play = timeline.playSettings(ref);
        auto transport = timeline.transportFor(ref);
        const bool isPlaying = transport != nullptr && transport->getState().isPlaying;
        TimelineRef host;
        const std::string hostName = source == ClockSource::Dependent && timeline.placedBy(ref, host) ? timeline.timelineName(host) : std::string();

        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAllColumns | ImGuiTreeNodeFlags_DrawLinesToNodes |
                                   ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
        if(sameRef(ref, shown)) flags |= ImGuiTreeNodeFlags_Selected;
        ImGui::TreeNodeEx(("##" + ofxOceanodeTimelineManager::timeSourceId(ref)).c_str(), flags);
        if(ImGui::IsItemClicked()) {
            enterTimelineScope(timeline, ref);
            picked = true;
        }
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s%s%s", clockSourceExplanation(source),
                              hostName.empty() ? "" : ("\nPlaced by " + hostName + ".").c_str(),
                              free && play != nullptr && play->playOnLoad ? "\nStarts on load, while its macro is active." : "");
        // Its colour, as its scope bar's, then its name.
        ImGui::SameLine(0.0f, 0.0f);
        {
            const ImU32 accent = timelineAccent(timeline, ref);
            const ImVec2 pos = ImGui::GetCursorScreenPos();
            const float height = ImGui::GetTextLineHeight();
            ImGui::Dummy(ImVec2(4.0f, height));
            ImGui::GetWindowDrawList()->AddRectFilled(pos, ImVec2(pos.x + 4.0f, pos.y + height), accent);
        }
        ImGui::SameLine(0.0f, 6.0f);
        ImGui::TextUnformatted(timeline.timelineName(ref).c_str());

        ImGui::TableSetColumnIndex(1);
        if(isPlaying) ImGui::TextColored(playing, "%s", clockSourceLabel(source));
        else if(source == ClockSource::Dependent) ImGui::TextDisabled("%s", clockSourceLabel(source));
        else ImGui::TextUnformatted(clockSourceLabel(source));

        // Tempo: the transport's now when it has one, else its own.
        ImGui::TableSetColumnIndex(2);
        float bpm = rootState.bpm;
        if(transport != nullptr) bpm = transport->getState().bpm;
        else if(play != nullptr && free) {
            if(play->bpmAutomationEnabled && !play->bpmPoints.empty()) bpm = play->bpmPoints.front().value;
            else if(play->followClockTempo) bpm = rootState.bpm * play->tempoRatio;
            else bpm = play->bpm;
        }
        ImGui::TextColored(transport != nullptr ? ImGui::GetStyleColorVec4(ImGuiCol_Text) : dim, "%.1f", bpm);

        ImGui::TableSetColumnIndex(3);
        if(global) ImGui::Text("%d/%d", timeline.getTimeSignatureNumerator(), timeline.getTimeSignatureDenominator());
        else if(play != nullptr) ImGui::Text("%d/%d", play->timeSignatureNumerator, play->timeSignatureDenominator);

        // Where its tempo comes from.
        ImGui::TableSetColumnIndex(4);
        if(global) {
            const char* sync = "Global";
            if(rootTransport != nullptr && rootTransport->hasExternalClock()) {
                sync = "External clock";
#ifdef OFXOCEANODE_USE_MIDI
                if(container->isMidiClockSyncEnabled()) sync = "MIDI Clock";
#endif
            } else if(timeline.isBpmAutomationEnabled()) {
                sync = "Global BPM lane";
            }
            ImGui::TextUnformatted(sync);
        } else if(source == ClockSource::Dependent) {
            ImGui::TextDisabled("%s", hostName.empty() ? "Its host" : hostName.c_str());
        } else if(play != nullptr) {
            ImGui::TextUnformatted(play->bpmAutomationEnabled ? "Its BPM lane" : play->followClockTempo ? "x Clock" : "Its own");
        }
    };
    // A canvas: a group row (the main canvas, or the macro's title), its
    // timelines, then the canvases inside it.
    std::function<void(const std::string&)> canvasRows = [&](const std::string& canvas) {
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        std::string label = "Main canvas";
        if(!canvas.empty()) {
            auto* macro = timeline.canvasContainer(canvas);
            const std::string parent = parentPath(canvas);
            label = macro != nullptr ? timeline.getMacroSequenceLabel(*macro)
                : parent.empty() ? canvas : canvas.substr(parent.size() + 3);
        }
        if(timelinesOf[canvas].empty()) label += "  (no timeline)";
        ImGui::PushStyleColor(ImGuiCol_Text, dim);
        const bool open = ImGui::TreeNodeEx(("##canvas " + canvas).c_str(), ImGuiTreeNodeFlags_SpanAllColumns |
                                            ImGuiTreeNodeFlags_DrawLinesToNodes | ImGuiTreeNodeFlags_DefaultOpen);
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip(canvas.empty() ? "The main canvas: its timelines, then the macros in it."
                                             : "A macro: its timelines, then the macros in it.");
        ImGui::SameLine(0.0f, 10.0f);
        ImGui::TextUnformatted(label.c_str());
        ImGui::PopStyleColor();
        if(!open) return;
        for(const auto& ref : timelinesOf[canvas]) timelineRow(ref);
        for(const auto& child : childrenOf[canvas]) canvasRows(child);
        ImGui::TreePop();
    };
    canvasRows(std::string());
    ImGui::EndTable();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(3);
    if(picked) ImGui::CloseCurrentPopup();
}

// The shown timeline's actions, behind a hamburger (three lines) button.
void ofxOceanodeTimelineController::drawTimelineActions(ofxOceanodeTimelineManager& timeline) {
    const auto shown = scopeRef();
    // A square button, its icon drawn over it: three lines, in the text colour.
    const float side = ImGui::GetFrameHeight();
    if(ImGui::Button("##timelineActions", ImVec2(side, side))) ImGui::OpenPopup("##timelineActionsMenu");
    {
        const ImVec2 min = ImGui::GetItemRectMin();
        const float lineWidth = std::round(side * 0.5f);
        const float left = std::round(min.x + (side - lineWidth) * 0.5f);
        const float gap = std::round(side * 0.2f);
        const float top = std::round(min.y + (side - 2.0f * gap) * 0.5f);
        const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text);
        auto* dl = ImGui::GetWindowDrawList();
        for(int i = 0; i < 3; ++i) {
            const float y = top + gap * i;
            dl->AddLine(ImVec2(left, y), ImVec2(left + lineWidth, y), ink, 1.0f);
        }
    }
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("New, duplicate, rename, color, playback settings, timebase, sync, delete, load a clip, open in a window, render audio");
    // The render's hooks, set whenever this toolbar is drawn: a render can be
    // started without this menu (Render Audio's window, a debug trigger).
    if(ofxOceanodeTimelineRender::menuProvider() && timeline.timelineExists(shown)) {
        auto& host = ofxOceanodeTimelineRender::host();
        std::weak_ptr<ofxOceanodeContainer> root = container;
        host.globalBeat = [root]() {
            auto locked = root.lock();
            return locked != nullptr ? locked->getTransportState().beatPosition : 0.0;
        };
        host.suspendLoops = [root, manager = &timeline](bool suspended) {
            ofxOceanodeTimelineManager::setLoopsSuspended(suspended);
            // The nodes' loop views too, before the render's first frame.
            if(root.lock() != nullptr) manager->publishLoopViews();
        };
        host.seekGlobalBeat = [root](double beat) {
            auto locked = root.lock();
            if(locked == nullptr) return;
            if(auto transport = locked->getTransport()) transport->seekToBeat(std::max(0.0, beat));
        };
    }
    if(ImGui::BeginPopup("##timelineActionsMenu")) {
        const std::string canvas = rootCanvas(shown.canvas) ? std::string() : shown.canvas;
        // Both through the New Timeline dialog (name, colour, owner), shown in this window.
        if(ImGui::MenuItem("New timeline...")) {
            ofxOceanodeTimelineManager::NewTimelineRequest request;
            request.canvas = canvas;
            request.window = windowId;
            timeline.requestNewTimeline(request);
        }
        if(ImGui::MenuItem("Duplicate this timeline...", nullptr, false, timeline.timelineExists(shown))) {
            ofxOceanodeTimelineManager::NewTimelineRequest request;
            request.canvas = canvas;
            request.duplicateOf = shown;
            request.duplicate = true;
            request.window = windowId;
            timeline.requestNewTimeline(request);
        }
        if(ImGui::MenuItem("Rename...", nullptr, false, timeline.timelineExists(shown))) {
            timelineRenameRef = shown;
            std::snprintf(timelineNameBuffer, sizeof(timelineNameBuffer), "%s", timeline.timelineName(shown).c_str());
            requestTimelineRename = true;
        }
        // The scope bar's colour for it.
        if(ImGui::BeginMenu("Color")) {
            const ImVec4 current = ImGui::ColorConvertU32ToFloat4(timelineAccent(timeline, shown));
            float rgb[3] = {current.x, current.y, current.z};
            if(ImGui::ColorPicker3("##timelineColor", rgb, ImGuiColorEditFlags_NoSidePreview))
                timeline.setTimelineColor(shown, ofColor(static_cast<unsigned char>(ofClamp(rgb[0] * 255.0f, 0.0f, 255.0f)),
                                                         static_cast<unsigned char>(ofClamp(rgb[1] * 255.0f, 0.0f, 255.0f)),
                                                         static_cast<unsigned char>(ofClamp(rgb[2] * 255.0f, 0.0f, 255.0f))));
            ofColor custom;
            if(ImGui::MenuItem("Default color", nullptr, false, timeline.customTimelineColor(shown, custom)))
                timeline.resetTimelineColor(shown);
            ImGui::EndMenu();
        }
        if(ImGui::BeginMenu("Playback settings", timeline.timelineExists(shown))) {
            drawPlayerSettings(timeline, shown);
            ImGui::EndMenu();
        }
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Loop range, time signature and quantize");
        // Settings of every timeline, not this one alone: timebase, clock
        // sync and the timestamped events' lookahead.
        if(ImGui::BeginMenu("Timebase")) {
            const bool time = timeline.getTimebase() == ofxOceanodeTimelineTimebase::Time;
            if(ImGui::MenuItem("Beats", nullptr, !time)) timeline.setTimebase(ofxOceanodeTimelineTimebase::Beats);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Tempo changes preserve musical positions.");
            if(ImGui::MenuItem("Time", nullptr, time)) timeline.setTimebase(ofxOceanodeTimelineTimebase::Time);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Manual tempo changes preserve absolute timing.");
            ImGui::EndMenu();
        }
#ifdef OFXOCEANODE_USE_MIDI
        if(auto* clockSync = container->getMidiClockSync()) {
            if(ImGui::BeginMenu("Sync")) {
                if(ImGui::IsWindowAppearing()) midiPortChoices = ofxOceanodeMidiClock::availablePorts();
                const bool midiClock = container->isMidiClockSyncEnabled();
                if(ImGui::MenuItem("Internal", nullptr, !midiClock)) container->setMidiClockSyncEnabled(false);
                if(ImGui::IsItemHovered()) ImGui::SetTooltip("Oceanode runs its own transport.");
                if(ImGui::MenuItem("MIDI Clock", nullptr, midiClock)) container->setMidiClockSyncEnabled(true);
                if(ImGui::IsItemHovered()) ImGui::SetTooltip("Follow an external MIDI clock (play/stop, song position, tempo).");
                // Status: a word, details in the tooltip.
                std::string statusText;
                std::string statusTip;
                const auto globalTransport = container->getTransport();
                if(midiClock) {
                    const auto clockStatus = clockSync->status();
                    if(clockSync->getPortName().empty()) {
                        statusText = "no port"; statusTip = "Choose a MIDI port below";
                    } else if(!clockSync->isOpen()) {
                        statusText = "offline"; statusTip = "Port not available (retrying): " + clockSync->getPortName();
                    } else if(!clockStatus.receiving) {
                        statusText = "no clock"; statusTip = "No clock arriving on " + clockSync->getPortName();
                    } else {
                        statusText = clockStatus.playing ? "play" : "stop";
                        statusTip = clockSync->getPortName() + ": " + ofToString(clockStatus.bpm, 1) + " BPM";
                    }
                    if(!clockSync->isDrivingTransport()) statusTip += "\n(another source drives the transport)";
                } else if(globalTransport != nullptr && globalTransport->hasExternalClock()) {
                    statusText = "node"; statusTip = "Transport driven by a MIDI Clock node";
                }
                if(!statusText.empty()) {
                    ImGui::TextDisabled("Status: %s", statusText.c_str());
                    if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s", statusTip.c_str());
                }
                ImGui::Separator();
                const std::string currentPort = clockSync->getPortName();
                ImGui::SetNextItemWidth(220.0f);
                if(ImGui::BeginCombo("Port", currentPort.empty() ? "None" : currentPort.c_str())) {
                    if(ImGui::Selectable("None", currentPort.empty())) container->setMidiClockSyncPort("");
                    for(const auto& port : midiPortChoices) {
                        if(ImGui::Selectable(port.c_str(), port == currentPort)) container->setMidiClockSyncPort(port);
                    }
                    ImGui::EndCombo();
                }
                bool reaper = clockSync->core().getReaperMode();
                if(ImGui::Checkbox("REAPER mode", &reaper)) clockSync->core().setReaperMode(reaper);
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("A Song Position sent just before Start is honoured\n(start from that position instead of the top).");
                bool clockOnly = clockSync->core().getClockOnly();
                if(ImGui::Checkbox("Clock only", &clockOnly)) clockSync->core().setClockOnly(clockOnly);
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("For devices that send clock but no Start/Stop:\nplay while ticks arrive, stop when they stop.");
                bool stopOnLoss = clockSync->core().getStopOnClockLoss();
                if(ImGui::Checkbox("Stop when the clock is lost", &stopOnLoss)) clockSync->core().setStopOnClockLoss(stopOnLoss);
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("When ticks stop arriving while playing (cable pulled, master gone):\non = stop after half a second, off = hold at the last position.");
                float offsetMs = clockSync->core().getOffsetMs();
                ImGui::SetNextItemWidth(120.0f);
                if(ImGui::DragFloat("Offset (ms)", &offsetMs, 0.5f, -250.0f, 250.0f, "%.1f"))
                    clockSync->core().setOffsetMs(ofClamp(offsetMs, -250.0f, 250.0f));
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("Positive runs ahead of the incoming clock (compensates output latency).");
                int tempoWindow = clockSync->core().getTempoWindow();
                ImGui::SetNextItemWidth(120.0f);
                if(ImGui::DragInt("Tempo window (ticks)", &tempoWindow, 0.2f, 2, 96))
                    clockSync->core().setTempoWindow(tempoWindow);
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("Clock ticks averaged for the tempo estimate (24 = one beat).");
                ImGui::EndMenu();
            }
        }
#endif
        {
            // The timestamped events' longest lookahead (the toolbar's clock button turns them on).
            const bool timeStamped = timeline.isSchedulingEnabled();
            ImGui::BeginDisabled(!timeStamped);
            float lookahead = static_cast<float>(timeline.getSchedulingLookaheadMs());
            ImGui::SetNextItemWidth(78.0f);
            if(ImGui::DragFloat("Longest lookahead##schedulingLookahead", &lookahead, 1.0f, 0.0f, 1000.0f, "%.0f ms"))
                timeline.setSchedulingLookaheadMs(lookahead);
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Longest lookahead window of timestamped events (now using %.0f ms).\n"
                                  "The window follows recent frame intervals (3 frames + 10 ms, at least 50 ms)\n"
                                  "up to this limit. Longer survives bigger GUI stalls; shorter leaves less\n"
                                  "already-sent content that stop, seek or edits can only correct.\n"
                                  "Used while Timestamped (the toolbar's clock button) is on.",
                                  timeline.effectiveSchedulingLookaheadMs());
            ImGui::EndDisabled();
        }
        ImGui::Separator();
        if(ImGui::MenuItem("Delete this timeline", nullptr, false, timeline.timelineExists(shown))) {
            const auto removed = shown;
            timeline.removeTimeline(removed); // its windows close with it
            showCanvas(timeline, canvas); // until then: the canvas's next timeline, or its empty state
        }
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Deletes it with its tracks and closes its windows. Clips placing it elsewhere then play nothing.");
        ImGui::Separator();
        if(ImGui::MenuItem("Load clip...", nullptr, false, timeline.timelineExists(shown))) {
            // At the shown timeline's playhead, on the one selected track if any.
            const auto shownTransport = timeline.transportFor(shown);
            double beat = (shownTransport != nullptr ? shownTransport->getState() : container->getTransportState()).beatPosition;
            if(!timeline.timelinePlayheadBeat(shown, beat)) beat = 0.0;
            clipFileRequest = ClipFileRequest::Load;
            clipFileTrackId = selectedTracks.size() == 1 ? *selectedTracks.begin() : std::string();
            clipImportBeat = snapBeat(std::max(0.0, beat));
        }
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Recall a saved clip with all its lanes and choose new parameter targets.");
        if(ImGui::MenuItem("Open in a new window", nullptr, false, timeline.timelineExists(shown))) timeline.openTimelineWindow(shown);
        // Render Audio... (an audio addon's, when one is there)
        if(ofxOceanodeTimelineRender::menuProvider() && timeline.timelineExists(shown)) {
            ofxOceanodeTimelineRenderRange range;
            range.timelineName = timeline.timelineName(shown);
            if(const auto* play = timeline.playSettings(shown)) {
                range.hasRange = play->loopEndBeat > play->loopStartBeat + 1e-6;
                range.inBeat = play->loopStartBeat;
                range.outBeat = play->loopEndBeat;
                range.beatsPerBar = play->timeSignatureNumerator * (4.0 / std::max(1, play->timeSignatureDenominator));
                // No loop range: the whole song, from the top to its last clip's end.
                if(!range.hasRange) {
                    double end = 0.0;
                    for(const auto& track : scope(timeline).tracks)
                        for(const auto& clip : track.clips) end = std::max(end, clip.startBeat + clip.durationBeats);
                    if(end > 1e-6) {
                        range.hasRange = true;
                        range.inBeat = 0.0;
                        range.outBeat = end;
                    }
                }
            }
            range.bpm = container->getTransportState().bpm;
            const auto shownTransport = timeline.transportFor(shown);
            range.onGlobalClock = shownTransport == nullptr || !shownTransport->isDerived();
            ImGui::Separator();
            ofxOceanodeTimelineRender::menuProvider()(range);
        }
        ImGui::EndPopup();
    }
}

// The menu of the toolbar's "+ Track": every type of track a timeline holds,
// and the only place one is made from. The exception is a track that needs a
// parameter or a node of the patch (automation, piano roll, instrument): the
// timeline has no picker for those, so they are made from that parameter's
// or node's menu on the canvas, and listed here greyed out to say so.
void ofxOceanodeTimelineController::drawAddTrackMenu(ofxOceanodeTimelineManager& timeline, double playheadBeat) {
    if(!ImGui::BeginPopup("##addTrackMenu")) return;
    const auto shown = scopeRef();
    if(shownSequence == nullptr || !timeline.timelineExists(shown)) {
        ImGui::TextDisabled("No timeline shown.");
        ImGui::EndPopup();
        return;
    }
    using ofxOceanodeTimelineEditorUi::contextMenuSection;
    auto& host = scope(timeline);
    const auto& constHost = static_cast<const ofxOceanodeTimelineSequence&>(host);
    // A track just made: after the selected one, then the selection itself.
    auto made = [&](const std::string& trackId) {
        if(trackId.empty()) return;
        placeNewTrack(timeline, trackId);
        selectedClips.clear();
        selectedTracks = {trackId};
    };
    auto tip = [](const char* text) {
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", text);
    };

    contextMenuSection("New track", false);
    // An instrument made for this track, with its mixer strip (channel tracks;
    // only when an audio addon builds them).
    drawInstrumentMenu(timeline, playheadBeat);
    {
        auto& harmony = scope(timeline).harmony;
        if(ImGui::MenuItem("Harmony", nullptr, harmony.shown)) {
            timeline.beginTimelineEdit(scope(timeline));
            harmony.shown = !harmony.shown;
            if(harmony.shown && harmony.keys.empty()) harmony.keys.push_back({0.0, 0, 0});
        }
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("The song's keys and chords, under the tempo lane: type or pick chords, and let\n"
                              "Global Pitch nodes follow them. One per timeline (click again to hide it).");
    }
    if(ofxOceanodeTimelineAudioGraph::provider() != nullptr) {
        // The Song mixer's other strips, as tracks.
        if(ImGui::MenuItem("Return (shared reverb)")) timeline.requestMixerTrack(scopeRef(), "return");
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("An aux return on the Song's Mixer Pro, its reverb on: every channel track\n"
                              "sends to it from the mixer pad of its track graph (Send knobs).");
        bool hasMaster = false;
        for(const auto& track : scope(timeline).tracks) if(track.mixerRole == "master") hasMaster = true;
        if(ImGui::MenuItem("Master", nullptr, false, !hasMaster)) timeline.requestMixerTrack(scopeRef(), "master");
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip(hasMaster ? "This timeline has its Master track." : "The Song's master strip as a track: its meter and level (automatable).");
    }
    // A Wave Track is made together with its first audio clip: the file is
    // chosen first (after the track loop), so cancelling leaves no empty track.
    // With an audio engine's browser (ofxOceanodeSampleBrowser.h) the file is
    // chosen there; without one, from the system's file dialog.
    if(ofxOceanodeSampleBrowser::available()) {
        if(ImGui::MenuItem("Wave track...", nullptr, sampleBrowserOpen)) sampleBrowserOpen = true;
        tip("A track of audio clips. Opens the sample browser: files on disk, Freesound and your\n"
            "Splice library, auditioned on click. Double-click a sample for a Wave track with it at\n"
            "the playhead, or drag it onto the tracks (onto a Wave track: a clip there).\n"
            "Nothing is made until a sample is chosen.");
    } else {
        if(ImGui::MenuItem("Wave track...")) {
            waveFileRequest = WaveFileRequest::NewTrack;
            waveFileRequestBeat = std::max(0.0, playheadBeat);
        }
        tip("A track of audio clips, made with a first audio file at the playhead.\n"
            "Wave tracks play on the timeline's own transport (a relative timeline's only while it previews).");
    }
    // A track whose clips play another timeline: one of this canvas or of a
    // canvas inside it, never one that plays this one.
    if(ImGui::BeginMenu("Timeline track")) {
        const std::string canvas = rootCanvas(shown.canvas) ? std::string() : shown.canvas;
        bool any = false;
        for(const auto& ref : timeline.allTimelines()) {
            const bool inside = rootCanvas(canvas) || sameRef({ref.canvas, std::string()}, {canvas, std::string()}) ||
                                ref.canvas.rfind(canvas + " / ", 0) == 0;
            if(!inside || sameRef(ref, shown) || timeline.timelineReaches(ref, shown)) continue;
            any = true;
            const std::string label = (rootCanvas(ref.canvas) ? std::string() : ref.canvas + " > ") +
                                      timeline.timelineName(ref) + "##place" + ofxOceanodeTimelineManager::timeSourceId(ref);
            if(ImGui::MenuItem(label.c_str())) {
                const auto trackId = timeline.createTimelineTrack(host, ref);
                if(!trackId.empty()) timeline.createMacroClip(host, trackId, 0.0);
                made(trackId);
            }
        }
        if(!any) ImGui::TextDisabled("No other timeline can be placed here.");
        ImGui::EndMenu();
    } else tip("A track whose clips play another timeline (of this canvas, or of a macro in it):\n"
               "place, repeat, stretch and offset them like any clip. It starts with one clip.");
    {
        // Empty: its sources are added from its own menu. One at most.
        const bool hasOne = timeline.morphTrackOf(constHost) != nullptr;
        if(ImGui::MenuItem("Macro Morphing track", nullptr, false, !hasOne)) made(timeline.createMorphTrack(host));
        tip(hasOne ? "This timeline already has a Macro Morphing Track: a timeline holds one at most."
                   : "A track whose clips each play a macro folder (a source); where two clips overlap,\n"
                     "one mixes or morphs into the other. Add its sources from the track's menu.");
    }
    {
        // Moments of the timeline, numbered in time order, that a Timeline
        // node's Go To Marker jumps to. One at most.
        const bool hasOne = ofxOceanodeTimelineManager::markerTrackOf(constHost) != nullptr;
        if(ImGui::MenuItem("Marker track", nullptr, false, !hasOne)) made(timeline.createMarkerTrack(host));
        tip(hasOne ? "This timeline already has a Marker Track: a timeline holds one at most."
                   : "A track of markers: moments with a title, a description and the colour of the\n"
                     "section they start. Numbered in time order from 0; a Timeline node pointing at\n"
                     "this timeline gets Go To Marker, which jumps to the marker of that number.");
    }
    if(ImGui::MenuItem("FX track")) made(timeline.createFxTrack(host));
    tip("Effects played in blocks on the tracks it targets (every channel track, or the ones ticked):\n"
        "add effects from its FX window (it makes their nodes and mixer strips, nothing to patch); each\n"
        "block draws one of them by the clip's chances, on the grid with the notes. Several can exist.");
    if(ImGui::MenuItem("Mute track")) made(timeline.createMuteTrack(host));
    tip("Gates that silence other tracks: while one of its blocks is on, the mixer strips of the\n"
        "tracks it targets (every channel track, or the ones ticked in its Targets) fade out,\n"
        "on the grid with the notes; returns keep ringing. Several can target different tracks.");
    {
        // Keyframes of the whole patch of this timeline's canvas. One at most.
        const bool hasOne = ofxOceanodeTimelineManager::globalTrackOf(constHost) != nullptr;
        if(ImGui::MenuItem("Global track", nullptr, false, !hasOne)) made(timeline.createGlobalTrack(host));
        tip(hasOne ? "This timeline already has a Global Track: a timeline holds one at most."
                   : "A track holding keyframes of every parameter of this timeline's canvas\n"
                     "(and the macros in it). Playback interpolates between them.");
    }

    contextMenuSection("Folder");
    if(ImGui::MenuItem("Folder")) made(timeline.createFolder(host));
    tip("An empty folder: drag tracks onto it to file them (or a track's Arrange > Move to folder).\n"
        "Its mute, solo and latency apply to everything inside.");
    {
        // In the one selected track's place, holding it (applied after the track loop).
        const auto* around = selectedTracks.size() == 1 ? constHost.findTrack(*selectedTracks.begin()) : nullptr;
        if(ImGui::MenuItem("Folder around the selected track", nullptr, false, around != nullptr)) {
            requestNewFolder = true;
            newFolderParentId = around->parentId;
            newFolderAroundTrackId = around->id;
        }
        tip(around != nullptr ? "A folder in the selected track's place, with that track inside it."
                              : "Select one track first: the folder takes its place, with the track inside it.");
    }

    contextMenuSection("Made from the canvas");
    ImGui::MenuItem("Parameter track", nullptr, false, false);
    tip("A track that drives a parameter is made from that parameter:\n"
        "right-click it on the canvas and choose Add to Timeline > New Track...");
    ImGui::MenuItem("Piano Roll or instrument track", nullptr, false, false);
    tip("Right-click a parameter on the canvas and choose Add to Timeline as Piano Roll...,\n"
        "or open an instrument node's menu and choose Add to Timeline as Instrument...");
    ImGui::EndPopup();
}

// "+ Track > Instrument": the provider's instruments (ofxOceanodeTimelineAudioGraph.h),
// in a submenu per category, or a flat list while searching. The choice is
// made at the next update; serviceCreatedChannels picks up the new track.
void ofxOceanodeTimelineController::drawInstrumentMenu(ofxOceanodeTimelineManager& timeline, double playheadBeat) {
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    const auto shown = scopeRef();
    auto* canvas = provider == nullptr ? nullptr : timeline.canvasContainer(shown.canvas);
    if(canvas == nullptr) return;
    if(!ImGui::BeginMenu("Instrument")) {
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("A synth on a track of its own, with its own mixer strip: made in this canvas's\n"
                              "Song macro, playing into the Song's Mixer Pro. A clip opens at the playhead.");
        return;
    }
    if(ImGui::IsWindowAppearing()) {
        channelFilter[0] = '\0';
        ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(220.0f);
    ImGui::InputTextWithHint("##channelFilter", "Search", channelFilter, sizeof(channelFilter));
    using Role = ofxOceanodeTimelineAudioModel::Role;
    auto matches = [](const std::string& text, const char* filter) {
        std::string a = asciiLower(text), b = asciiLower(std::string(filter));
        return a.find(b) != std::string::npos;
    };
    auto item = [&](const ofxOceanodeTimelineAudioModel& model, bool withCategory) {
        std::string label = model.label;
        if(model.role == Role::Drum) label += "  (drum)";
        if(withCategory && !model.category.empty()) label += "  - " + model.category;
        if(!ImGui::MenuItem((label + "##" + model.name).c_str())) return;
        // A colour of its own, by how many channels the timeline has.
        static const ofColor palette[] = {
            ofColor(232, 92, 82), ofColor(240, 160, 60), ofColor(222, 200, 70), ofColor(110, 196, 92),
            ofColor(60, 186, 170), ofColor(70, 150, 230), ofColor(150, 110, 220), ofColor(220, 100, 170)};
        size_t channels = 0;
        for(const auto& track : scope(timeline).tracks) if(track.isChannelTrack()) ++channels;
        timeline.requestChannel(shown, model.name, model.label, palette[channels % (sizeof(palette) / sizeof(palette[0]))],
                                std::max(0.0, playheadBeat));
    };
    bool any = false;
    const auto& models = cachedAudioModels(*canvas);
    if(channelFilter[0] != '\0') {
        for(const auto& model : models) {
            if(model.role == Role::Effect) continue;
            if(!matches(model.label, channelFilter) && !matches(model.category, channelFilter)) continue;
            any = true;
            item(model, true);
        }
    } else {
        // In the provider's order: grouped by category.
        std::string category;
        bool started = false, open = false;
        for(const auto& model : models) {
            if(model.role == Role::Effect) continue;
            any = true;
            if(!started || model.category != category) {
                if(open) ImGui::EndMenu();
                started = true;
                category = model.category;
                open = ImGui::BeginMenu(((category.empty() ? std::string("Other") : category) + "##channelCategory").c_str());
            }
            if(open) item(model, false);
        }
        if(open) ImGui::EndMenu();
    }
    if(!any) ImGui::TextDisabled(channelFilter[0] != '\0' ? "No instrument matches." : "No instruments are available.");
    ImGui::EndMenu();
}

void ofxOceanodeTimelineController::serviceCreatedChannels(ofxOceanodeTimelineManager& timeline) {
    ofxOceanodeTimelineManager::CreatedChannel created;
    while(timeline.consumeCreatedChannel(created)) {
        if(!created.error.empty()) {
            channelErrorMessage = created.error;
            requestChannelErrorPopup = true;
        }
        if(created.trackId.empty() || !(ofxOceanodeTimelineManager::normalizedRef(scopeRef()) == created.ref)) continue;
        // After the selected track, selected, its track graph shown. Its
        // empty clip waits, closed, to be opened for drawing (a channel is
        // made in the DAW's way: no editor pops up).
        placeNewTrack(timeline, created.trackId);
        selectedClips.clear();
        selectedTracks = {created.trackId};
        channelPanelOpen = true;
    }
    for(std::string error; timeline.consumeChannelError(error);) {
        channelErrorMessage = error;
        requestChannelErrorPopup = true;
    }
    if(requestChannelErrorPopup) {
        ImGui::OpenPopup("Instrument##channelError");
        requestChannelErrorPopup = false;
    }
    centerNextModal();
    if(ImGui::BeginPopupModal("Instrument##channelError", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::PushTextWrapPos(420.0f);
        ImGui::TextUnformatted(channelErrorMessage.c_str());
        ImGui::PopTextWrapPos();
        if(ImGui::Button("OK") || ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_Enter, false))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

void ofxOceanodeTimelineController::placeNewTrack(ofxOceanodeTimelineManager& timeline, const std::string& trackId) {
    auto& sequence = scope(timeline);
    // The last selected track, in the rows' order (where Paste puts tracks too).
    std::string afterId, parentId;
    for(const auto& track : sequence.tracks)
        if(track.id != trackId && selectedTracks.count(track.id) > 0) { afterId = track.id; parentId = track.parentId; }
    if(afterId.empty()) return;
    // Its place among that track's siblings: after it (after everything
    // inside it, when it is a folder).
    size_t index = 0;
    for(const auto& sibling : sequence.tracks) {
        if(sibling.id == trackId) continue;
        if(sibling.parentId == parentId) ++index;
        if(sibling.id == afterId) break;
    }
    timeline.moveTrack(sequence, trackId, parentId, index);
}

// The shown timeline's clock source as one dropdown, the first control of
// the toolbar: Free or Global, the user's choice; Relative (the model's
// Dependent) set by the app while another
// timeline places it (as clips of a timeline track, or carried along with
// its macro), shown locked until that placement goes. The toolbar below
// drives it; the rest of its playback settings (loop range, meter,
// quantize) are in the "..." menu.
void ofxOceanodeTimelineController::drawPlayerBar(ofxOceanodeTimelineManager& timeline, const TimelineRef& ref) {
    const auto* current = timeline.playSettings(ref);
    if(current == nullptr) return;
    const ClockSource source = timeline.clockSourceOf(ref);
    const bool dependent = source == ClockSource::Dependent;
    const bool free = source == ClockSource::Free;
    TimelineRef host;
    const std::string hostName = dependent ? (timeline.placedBy(ref, host) ? timeline.timelineName(host) : std::string("another timeline"))
                                           : std::string();
    static const char* const kFreeLabel = "Free";
    static const char* const kGlobalLabel = "Global";
    static const char* const kDependentLabel = "Relative";
    const std::string preview = dependent ? "Relative to " + hostName : std::string(free ? kFreeLabel : kGlobalLabel);
    // Sized to its text: the widest option, or the host's name while dependent.
    const float widest = std::max({ImGui::CalcTextSize(preview.c_str()).x, ImGui::CalcTextSize(kGlobalLabel).x,
                                   ImGui::CalcTextSize(kDependentLabel).x});
    ImGui::SetNextItemWidth(widest + ImGui::GetStyle().FramePadding.x * 2.0f + ImGui::GetFrameHeight());
    ImGui::BeginDisabled(dependent);
    const bool open = ImGui::BeginCombo("##clockSource", preview.c_str());
    if(open) {
        if(ImGui::Selectable(kFreeLabel, free)) timeline.setFree(ref, true);
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s", clockSourceExplanation(ClockSource::Free));
        if(ImGui::Selectable(kGlobalLabel, !free)) timeline.setFree(ref, false);
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s", clockSourceExplanation(ClockSource::Global));
        // Never chosen here: the app sets it while another timeline places this one.
        ImGui::Selectable(kDependentLabel, false, ImGuiSelectableFlags_Disabled);
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Set by the app, not chosen: a timeline placed in another one (as clips of a timeline\n"
                              "track, or inside a macro placed as a whole) is relative to it, and plays where its\n"
                              "clips place it, at that timeline's tempo.");
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    if(!open && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        if(dependent)
            ImGui::SetTooltip("Relative: placed as clips in %s, it plays where they place it, at that timeline's tempo.\n"
                              "The toolbar previews it alone. Remove the timeline track placing it to choose again.",
                              hostName.c_str());
        else
            ImGui::SetTooltip("Free: its own transport. The toolbar plays, stops and seeks it at its own tempo and\n"
                              "loop, alongside the global transport; nodes can follow it as a Time Source.\n"
                              "Global: linked to the global transport (its position, play state and tempo); the loop\n"
                              "stays the timeline's own (the global transport itself never loops).\n"
                              "Relative is set by the app while another timeline places this one.");
    }
    if(timeline.transportFor(ref) == nullptr) {
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("starting...");
    }
}

// The shown timeline's playback settings (loop range, meter, quantize,
// whether nodes inside follow its clips), the body of the "..." menu's
// Playback settings submenu.
void ofxOceanodeTimelineController::drawPlayerSettings(ofxOceanodeTimelineManager& timeline, const TimelineRef& ref) {
    const auto* current = timeline.playSettings(ref);
    if(current == nullptr) return;
    auto settings = *current;
    bool changed = false;
    ImGui::TextDisabled("%s", timeline.timelineName(ref).c_str());
    ImGui::Separator();
    // A macro's timeline that does not play on its own: whether the nodes
    // inside the macro follow the clips playing it.
    auto drawFollowClips = [&]() {
        if(rootCanvas(ref.canvas) || timeline.clockSourceOf(ref) == ClockSource::Free) return;
        bool follows = timeline.nodesFollowClips(ref);
        if(ImGui::Checkbox("Nodes inside follow its clips", &follows)) timeline.setNodesFollowClips(ref, follows);
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("Nodes inside the macro set to Auto (Phasor, LFO Track, Beat Transport...) follow\n"
                              "the macro clip playing this timeline: its beat, restarting with each clip and repeat,\n"
                              "at its stretched tempo. One timeline of the macro at most. Off: they follow the\n"
                              "timeline around the macro.");
    };
    // Linked to the global transport: its tempo and meter are the global
    // ones, in the toolbar; its loop is its own, like every timeline's.
    const bool ownTransport = shownOwnsTransport(timeline);
    if(!ownTransport) ImGui::TextDisabled("Its tempo and meter are the global transport's (in the toolbar).");
    if(ImGui::Checkbox("Loop", &settings.loopEnabled)) changed = true;
    if(ImGui::IsItemHovered())
        ImGui::SetTooltip(ownTransport ? "This timeline's own loop, on its own transport."
                                       : "This timeline's own loop: it wraps the global transport's position in it.\n"
                                         "The global transport itself runs on, unlooped, for everything else following it.");
    ImGui::SameLine(0.0f, 8.0f);
    ImGui::BeginDisabled(!settings.loopEnabled);
    ImGui::SetNextItemWidth(60.0f);
    if(ImGui::InputDouble("##loopStart", &settings.loopStartBeat, 0.0, 0.0, "%.3g")) changed = true;
    ImGui::SameLine(0.0f, 3.0f);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("-");
    ImGui::SameLine(0.0f, 3.0f);
    ImGui::SetNextItemWidth(60.0f);
    if(ImGui::InputDouble("##loopEnd", &settings.loopEndBeat, 0.0, 0.0, "%.3g")) changed = true;
    ImGui::SameLine(0.0f, 4.0f);
    ImGui::TextDisabled("beats");
    ImGui::EndDisabled();
    if(ownTransport) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Meter");
    ImGui::SameLine(0.0f, 8.0f);
    ImGui::SetNextItemWidth(32.0f);
    if(ImGui::DragInt("##meterNum", &settings.timeSignatureNumerator, 0.1f, 1, 64)) changed = true;
    ImGui::SameLine(0.0f, 2.0f);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("/");
    ImGui::SameLine(0.0f, 2.0f);
    ImGui::SetNextItemWidth(40.0f);
    const std::string denominator = std::to_string(settings.timeSignatureDenominator);
    if(ImGui::BeginCombo("##meterDen", denominator.c_str(), ImGuiComboFlags_NoArrowButton)) {
        for(int option : {1, 2, 4, 8, 16, 32})
            if(ImGui::Selectable(std::to_string(option).c_str(), option == settings.timeSignatureDenominator)) {
                settings.timeSignatureDenominator = option;
                changed = true;
            }
        ImGui::EndCombo();
    }
    {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Quantize");
        ImGui::SameLine(0.0f, 8.0f);
        ImGui::SetNextItemWidth(90.0f);
        if(ImGui::Combo("##quantize", &settings.quantize, kQuantizeLabels, 3)) changed = true;
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("When its Play and Stop take effect on its own transport.");
    }
    } // ownTransport: meter and quantize
    if(changed) timeline.setPlaySettings(ref, settings);
    drawFollowClips();
}

void ofxOceanodeTimelineController::drawTempoPointsPopup(ofxOceanodeTimelineManager& timeline, const TimelineRef& ref) {
    if(!ImGui::BeginPopup("##tempoPointsPopup")) return;
    const auto* current = timeline.playSettings(ref);
    if(current == nullptr) { ImGui::EndPopup(); return; }
    auto settings = *current;
    bool changed = false;
    const char* interpolations[] = {"Step", "Linear", "Log / Exp", "Sigmoid"};
    int interpolation = 1;
    for(int i = 0; i < 4; ++i) if(settings.bpmInterpolation == interpolations[i]) interpolation = i;
    ImGui::SetNextItemWidth(110.0f);
    if(ImGui::Combo("Interpolation", &interpolation, interpolations, 4)) {
        settings.bpmInterpolation = interpolations[interpolation];
        changed = true;
    }
    ImGui::TextDisabled("Beat            BPM");
    int remove = -1;
    for(size_t i = 0; i < settings.bpmPoints.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        auto& point = settings.bpmPoints[i];
        ImGui::SetNextItemWidth(90.0f);
        if(ImGui::InputDouble("##beat", &point.beat, 0.0, 0.0, "%.3g")) changed = true;
        ImGui::SameLine();
        ImGui::SetNextItemWidth(90.0f);
        if(ImGui::DragFloat("##value", &point.value, 0.1f, settings.bpmMinimum, settings.bpmMaximum, "%.1f")) changed = true;
        ImGui::SameLine();
        if(ImGui::SmallButton("x")) remove = static_cast<int>(i);
        ImGui::PopID();
    }
    if(remove >= 0) {
        settings.bpmPoints.erase(settings.bpmPoints.begin() + remove);
        changed = true;
    }
    if(ImGui::Button("Add point")) {
        const double beat = settings.bpmPoints.empty() ? 0.0 : settings.bpmPoints.back().beat +
            settings.timeSignatureNumerator * (4.0 / std::max(1, settings.timeSignatureDenominator));
        const float value = settings.bpmPoints.empty() ? settings.bpm : settings.bpmPoints.back().value;
        settings.bpmPoints.push_back({beat, value});
        changed = true;
    }
    if(changed) timeline.setPlaySettings(ref, settings);
    ImGui::EndPopup();
}

// A host's window (a MacroMixer source's) is named after it and keeps one
// id across activations, whatever its canvas is called this time.
std::string ofxOceanodeTimelineController::timelineWindowTitle(const ofxOceanodeTimelineManager& timeline,
                                                               const ofxOceanodeTimelineManager::TimelineWindow& window) const {
    const std::string name = window.ref.timeline.empty() ? std::string("no timeline") : timeline.timelineName(window.ref);
    return window.hostLabel.empty()
        ? "Timeline: " + name + "###timelineWindow" + std::to_string(window.id)
        : "Timeline: " + name + " (" + window.hostLabel + ")###timelineWindow_" + window.hostLabel + "_" + window.ref.timeline;
}

void ofxOceanodeTimelineController::focusTimelineWindow(ofxOceanodeTimelineManager& timeline, int id) {
    const auto* window = timeline.findTimelineWindow(id);
    if(window == nullptr) return;
    pendingWindowFocus = timelineWindowTitle(timeline, *window);
    pendingWindowFocusFrames = 10;
}

int ofxOceanodeTimelineController::showTimelineInWindow(ofxOceanodeTimelineManager& timeline, const TimelineRef& ref) {
    const auto* showing = timeline.windowShowing(ref);
    const int id = showing != nullptr ? showing->id : timeline.openTimelineWindow(ref);
    focusTimelineWindow(timeline, id);
    return id;
}

ofxOceanodeTimelineController& ofxOceanodeTimelineController::requestTaker(ofxOceanodeTimelineManager& timeline) {
    TimelineRef wanted;
    if(timeline.peekEditorRequest(wanted)) {
        const auto& windows = timeline.getTimelineWindows();
        if(drawnAsEditor()) requestTakerWindow = 0;
        else if(!wanted.timeline.empty()) requestTakerWindow = showTimelineInWindow(timeline, wanted);
        else if(timeline.findTimelineWindow(requestTakerWindow) == nullptr) {
            // No timeline named: the window picked last, else the first one
            // (a host's only when there is no other), else the root canvas's
            // first timeline in a new window.
            requestTakerWindow = 0;
            for(const auto& window : windows) if(window.hostLabel.empty()) { requestTakerWindow = window.id; break; }
            if(requestTakerWindow == 0 && !windows.empty()) requestTakerWindow = windows.front().id;
            if(requestTakerWindow == 0) {
                const auto roots = timeline.timelinesOfCanvas(std::string());
                if(!roots.empty()) requestTakerWindow = showTimelineInWindow(timeline, roots.front());
            }
        }
    }
    if(requestTakerWindow != 0 && timeline.findTimelineWindow(requestTakerWindow) == nullptr) requestTakerWindow = 0;
    if(requestTakerWindow == 0) return *this;
    auto& editor = windowEditors[requestTakerWindow];
    if(editor == nullptr) editor = std::make_unique<ofxOceanodeTimelineController>(container, requestTakerWindow);
    return *editor;
}

void ofxOceanodeTimelineController::drawTimelineWindows() {
    // Drawn as an editor itself (a harness): it is the one window.
    if(secondary() || container == nullptr || drawnAsEditor()) return;
    auto& timeline = container->getTimelineManager();
    // A window whose timeline is gone (deleted with its macro, missing from
    // a loaded preset) closes; a host's is its host's to close.
    for(const auto& window : std::vector<ofxOceanodeTimelineManager::TimelineWindow>(timeline.getTimelineWindows()))
        if(window.hostLabel.empty() && !window.ref.timeline.empty() && !timeline.timelineExists(window.ref))
            timeline.closeTimelineWindow(window.id);
    const auto windows = timeline.getTimelineWindows(); // closing one edits the list
    for(auto it = windowEditors.begin(); it != windowEditors.end();) {
        const bool listed = std::any_of(windows.begin(), windows.end(), [&](const auto& window) { return window.id == it->first; });
        it = listed ? std::next(it) : windowEditors.erase(it);
    }
    // A new window docks with the timeline windows already there, else
    // where the controllers go.
    ImGuiID dock = 0;
    for(const auto& window : windows) {
        const auto* drawn = ImGui::FindWindowByName(timelineWindowTitle(timeline, window).c_str());
        if(drawn != nullptr && drawn->DockId != 0) { dock = drawn->DockId; break; }
    }
    if(dock == 0) dock = ofxOceanodeShared::getLeftNodeID();
    for(const auto& window : windows) {
        auto& editor = windowEditors[window.id];
        if(editor == nullptr) editor = std::make_unique<ofxOceanodeTimelineController>(container, window.id);
        const std::string title = timelineWindowTitle(timeline, window);
        bool open = true;
        if(dock != 0) ImGui::SetNextWindowDockID(dock, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(900.0f, 420.0f), ImGuiCond_FirstUseEver);
        if(ImGui::Begin(title.c_str(), &open, ImGuiWindowFlags_NoFocusOnAppearing)) {
            // Its own zoom and scroll (saved with it): what the editors read
            // while it draws. Found again by id afterwards: drawing may open
            // or close windows, which moves the list's entries.
            // Its Edge tool too: the window's entry keeps it (so a
            // preset load sets it), the editor edits its copy while drawing.
            if(auto* entry = timeline.findTimelineWindow(window.id)) {
                std::swap(timeline.getViewState(), entry->view);
                editor->endEditTool = static_cast<int>(entry->rightEdgeTool);
            }
            editor->draw();
            if(auto* entry = timeline.findTimelineWindow(window.id)) {
                std::swap(timeline.getViewState(), entry->view);
                entry->rightEdgeTool = static_cast<ofxOceanodeTimelineEndEdit>(editor->endEditTool);
            }
        }
        ImGui::End();
        if(!open) timeline.closeTimelineWindow(window.id);
    }
}

void ofxOceanodeTimelineController::drawPopups() {
    if(secondary() || container == nullptr) return;
    // Every new timeline: the canvas, parameter and timelines menus.
    drawNewTimelinePopup(container->getTimelineManager());
    // Nodes pasted from another preset, with the timelines that drove them.
    drawClipboardPastePopup(container->getTimelineManager());
}

void ofxOceanodeTimelineController::drawClipboardPastePopup(ofxOceanodeTimelineManager& timeline) {
    if(timeline.consumeClipboardPasteRequest(clipboardPaste)) requestClipboardPastePopup = true;
    const char* title = "Paste Timeline?##clipboardTimeline";
    if(requestClipboardPastePopup) {
        ImGui::OpenPopup(title);
        requestClipboardPastePopup = false;
    }
    centerNextModal();
    if(!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    const bool several = clipboardPaste.names.size() > 1;
    ImGui::TextUnformatted(several ? "The pasted nodes were automated by these timelines:"
                                   : "The pasted nodes were automated by this timeline:");
    for(const auto& name : clipboardPaste.names) ImGui::BulletText("%s", name.c_str());
    ImGui::Spacing();
    ImGui::TextDisabled("%s", several ? "Paste them too? Each becomes a new timeline on this canvas,"
                                      : "Paste it too? It becomes a new timeline on this canvas,");
    ImGui::TextDisabled("with the %d track%s driving the pasted nodes.", clipboardPaste.tracks,
                        clipboardPaste.tracks == 1 ? "" : "s");
    ImGui::Spacing();
    const bool paste = ImGui::Button(several ? "Paste Timelines" : "Paste Timeline") ||
                       ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);
    ImGui::SameLine();
    const bool skip = ImGui::Button("Nodes Only") || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    if(paste) {
        // Each in a window of its own, the first brought forward.
        const auto made = timeline.pasteClipboardAutomation(clipboardPaste);
        for(auto ref = made.rbegin(); ref != made.rend(); ++ref) {
            const int shownIn = timeline.openTimelineWindow(*ref);
            if(std::next(ref) == made.rend()) focusTimelineWindow(timeline, shownIn);
        }
    }
    if(paste || skip) {
        clipboardPaste = {};
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void ofxOceanodeTimelineController::drawWindowMenuItems() {
    if(secondary() || container == nullptr) return;
    auto& timeline = container->getTimelineManager();
    ofxOceanodeMenu::section("Timelines");
    const auto refs = timeline.allTimelines();
    if(refs.empty()) {
        ImGui::TextDisabled("No timeline yet (New Timeline, in a canvas's right-click menu).");
        return;
    }
    for(const auto& ref : refs) {
        const std::string label = (rootCanvas(ref.canvas) ? std::string() : ref.canvas + " > ") + timeline.timelineName(ref) +
                                  "##timelineWindow" + ofxOceanodeTimelineManager::timeSourceId(ref);
        const bool open = timeline.windowShowing(ref) != nullptr;
        if(ImGui::MenuItem(label.c_str(), nullptr, open)) {
            if(!open) showTimelineInWindow(timeline, ref);
            else // its windows close (a host's, a MacroMixer's, stays its host's)
                for(const auto& window : std::vector<ofxOceanodeTimelineManager::TimelineWindow>(timeline.getTimelineWindows()))
                    if(window.hostLabel.empty() && sameRef(window.ref, ref)) timeline.closeTimelineWindow(window.id);
        }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Ticked: shown in a window. Untick to close its windows; the timeline stays.");
    }
}

void ofxOceanodeTimelineController::seekShownTimeline(ofxOceanodeTimelineManager& timeline, double beat) {
    const auto shown = scopeRef();
    if(timeline.transportFor(shown) != nullptr) { timeline.seekTimeline(shown, beat); return; }
    if(auto transport = container->getTransport()) transport->seekToBeat(beat);
}

bool ofxOceanodeTimelineController::shownOwnsTransport(const ofxOceanodeTimelineManager& timeline) const {
    const auto transport = timeline.transportFor(scopeRef());
    return transport != nullptr && transport->isDerived();
}

// The shown timeline's own loop, whatever its clock source (none shown: off).
bool ofxOceanodeTimelineController::shownLoop(const ofxOceanodeTimelineManager& timeline, double& startBeat, double& endBeat) const {
    const auto& play = scope(timeline).play;
    startBeat = play.loopStartBeat;
    endBeat = play.loopEndBeat;
    return play.loopEnabled;
}

// Sets the range and turns the loop on.
void ofxOceanodeTimelineController::setShownLoop(ofxOceanodeTimelineManager& timeline, double startBeat, double endBeat) {
    const auto* current = timeline.playSettings(scopeRef());
    if(current == nullptr) return;
    auto settings = *current;
    settings.loopEnabled = true;
    settings.loopStartBeat = startBeat;
    settings.loopEndBeat = endBeat;
    timeline.setPlaySettings(scopeRef(), settings);
}

const std::vector<ofxOceanodeTimelineCurvePoint>* ofxOceanodeTimelineController::shownBpmLane(
        const ofxOceanodeTimelineManager& timeline) const {
    auto& mutableTimeline = const_cast<ofxOceanodeTimelineManager&>(timeline);
    switch(mutableTimeline.clockSourceOf(scopeRef())) {
        case ClockSource::Global: return &timeline.getBpmAutomationPoints();
        case ClockSource::Free: return &scope(timeline).play.bpmPoints;
        case ClockSource::Dependent: return nullptr;
    }
    return nullptr;
}

ofxOceanodeTimelineTempoLane ofxOceanodeTimelineController::shownBpmLaneTarget(ofxOceanodeTimelineManager& timeline) {
    ofxOceanodeTimelineTempoLane lane;
    const auto shown = scopeRef();
    const ClockSource source = timeline.clockSourceOf(shown);
    if(source == ClockSource::Dependent || !timeline.timelineExists(shown)) return lane;
    if(source == ClockSource::Global) {
        // The global tempo lane, on the manager: it drives the global transport.
        lane.points = &timeline.getBpmAutomationPoints();
        lane.tensions = &timeline.getBpmCurveTensions();
        lane.visible = &timeline.bpmLaneVisibleRef();
        lane.collapsed = timeline.isBpmLaneCollapsed();
        lane.enabled = timeline.isBpmAutomationEnabled();
        lane.minimum = timeline.getBpmMinimum();
        lane.maximum = timeline.getBpmMaximum();
        lane.interpolation = timeline.getBpmInterpolation();
        lane.manualBpm = container->getRootTransport() != nullptr ? container->getRootTransport()->getState().bpm : 120.0f;
        // The loop drawn over it: the shown timeline's own.
        const auto& shownPlay = scope(timeline).play;
        lane.loopEnabled = shownPlay.loopEnabled;
        lane.loopStartBeat = shownPlay.loopStartBeat;
        lane.loopEndBeat = shownPlay.loopEndBeat;
        lane.beatsPerBar = timeline.getBeatsPerBar();
        auto* manager = &timeline;
        auto host = container;
        lane.setCollapsed = [manager](bool collapsed) { manager->setBpmLaneCollapsed(collapsed); };
        lane.setEnabled = [manager](bool enabled) { manager->setBpmAutomationEnabled(enabled); };
        lane.setRange = [manager](float minimum, float maximum) { manager->setBpmRange(minimum, maximum); };
        lane.setInterpolation = [manager](const std::string& interpolation) { manager->setBpmInterpolation(interpolation); };
        lane.setManualBpm = [host](float bpm) { if(host != nullptr) host->setBpm(bpm); };
        return lane;
    }
    // A free timeline's own lane, in its play settings (its engine follows them).
    auto* sequence = timeline.timelineFor(shown);
    if(sequence == nullptr) return lane;
    auto& play = sequence->play;
    lane.points = &play.bpmPoints;
    lane.tensions = &play.bpmTensions;
    lane.visible = &play.bpmLaneVisible;
    lane.collapsed = play.bpmLaneCollapsed;
    lane.enabled = play.bpmAutomationEnabled;
    lane.minimum = play.bpmMinimum;
    lane.maximum = play.bpmMaximum;
    lane.interpolation = play.bpmInterpolation;
    lane.manualBpm = play.bpm;
    lane.loopEnabled = play.loopEnabled;
    lane.loopStartBeat = play.loopStartBeat;
    lane.loopEndBeat = play.loopEndBeat;
    lane.beatsPerBar = play.timeSignatureNumerator * (4.0 / std::max(1, play.timeSignatureDenominator));
    auto* manager = &timeline;
    auto edit = [manager, shown](auto&& change) {
        if(const auto* current = manager->playSettings(shown)) {
            auto settings = *current;
            change(settings);
            manager->setPlaySettings(shown, settings);
        }
    };
    lane.setCollapsed = [edit](bool collapsed) { edit([&](auto& settings) { settings.bpmLaneCollapsed = collapsed; }); };
    lane.setEnabled = [edit](bool enabled) {
        edit([&](auto& settings) {
            settings.bpmAutomationEnabled = enabled;
            if(enabled && settings.bpmPoints.empty()) settings.bpmPoints.push_back({0.0, settings.bpm});
        });
    };
    lane.setRange = [edit](float minimum, float maximum) {
        edit([&](auto& settings) { settings.bpmMinimum = minimum; settings.bpmMaximum = std::max(minimum + 1.0f, maximum); });
    };
    lane.setInterpolation = [edit](const std::string& interpolation) { edit([&](auto& settings) { settings.bpmInterpolation = interpolation; }); };
    lane.setManualBpm = [edit](float bpm) { edit([&](auto& settings) { settings.bpm = bpm; }); };
    return lane;
}

void ofxOceanodeTimelineController::drawEmptyState(ofxOceanodeTimelineManager& timeline) {
    const auto shown = scopeRef();
    const std::string canvas = rootCanvas(shown.canvas) ? std::string() : shown.canvas;
    ImGui::Dummy(ImVec2(0.0f, 24.0f));
    ImGui::Indent(24.0f);
    ImGui::TextUnformatted(canvas.empty() ? "No timeline on the main canvas." : "No timeline on this macro's canvas.");
    ImGui::TextDisabled("Make one here, from the canvas's right-click menu (New Timeline), or from a parameter's\n"
                        "right-click menu (Add to Timeline > New Timeline...). A canvas can have any number;\n"
                        "each opens in a window of its own (the Window menu lists them).");
    ImGui::Spacing();
    if(ImGui::Button("New timeline...")) {
        ofxOceanodeTimelineManager::NewTimelineRequest request;
        request.canvas = canvas;
        request.window = windowId;
        timeline.requestNewTimeline(request);
    }
    ImGui::Unindent(24.0f);
}

void ofxOceanodeTimelineController::requestPlacedScope(ofxOceanodeTimelineManager& timeline, const ofxOceanodeTimelineTrack& track) {
    auto* placed = timeline.placedTimeline(scope(timeline), track);
    if(placed == nullptr || !timeline.refOf(*placed, pendingScope)) return;
    pendingScopeRequested = true;
}

// ---- Track graph (channel tracks; docs/daw-channels-plan.md) ----

const std::vector<ofxOceanodeTimelineAudioModel>& ofxOceanodeTimelineController::cachedAudioModels(ofxOceanodeContainer& canvas) {
    // Built again only when a list opens after half a minute closed (new
    // SynthDefs or macros by then), never on every opening: building it
    // walks every SynthDef and library macro.
    const int frame = ImGui::GetFrameCount();
    const float now = ofGetElapsedTimef();
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    if(provider != nullptr && (audioModelsCache.empty() || (frame - audioModelsFrame > 1 && now - audioModelsBuilt > 30.0f))) {
        audioModelsCache = provider->audioModels(canvas);
        audioModelsBuilt = now;
    }
    audioModelsFrame = frame;
    return audioModelsCache;
}

ofxOceanodeNodeModel* ofxOceanodeTimelineController::trackInstrumentNode(ofxOceanodeTimelineManager& timeline,
                                                                         const ofxOceanodeTimelineTrack& track) const {
    // (Asked by each track's meter, the panel and the menu: once a frame.)
    auto& self = const_cast<ofxOceanodeTimelineController&>(*this);
    const int frame = ImGui::GetCurrentContext() != nullptr ? ImGui::GetFrameCount() : -2;
    if(frame != instrumentNodesFrame) { self.instrumentNodesThisFrame.clear(); self.instrumentNodesFrame = frame; }
    const std::string key = std::to_string(reinterpret_cast<uintptr_t>(&track)) + track.id;
    if(const auto known = instrumentNodesThisFrame.find(key); known != instrumentNodesThisFrame.end()) return known->second;
    auto& memo = self.instrumentNodesThisFrame[key];
    memo = nullptr;
    if(auto* node = timeline.channelNode(track)) return memo = node;
    if(container == nullptr) return nullptr;
    for(const auto& group : track.noteGroups) {
        for(const auto* id : {&group.gateBindingId, &group.pitchBindingId}) {
            if(id->empty()) continue;
            for(const auto& binding : track.bindings) {
                if(binding.id != *id || binding.parameterPath.empty()) continue;
                if(auto* parameter = container->findTimelineParameter(binding.parameterPath))
                    if(auto* node = parameter->getNodeModel()) return memo = node;
            }
        }
    }
    return nullptr;
}

namespace {
// What a pad shows of a node: numbers, switches and lists a hand sets. Not
// audio ports, outputs, read-only values, nor the note inputs the timeline plays.
bool padParameter(ofxOceanodeAbstractParameter& parameter) {
    const auto flags = parameter.getFlags();
    if(flags & ofxOceanodeParameterFlags_ReadOnly) return false;
    if((flags & ofxOceanodeParameterFlags_DisableInConnection) && !(flags & ofxOceanodeParameterFlags_DisableOutConnection))
        return false; // an output
    const std::string type = parameter.valueType();
    if(type != typeid(float).name() && type != typeid(int).name() && type != typeid(bool).name() &&
       type != typeid(std::vector<float>).name() && type != typeid(std::vector<int>).name()) return false;
    static const std::set<std::string> notes = {"pitch", "gate", "velocity", "vel", "note", "midinote", "n chan", "on"};
    return notes.count(asciiLower(parameter.getName())) == 0;
}

// A search field and the provider's models, grouped by category (a flat,
// filtered list while searching): instruments, or effects. pick() is told
// which was chosen.
void pickAudioModel(const std::vector<ofxOceanodeTimelineAudioModel>& models, char* filterText, size_t filterSize,
                    bool effects, const std::function<void(const ofxOceanodeTimelineAudioModel&)>& pick) {
    using Role = ofxOceanodeTimelineAudioModel::Role;
    if(ImGui::IsWindowAppearing()) {
        filterText[0] = '\0';
        ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(220.0f);
    ImGui::InputTextWithHint("##modelFilter", effects ? "Search effects" : "Search", filterText, filterSize);
    const std::string filter = asciiLower(std::string(filterText));
    auto wanted = [&](const ofxOceanodeTimelineAudioModel& model) { return (model.role == Role::Effect) == effects; };
    auto item = [&](const ofxOceanodeTimelineAudioModel& model, bool withCategory) {
        std::string label = model.label;
        if(model.role == Role::Drum) label += "  (drum)";
        if(withCategory && !model.category.empty()) label += "  - " + model.category;
        if(ImGui::MenuItem((label + "##" + model.name).c_str())) pick(model);
    };
    bool any = false;
    if(!filter.empty()) {
        for(const auto& model : models) {
            if(!wanted(model)) continue;
            if(asciiLower(model.label).find(filter) == std::string::npos &&
               asciiLower(model.category).find(filter) == std::string::npos) continue;
            any = true;
            item(model, true);
        }
    } else {
        std::string category;
        bool started = false, open = false;
        for(const auto& model : models) {
            if(!wanted(model)) continue;
            any = true;
            if(!started || model.category != category) {
                if(open) ImGui::EndMenu();
                started = true;
                category = model.category;
                open = ImGui::BeginMenu(((category.empty() ? std::string("Other") : category) + "##modelCategory").c_str());
            }
            if(open) item(model, false);
        }
        if(open) ImGui::EndMenu();
    }
    if(!any) ImGui::TextDisabled(filter.empty() ? (effects ? "No effects are available." : "No instruments are available.")
                                                : (effects ? "No effect matches." : "No instrument matches."));
}

std::string padValueText(float value, float range, bool integer) {
    char text[32];
    if(integer) std::snprintf(text, sizeof(text), "%d", static_cast<int>(std::round(value)));
    else if(std::abs(range) >= 100.0f) std::snprintf(text, sizeof(text), "%.0f", value);
    else if(std::abs(range) >= 10.0f) std::snprintf(text, sizeof(text), "%.1f", value);
    else std::snprintf(text, sizeof(text), "%.2f", value);
    return text;
}
}

namespace {
// A macro's custom GUI (the optional custom GUI addon's panels inside it), as
// the canvas's "Show Custom GUI" offers it: a "GUI" button beside the pad's
// name (one panel: it toggles; several: a list), and items for its menu.
ofxOceanodeCustomGuiExtension* customGuiOf(ofxOceanodeNodeModel* node) {
    auto* macro = dynamic_cast<ofxOceanodeNodeMacro*>(node);
    auto inner = macro == nullptr ? nullptr : macro->getContainer();
    auto* gui = inner == nullptr ? nullptr : inner->getCustomGuiExtension();
    return gui != nullptr && !gui->panelWindows().empty() ? gui : nullptr;
}
void customGuiButton(ofxOceanodeNodeModel* node) {
    auto* gui = customGuiOf(node);
    if(gui == nullptr) return;
    const auto panels = gui->panelWindows();
    const bool anyOpen = std::any_of(panels.begin(), panels.end(), [](const auto& panel) { return panel.open; });
    ImGui::SameLine();
    if(anyOpen) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    const bool clicked = ImGui::SmallButton("GUI##customGui");
    if(anyOpen) ImGui::PopStyleColor();
    if(ImGui::IsItemHovered())
        ImGui::SetTooltip(panels.size() == 1 ? (panels.front().open ? "Hide its custom GUI" : "Show its custom GUI")
                                             : "Its custom GUI panels");
    if(clicked) {
        if(panels.size() == 1) gui->setPanelOpen(panels.front().id, !panels.front().open);
        else ImGui::OpenPopup("##customGuiPanels");
    }
    if(ImGui::BeginPopup("##customGuiPanels")) {
        for(const auto& panel : gui->panelWindows())
            if(ImGui::MenuItem(panel.name.c_str(), nullptr, panel.open)) gui->setPanelOpen(panel.id, !panel.open);
        ImGui::EndPopup();
    }
}
void customGuiMenuItems(ofxOceanodeNodeModel* node) {
    auto* gui = customGuiOf(node);
    if(gui == nullptr) return;
    const auto panels = gui->panelWindows();
    for(const auto& panel : panels) {
        const std::string label = panels.size() == 1 ? std::string("Show Custom GUI") : "Show Custom GUI: " + panel.name;
        if(ImGui::MenuItem(label.c_str(), nullptr, panel.open)) gui->setPanelOpen(panel.id, !panel.open);
    }
}

// A mixer strip's controls as knobs (and switches), side by side in a pad of
// two rows: through the provider, each automatable from its right-click menu.
void drawStripControls(ofxOceanodeTimelineAudioGraphProvider& provider, ofxOceanodeAutomationExtension* extension,
                       ofxOceanodeNodeModel& mixer, int kind, int index,
                       const std::vector<std::pair<std::string, std::string>>& controls, ImU32 accent,
                       float columnWidth, float rowHeight, float scale) {
    const ImVec2 base(ImGui::GetCursorScreenPos().x, ImGui::GetCursorScreenPos().y + 2.0f * scale);
    int shown = 0;
    for(const auto& [control, label] : controls) {
        ofxOceanodeTimelineAudioGraphProvider::StripControl now;
        if(!provider.stripControl(mixer, kind, index, control, now)) continue;
        ImGui::SetCursorScreenPos(ImVec2(base.x + static_cast<float>(shown / 2) * columnWidth,
                                         base.y + static_cast<float>(shown % 2) * rowHeight));
        ++shown;
        ImGui::PushID(control.c_str());
        if(now.toggle) {
            const bool on = now.value >= 0.5f;
            const ImVec2 at = ImGui::GetCursorScreenPos();
            ImGui::PushStyleColor(ImGuiCol_Button, on ? ImGui::ColorConvertU32ToFloat4(accent) : ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
            if(ImGui::Button(on ? "On##b" : "Off##b", ImVec2(columnWidth - 6.0f * scale, 0.0f)))
                provider.setStripControl(mixer, kind, index, control, on ? 0.0f : 1.0f);
            ImGui::PopStyleColor();
            ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + ImGui::GetFrameHeight() + 2.0f * scale));
            ImGui::TextDisabled("%s", label.c_str());
        } else {
            float value = now.value;
            char text[32];
            std::snprintf(text, sizeof(text), std::abs(now.maximum - now.minimum) >= 10.0f ? "%.1f" : "%.2f", value);
            if(ofxOceanodeTimelineKnob::knob("##knob", value, now.minimum, now.maximum, now.reset, label.c_str(), text,
                                             false, false, false, accent))
                provider.setStripControl(mixer, kind, index, control, value);
        }
        if(ImGui::BeginPopupContextItem("##stripControlMenu")) {
            // (Made on demand, used at once: the mixer keeps it while a track binds it.)
            if(auto* parameter = provider.stripControlParameter(mixer, kind, index, control); parameter != nullptr && extension != nullptr)
                extension->drawParameterMenu(*parameter);
            else ImGui::TextDisabled("Not automatable.");
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    if(shown == 0) ImGui::TextDisabled("Its strip is gone.");
}
}

void ofxOceanodeTimelineController::drawMixerTrackPanel(ofxOceanodeTimelineManager& timeline, const ofxOceanodeTimelineTrack& track,
                                                        float height) {
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    auto* mixer = timeline.mixerOf(track);
    if(provider == nullptr || mixer == nullptr) return;
    const int kind = ofxOceanodeTimelineManager::mixerKind(track);
    const float width = ImGui::GetContentRegionAvail().x;
    const float scale = ImGui::GetFontSize() / 13.0f;
    ImGui::BeginChild("##instrumentPanel", ImVec2(width, height), false, ImGuiWindowFlags_NoScrollbar);
    {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddRectFilled(at, ImVec2(at.x + width, at.y + ImGui::GetFrameHeight() + 2.0f), IM_COL32(28, 28, 32, 255));
        ImGui::SetCursorScreenPos(ImVec2(at.x + 4.0f, at.y + 1.0f));
        if(ImGui::ArrowButton("##foldInstrumentPanel", channelPanelOpen ? ImGuiDir_Down : ImGuiDir_Right)) channelPanelOpen = !channelPanelOpen;
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        const char* what = kind == 1 ? "Group bus" : kind == 2 ? "Return" : "Master";
        ImGui::TextUnformatted((std::string(what) + ": " + track.name).c_str());
        if(!channelPanelOpen) { ImGui::EndChild(); return; }
        ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + ImGui::GetFrameHeight() + 4.0f));
    }
    const ImU32 accent = ImGui::ColorConvertFloat4ToU32(ImVec4(track.color.r / 255.0f, track.color.g / 255.0f, track.color.b / 255.0f, 1.0f));
    const float columnWidth = ofxOceanodeTimelineKnob::kWidth * scale, rowHeight = ofxOceanodeTimelineKnob::kHeight * scale;
    const float padHeight = ImGui::GetFrameHeight() + 4.0f * scale + 2.0f * rowHeight + 12.0f * scale;
    std::vector<std::pair<std::string, std::string>> controls;
    if(kind == 3) controls = {{"Level", "Level"}};
    else if(kind == 1) controls = {{"Level", "Level"}, {"Pan", "Pan"}};
    else controls = {{"Level", "Level"}, {"Pan", "Pan"}, {"Reverb", "Reverb"}, {"Reverb Mix", "Mix"},
                     {"Decay", "Decay"}, {"Size", "Size"}, {"Predelay", "Predelay"}};
    const int columns = static_cast<int>((controls.size() + 1) / 2);
    ImGui::BeginChild("##pad", ImVec2(std::max(150.0f * scale, columns * columnWidth + 14.0f * scale), padHeight), true,
                      ImGuiWindowFlags_NoScrollbar);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(kind == 1 ? "Bus" : kind == 2 ? "Return" : "Master");
    ImGui::SameLine();
    if(ImGui::SmallButton("Open mixer")) mixer->showNodeWindow();
    drawStripControls(*provider, container != nullptr ? container->getAutomationExtension() : nullptr, *mixer, kind,
                      timeline.mixerIndexOf(track), controls, accent, columnWidth, rowHeight, scale);
    ImGui::EndChild();
    ImGui::EndChild();
}

void ofxOceanodeTimelineController::drawReplaceMenu(ofxOceanodeTimelineManager& timeline, ofxOceanodeNodeModel& node, bool effect) {
    auto* host = node.getHostContainer();
    if(host == nullptr || ofxOceanodeTimelineAudioGraph::provider() == nullptr) return;
    if(ImGui::BeginMenu(effect ? "Replace effect" : "Replace instrument")) {
        pickAudioModel(cachedAudioModels(*host), channelFilter, sizeof(channelFilter), effect,
                       [&](const ofxOceanodeTimelineAudioModel& model) {
                           timeline.requestReplaceNode(node, model.name, model.label);
                           ImGui::CloseCurrentPopup();
                       });
        ImGui::EndMenu();
    }
    if(ImGui::IsItemHovered())
        ImGui::SetTooltip("Another in its place: its cables, the settings that share a name, and its automation move to it.");
}

float ofxOceanodeTimelineController::channelPanelHeight() const {
    const float scale = ImGui::GetFontSize() / 13.0f;
    const float bar = ImGui::GetFrameHeight() + 4.0f * scale;
    if(!channelPanelOpen) return bar;
    const float pad = ImGui::GetFrameHeight() + 4.0f * scale + 2.0f * ofxOceanodeTimelineKnob::kHeight * scale + 12.0f * scale;
    return bar + pad + ImGui::GetStyle().ScrollbarSize + 8.0f * scale;
}

void ofxOceanodeTimelineController::drawChannelPanel(ofxOceanodeTimelineManager& timeline, float height) {
    if(container == nullptr || channelPanelTrack.empty()) return;
    auto& sequence = scope(timeline);
    const ofxOceanodeTimelineTrack* track = timeline.getTrack(sequence, channelPanelTrack);
    if(track != nullptr && track->isMixerTrack()) {
        drawMixerTrackPanel(timeline, *track, height);
        return;
    }
    ofxOceanodeNodeModel* source = track != nullptr ? trackInstrumentNode(timeline, *track) : nullptr;
    if(source == nullptr) return;
    const float width = ImGui::GetContentRegionAvail().x;
    ImGui::BeginChild("##instrumentPanel", ImVec2(width, height), false, ImGuiWindowFlags_NoScrollbar);
    // Its header: fold or unfold, and whose it is.
    {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddRectFilled(at, ImVec2(at.x + width, at.y + ImGui::GetFrameHeight() + 2.0f),
                                                  IM_COL32(28, 28, 32, 255));
        ImGui::SetCursorScreenPos(ImVec2(at.x + 4.0f, at.y + 1.0f));
        if(ImGui::ArrowButton("##foldInstrumentPanel", channelPanelOpen ? ImGuiDir_Down : ImGuiDir_Right))
            channelPanelOpen = !channelPanelOpen;
        if(ImGui::IsItemHovered()) ImGui::SetTooltip(channelPanelOpen ? "Fold the track graph" : "Unfold the track graph");
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(("Track graph: " + track->name).c_str());
        if(!channelPanelOpen) {
            ImGui::EndChild();
            return;
        }
        ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + ImGui::GetFrameHeight() + 4.0f));
    }
    // The pads, side by side, scrolling sideways.
    ImGui::BeginChild("##instrumentPads", ImVec2(0.0f, 0.0f), false, ImGuiWindowFlags_HorizontalScrollbar);
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    const auto chain = provider != nullptr ? provider->channelChain(*source) : std::vector<ofxOceanodeNodeModel*>{source};
    auto* mixer = provider != nullptr ? timeline.channelMixerOf(*source) : nullptr;
    // The automated parameters (their knobs follow and can't be turned):
    // found again four times a second, or when the patch changes. (Only
    // asked for membership: a stale pointer in it is never followed.)
    {
        const uint64_t revision = container != nullptr ? container->getCanvasHistoryRevision() : 0;
        if(ImGui::GetFrameCount() - boundParametersFrame >= 15 || revision != boundParametersRevision) {
            boundParameters.clear();
            timeline.collectBoundParameters(boundParameters);
            boundParametersFrame = ImGui::GetFrameCount();
            boundParametersRevision = revision;
        }
    }
    const auto& bound = boundParameters;
    const ImU32 accent = ImGui::ColorConvertFloat4ToU32(ImVec4(track->color.r / 255.0f, track->color.g / 255.0f,
                                                               track->color.b / 255.0f, 1.0f));
    const float scale = ImGui::GetFontSize() / 13.0f;
    const float columnWidth = ofxOceanodeTimelineKnob::kWidth * scale, rowHeight = ofxOceanodeTimelineKnob::kHeight * scale;
    const float headerHeight = ImGui::GetFrameHeight() + 4.0f * scale;
    const float padHeight = headerHeight + 2.0f * rowHeight + 12.0f * scale;
    auto* extension = container->getAutomationExtension();
    auto& io = ImGui::GetIO();

    const auto shownRef = scopeRef();
    const std::string trackId = track->id;
    const bool channel = track->isChannelTrack();
    // One control of a pad, in a column-wide cell. macroControl: a pin of the
    // track's macro (the Macro pad), renamed and removed from its menu.
    // like: what the pin drives, whose list or range it takes when its own
    // has none (a Dropdown router's pin: no labels, a 0..INT_MAX range).
    auto control = [&](ofxOceanodeAbstractParameter& parameter, bool macroControl, ofxOceanodeAbstractParameter* like) {
        const std::string name = parameter.getName();
        const std::string type = parameter.valueType();
        const bool driven = bound.count(&parameter) > 0 || parameter.hasInConnection();
        ImGui::PushID(name.c_str());
        bool typeValue = false;
        if(type == typeid(bool).name()) {
            auto& p = parameter.cast<bool>().getParameter();
            const ImVec2 at = ImGui::GetCursorScreenPos();
            ImGui::BeginDisabled(driven);
            ImGui::PushStyleColor(ImGuiCol_Button, p.get() ? ImGui::ColorConvertU32ToFloat4(accent) : ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
            if(ImGui::Button((p.get() ? "On##b" : "Off##b"), ImVec2(columnWidth - 6.0f * scale, 0.0f))) p.set(!p.get());
            ImGui::PopStyleColor();
            ImGui::EndDisabled();
            ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + ImGui::GetFrameHeight() + 2.0f * scale));
            ImGui::PushClipRect(ImGui::GetCursorScreenPos(), ImVec2(at.x + columnWidth, at.y + rowHeight), true);
            ImGui::TextDisabled("%s", name.c_str());
            ImGui::PopClipRect();
        } else if(type == typeid(int).name() &&
                  (!parameter.getDropdownOptions().empty() || (like != nullptr && !like->getDropdownOptions().empty()))) {
            auto& p = parameter.cast<int>().getParameter();
            const auto options = !parameter.getDropdownOptions().empty() ? parameter.getDropdownOptions() : like->getDropdownOptions();
            const int current = ofClamp(p.get(), 0, static_cast<int>(options.size()) - 1);
            const ImVec2 at = ImGui::GetCursorScreenPos();
            ImGui::BeginDisabled(driven);
            ImGui::SetNextItemWidth(columnWidth - 6.0f * scale);
            if(ImGui::BeginCombo("##list", options[current].c_str(), ImGuiComboFlags_NoArrowButton)) {
                for(int i = 0; i < static_cast<int>(options.size()); ++i)
                    if(ImGui::Selectable(options[i].c_str(), i == current)) p.set(i);
                ImGui::EndCombo();
            }
            ImGui::EndDisabled();
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s: %s", name.c_str(), options[current].c_str());
            ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + ImGui::GetFrameHeight() + 2.0f * scale));
            ImGui::PushClipRect(ImGui::GetCursorScreenPos(), ImVec2(at.x + columnWidth, at.y + rowHeight), true);
            ImGui::TextDisabled("%s", name.c_str());
            ImGui::PopClipRect();
        } else {
            // A number, or a vector of them (turned as one: every entry takes the value).
            float value = 0.0f, lo = 0.0f, hi = 1.0f, reset = 0.0f;
            bool integer = false, mixed = false;
            std::function<void(float)> apply;
            if(type == typeid(float).name()) {
                auto& o = parameter.cast<float>();
                auto& p = o.getParameter();
                value = p.get(); lo = p.getMin(); hi = p.getMax(); reset = o.getDefaultValue();
                apply = [&p](float v) { p.set(v); };
            } else if(type == typeid(int).name()) {
                auto& o = parameter.cast<int>();
                auto& p = o.getParameter();
                value = static_cast<float>(p.get()); lo = static_cast<float>(p.getMin()); hi = static_cast<float>(p.getMax());
                reset = static_cast<float>(o.getDefaultValue());
                integer = true;
                // An unbounded pin: the range of the int it drives.
                if(like != nullptr && hi - lo > 100000.0f && like->valueType() == typeid(int).name()) {
                    auto& target = like->cast<int>().getParameter();
                    lo = static_cast<float>(target.getMin());
                    hi = static_cast<float>(target.getMax());
                    reset = std::clamp(reset, lo, hi);
                }
                apply = [&p](float v) { p.set(static_cast<int>(std::round(v))); };
            } else if(type == typeid(std::vector<float>).name()) {
                auto& o = parameter.cast<std::vector<float>>();
                auto& p = o.getParameter();
                const auto values = p.get();
                value = values.empty() ? 0.0f : values.front();
                for(float v : values) if(v != value) mixed = true;
                lo = p.getMin().empty() ? 0.0f : p.getMin().front();
                hi = p.getMax().empty() ? 1.0f : p.getMax().front();
                const auto defaults = o.getDefaultValue();
                reset = defaults.empty() ? lo : defaults.front();
                apply = [&p](float v) {
                    auto values = p.get();
                    if(values.empty()) values.push_back(v);
                    for(auto& entry : values) entry = v;
                    p.set(values);
                };
            } else {
                auto& o = parameter.cast<std::vector<int>>();
                auto& p = o.getParameter();
                const auto values = p.get();
                value = values.empty() ? 0.0f : static_cast<float>(values.front());
                for(int v : values) if(static_cast<float>(v) != value) mixed = true;
                lo = p.getMin().empty() ? 0.0f : static_cast<float>(p.getMin().front());
                hi = p.getMax().empty() ? 1.0f : static_cast<float>(p.getMax().front());
                const auto defaults = o.getDefaultValue();
                reset = defaults.empty() ? lo : static_cast<float>(defaults.front());
                integer = true;
                apply = [&p](float v) {
                    auto values = p.get();
                    if(values.empty()) values.push_back(0);
                    for(auto& entry : values) entry = static_cast<int>(std::round(v));
                    p.set(values);
                };
            }
            if(ofxOceanodeTimelineKnob::knob("##knob", value, lo, hi, reset, name.c_str(),
                                             padValueText(value, hi - lo, integer), integer, mixed, driven, accent))
                apply(value);
            typeValue = !driven && ImGui::IsItemClicked() && (io.KeySuper || io.KeyCtrl);
            if(typeValue) ImGui::OpenPopup("##typeValue");
            if(ImGui::BeginPopup("##typeValue")) {
                // (InputFloat takes no EnterReturnsTrue (it asserts): the typed
                // number is kept apart, then applied when the field is left
                // with an edit, by Enter or a click outside.)
                ImGuiStorage* storage = ImGui::GetStateStorage();
                const ImGuiID typedKey = ImGui::GetID("##typedValue");
                if(ImGui::IsWindowAppearing()) {
                    storage->SetFloat(typedKey, value);
                    ImGui::SetKeyboardFocusHere();
                }
                float typed = storage->GetFloat(typedKey, value);
                ImGui::SetNextItemWidth(90.0f * scale);
                if(ImGui::InputFloat("##typed", &typed, 0.0f, 0.0f, integer ? "%.0f" : "%.3f"))
                    storage->SetFloat(typedKey, typed);
                if(ImGui::IsItemDeactivatedAfterEdit()) {
                    apply(ofClamp(integer ? std::round(typed) : typed, lo, hi));
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
            }
        }
        // The parameter's own menu (Add to Timeline, ...), as on the canvas;
        // above it, the macro control's own items.
        if(ImGui::BeginPopupContextItem("##parameterMenu")) {
            if(macroControl) {
                if(ImGui::BeginMenu("Rename")) {
                    if(ImGui::IsWindowAppearing()) {
                        std::snprintf(macroControlName, sizeof(macroControlName), "%s", name.c_str());
                        ImGui::SetKeyboardFocusHere();
                    }
                    ImGui::SetNextItemWidth(160.0f * scale);
                    if(ImGui::InputText("##macroControlName", macroControlName, sizeof(macroControlName),
                                        ImGuiInputTextFlags_EnterReturnsTrue)) {
                        timeline.requestRenameMacroControl(parameter, macroControlName);
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::TextDisabled("Enter to rename; its automation follows.");
                    ImGui::EndMenu();
                }
                if(ImGui::MenuItem("Remove")) timeline.requestRemoveMacroControl(parameter);
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("What it drives keeps its value and takes its automation back.");
                ImGui::Separator();
            } else if(channel) {
                const bool cabled = parameter.hasInConnection();
                ImGui::BeginDisabled(cabled);
                if(ImGui::MenuItem("Add to macro controls")) timeline.requestMacroControl(shownRef, trackId, parameter);
                ImGui::EndDisabled();
                if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip(cabled ? "A cable sets it already."
                                             : "A knob on the track's Macro pad (a router in its macro) drives it; its automation moves there.");
                ImGui::Separator();
            }
            if(extension != nullptr) extension->drawParameterMenu(parameter);
            ImGui::EndPopup();
        }
        ImGui::PopID();
    };

    // chainIndex: its place in the chain (-1: not in it). An effect's name
    // drags it; dropped on a pad, it goes right after that pad.
    auto pad = [&](ofxOceanodeNodeModel& node, bool removable, int chainIndex) {
        std::vector<ofxOceanodeAbstractParameter*> controls, every;
        ofxOceanodeAbstractParameter* on = nullptr;
        for(auto& entry : node.getParameterGroup()) {
            auto* parameter = dynamic_cast<ofxOceanodeAbstractParameter*>(entry.get());
            if(parameter == nullptr) continue;
            if(asciiLower(parameter->getName()) == "on" && parameter->valueType() == typeid(bool).name()) on = parameter;
            if(padParameter(*parameter)) every.push_back(parameter);
        }
        // The controls chosen for it (all, until some are), and whether it is folded.
        const std::string padKey = node.getParameterGroup().getEscapedName();
        const auto chosenIt = track->padControls.find(padKey);
        const std::vector<std::string>* chosen = chosenIt == track->padControls.end() || chosenIt->second.empty() ? nullptr : &chosenIt->second;
        for(auto* parameter : every)
            if(chosen == nullptr || std::find(chosen->begin(), chosen->end(), parameter->getName()) != chosen->end())
                controls.push_back(parameter);
        const bool folded = std::find(track->foldedPads.begin(), track->foldedPads.end(), padKey) != track->foldedPads.end();
        auto editTrack = [&]() -> ofxOceanodeTimelineTrack* {
            timeline.beginTimelineEdit(sequence);
            return timeline.getTrack(sequence, track->id);
        };
        // A node with an editor window of its own (box synths): that window
        // holds its controls; the pad opens it.
        const bool ownWindow = node.canShowNodeWindow();
        const int columns = ownWindow || folded ? 0 : static_cast<int>((controls.size() + 1) / 2);
        const float width = folded ? 120.0f * scale : std::max(150.0f * scale, columns * columnWidth + 14.0f * scale);
        ImGui::PushID(&node);
        ImGui::BeginChild("##pad", ImVec2(width, padHeight), true, ImGuiWindowFlags_NoScrollbar);
        // Its title bar: a soft wash of the track's colour; right-click for its menu.
        const ImVec2 barMin = ImGui::GetWindowPos();
        const ImVec2 barMax(barMin.x + width, barMin.y + ImGui::GetStyle().WindowPadding.y + ImGui::GetFrameHeight() + 1.0f * scale);
        {
            ImVec4 wash = ImGui::ColorConvertU32ToFloat4(accent);
            wash.w = 0.22f;
            ImGui::GetWindowDrawList()->AddRectFilled(barMin, barMax, ImGui::ColorConvertFloat4ToU32(wash),
                                                      ImGui::GetStyle().ChildRounding, ImDrawFlags_RoundCornersTop);
        }
        const bool enabledNow = on == nullptr || on->cast<bool>().getParameter().get();
        if(ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
           ImGui::IsMouseHoveringRect(barMin, barMax) && ImGui::IsMouseReleased(ImGuiMouseButton_Right))
            ImGui::OpenPopup("##padMenu");
        if(ImGui::BeginPopup("##padMenu")) {
            const bool instrument = chainIndex == 0;
            const bool effect = removable && chainIndex > 0;
            auto* host = node.getHostContainer();
            if((instrument || effect) && host != nullptr) {
                drawReplaceMenu(timeline, node, effect);
            }
            if(ImGui::MenuItem("Show in canvas") && host != nullptr) {
                const auto& byName = host->getParameterGroupNodesMap();
                const auto found = byName.find(node.getParameterGroup().getEscapedName());
                if(found != byName.end() && found->second != nullptr) host->showNodeInCanvas(*found->second);
            }
            if(node.canShowNodeWindow() && ImGui::MenuItem("Open editor")) node.showNodeWindow();
            customGuiMenuItems(&node);
            // Folded to its title; and which of its controls the pad shows.
            if(ImGui::MenuItem(folded ? "Unfold" : "Fold")) {
                if(auto* edited = editTrack()) {
                    auto& list = edited->foldedPads;
                    if(folded) list.erase(std::remove(list.begin(), list.end(), padKey), list.end());
                    else list.push_back(padKey);
                }
            }
            if(!ownWindow && !every.empty() && ImGui::BeginMenu("Choose controls")) {
                if(ImGui::MenuItem("All of them", nullptr, chosen == nullptr))
                    if(auto* edited = editTrack()) edited->padControls.erase(padKey);
                ImGui::Separator();
                for(auto* parameter : every) {
                    const bool shown = chosen == nullptr || std::find(chosen->begin(), chosen->end(), parameter->getName()) != chosen->end();
                    if(ImGui::MenuItem(parameter->getName().c_str(), nullptr, shown)) {
                        if(auto* edited = editTrack()) {
                            // From "all": every one but this; else this one in or out.
                            auto list = chosen != nullptr ? *chosen : std::vector<std::string>();
                            if(chosen == nullptr) for(auto* p : every) list.push_back(p->getName());
                            if(shown) list.erase(std::remove(list.begin(), list.end(), parameter->getName()), list.end());
                            else list.push_back(parameter->getName());
                            if(list.size() == every.size() || list.empty()) edited->padControls.erase(padKey);
                            else edited->padControls[padKey] = list;
                        }
                    }
                }
                ImGui::EndMenu();
            }
            if(on != nullptr) {
                if(ImGui::MenuItem(chainIndex > 0 ? "Bypass" : "Off", nullptr, !enabledNow))
                    on->cast<bool>().getParameter().set(!enabledNow);
            }
            if(removable) {
                ImGui::Separator();
                if(ImGui::MenuItem("Remove")) timeline.requestRemoveEffect(node);
            }
            ImGui::EndPopup();
        }
        ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, ImGui::GetCursorScreenPos().y - 1.0f * scale));
        if(on != nullptr) {
            auto& p = on->cast<bool>().getParameter();
            bool enabled = p.get();
            if(ImGui::Checkbox("##on", &enabled)) p.set(enabled);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip(enabled ? "On: click to switch it off (an effect then passes its input through)"
                                                                 : "Off: click to switch it on");
            ImGui::SameLine(0.0f, 4.0f * scale);
        }
        ImGui::AlignTextToFramePadding();
        std::string label = node.getParameterGroup().getName();
        if(label.rfind("SC ", 0) == 0) label = label.substr(3);
        ImGui::TextUnformatted(label.c_str());
        if(removable && chainIndex > 0 && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
            ImGui::SetDragDropPayload("TIMELINE_CHAIN_EFFECT", &chainIndex, sizeof(int));
            ImGui::Text("Move %s: drop it on the pad it goes after", label.c_str());
            ImGui::EndDragDropSource();
        }
        if(ImGui::IsItemHovered() && !ImGui::IsMouseDragging(ImGuiMouseButton_Left))
            ImGui::SetTooltip(removable ? "Drag by its name to move it in the chain; right-click for replace, bypass, remove..."
                                        : "Right-click for replace, show in canvas...");
        // A macro with a custom GUI (a library macro as the synth or an effect).
        customGuiButton(&node);
        if(removable) {
            ImGui::SameLine();
            if(ImGui::SmallButton("x##removeEffect")) timeline.requestRemoveEffect(node);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Remove this effect: what feeds it then feeds what it fed.");
        }
        if(folded) {
            ImGui::Spacing();
            if(ImGui::SmallButton("Unfold##unfoldPad"))
                if(auto* edited = editTrack())
                    edited->foldedPads.erase(std::remove(edited->foldedPads.begin(), edited->foldedPads.end(), padKey), edited->foldedPads.end());
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Show its controls (folded from its title's right-click menu)");
        } else if(ownWindow) {
            ImGui::SameLine();
            if(ImGui::SmallButton("Edit")) node.showNodeWindow();
            ImGui::Spacing();
            ImGui::TextDisabled("Its own window holds\nits controls.");
            if(ImGui::Button("Open editor", ImVec2(-1.0f, 0.0f))) node.showNodeWindow();
        } else if(controls.empty()) {
            ImGui::TextDisabled("Nothing to set.");
        } else {
            const ImVec2 base(ImGui::GetCursorScreenPos().x, ImGui::GetCursorScreenPos().y + 2.0f * scale);
            for(size_t i = 0; i < controls.size(); ++i) {
                ImGui::SetCursorScreenPos(ImVec2(base.x + static_cast<float>(i / 2) * columnWidth,
                                                 base.y + static_cast<float>(i % 2) * rowHeight));
                control(*controls[i], false, nullptr);
            }
        }
        ImGui::EndChild();
        // A dragged effect dropped here takes this pad's place: dragged left,
        // it goes before the pad (after the one before it); dragged right,
        // after it. On the synth's pad: the first effect.
        if(chainIndex >= 0 && ImGui::BeginDragDropTarget()) {
            if(const auto* payload = ImGui::AcceptDragDropPayload("TIMELINE_CHAIN_EFFECT")) {
                const int from = *static_cast<const int*>(payload->Data);
                if(from > 0 && from < static_cast<int>(chain.size()) && from != chainIndex && chain[from] != nullptr) {
                    const int after = from > chainIndex ? std::max(0, chainIndex - 1) : chainIndex;
                    if(chain[after] != nullptr && after != from) timeline.requestMoveEffect(*chain[from], *chain[after]);
                }
            }
            ImGui::EndDragDropTarget();
        }
        ImGui::PopID();
    };

    // Between two pads (and before the mixer): "+", an effect after the pad on its left.
    auto insertAfter = [&](ofxOceanodeNodeModel& after) {
        ImGui::SameLine(0.0f, 3.0f * scale);
        const float y = ImGui::GetCursorPosY();
        ImGui::SetCursorPosY(y + padHeight * 0.5f - ImGui::GetFrameHeight() * 0.5f);
        ImGui::PushID(&after);
        if(ImGui::Button("+##insertEffect", ImVec2(ImGui::GetFrameHeight(), 0.0f))) {
            channelFilter[0] = '\0';
            ImGui::OpenPopup("##effectMenu");
        }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Add an effect here");
        if(ImGui::BeginPopup("##effectMenu")) {
            if(auto* host = source->getHostContainer())
                pickAudioModel(cachedAudioModels(*host), channelFilter, sizeof(channelFilter), true,
                               [&](const ofxOceanodeTimelineAudioModel& model) {
                                   timeline.requestInsertEffect(after, model.name);
                                   ImGui::CloseCurrentPopup();
                               });
            ImGui::EndPopup();
        }
        ImGui::PopID();
        ImGui::SameLine(0.0f, 3.0f * scale);
        ImGui::SetCursorPosY(y);
    };
    const float top = ImGui::GetCursorPosY();
    // The Macro pad, first: the track macro's controls (routers), and its menu.
    if(channel) {
        auto* macro = timeline.trackMacro(*track);
        const auto controls = macro != nullptr ? timeline.macroControls(*macro) : std::vector<ofxOceanodeTimelineManager::MacroControl>{};
        const int columns = static_cast<int>((controls.size() + 1) / 2);
        const float width = std::max(150.0f * scale, columns * columnWidth + 14.0f * scale);
        ImGui::SetCursorPosY(top);
        ImGui::PushID("##macroPad");
        ImGui::BeginChild("##pad", ImVec2(width, padHeight), true, ImGuiWindowFlags_NoScrollbar);
        const ImVec2 barMin = ImGui::GetWindowPos();
        const ImVec2 barMax(barMin.x + width, barMin.y + ImGui::GetStyle().WindowPadding.y + ImGui::GetFrameHeight() + 1.0f * scale);
        {
            ImVec4 wash = ImGui::ColorConvertU32ToFloat4(accent);
            wash.w = 0.45f;
            ImGui::GetWindowDrawList()->AddRectFilled(barMin, barMax, ImGui::ColorConvertFloat4ToU32(wash),
                                                      ImGui::GetStyle().ChildRounding, ImDrawFlags_RoundCornersTop);
        }
        if(ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
           ImGui::IsMouseHoveringRect(barMin, barMax) && ImGui::IsMouseReleased(ImGuiMouseButton_Right))
            ImGui::OpenPopup("##macroPadMenu");
        if(ImGui::BeginPopup("##macroPadMenu")) {
            customGuiMenuItems(macro);
            {
                // The chance controls the timeline reads (ofxOceanodeTimelineChanceControls.h).
                bool all = macro != nullptr;
                if(macro != nullptr) {
                    std::set<std::string> names;
                    for(const auto& existing : controls) if(existing.pin != nullptr) names.insert(existing.pin->getName());
                    for(const char* name : {"Chance", "Level Chance", "Relation", "Clip Chance"}) all = all && names.count(name) > 0;
                }
                if(ImGui::MenuItem("Add chance controls", nullptr, false, !all)) timeline.requestChanceControls(shownRef, track->id);
                if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("Four knobs the timeline reads as it plays, 1 = as written:\n"
                                      "Chance: the chance of every note of this track.\n"
                                      "Level Chance: the chance of its other lanes (a level held at 1 or at 0 for a clip)\n"
                                      "and of a Random generator's level shape.\n"
                                      "Relation: how much its lanes' Relations take away.\n"
                                      "Clip Chance: the chance each clip of this track plays at all (a chance per phrase).\n"
                                      "They take cables and automation like any macro control.");
            }
            if(ImGui::MenuItem("Save track graph as macro...")) openSaveTrackMacro = true;
            if(ImGui::IsItemHovered())
                ImGui::SetTooltip("Into the Macro library (Macros/AUDIO): its macro controls become the saved macro's inputs. "
                                  "+ Track > Instrument > Macros makes it again.");
            if(macro != nullptr && ImGui::MenuItem("Show macro in canvas"))
                if(auto* outer = macro->getHostContainer()) {
                    const auto& byName = outer->getParameterGroupNodesMap();
                    const auto found = byName.find(macro->getParameterGroup().getEscapedName());
                    if(found != byName.end() && found->second != nullptr) outer->showNodeInCanvas(*found->second);
                }
            ImGui::EndPopup();
        }
        ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, ImGui::GetCursorScreenPos().y - 1.0f * scale));
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Macro");
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("The track's macro controls. Right-click a knob on another pad: Add to macro controls. "
                              "Right-click this title to save the track's graph as a macro.");
        // The track macro's custom GUI (a library macro with one, loaded as a track).
        customGuiButton(macro);
        if(controls.empty()) {
            ImGui::TextDisabled("No controls yet:\nright-click a knob,\nAdd to macro controls.");
        } else {
            const ImVec2 base(ImGui::GetCursorScreenPos().x, ImGui::GetCursorScreenPos().y + 2.0f * scale);
            for(size_t i = 0; i < controls.size(); ++i) {
                ImGui::SetCursorScreenPos(ImVec2(base.x + static_cast<float>(i / 2) * columnWidth,
                                                 base.y + static_cast<float>(i % 2) * rowHeight));
                control(*controls[i].pin, true, controls[i].drives.empty() ? nullptr : controls[i].drives.front());
                if(controls[i].drives.empty() && ImGui::IsItemHovered()) {
                    const std::string name = controls[i].pin->getName();
                    if(ofxOceanodeTimelineManager::isChanceControlName(name))
                        ImGui::SetTooltip("%s", name == "Chance" ? "The chance of every note of this track (1: as written). Read by the timeline as it plays."
                                              : name == "Level Chance" ? "The chance of this track's level lanes (held at 1 or at 0 for a clip) and of its generator's level shape (1: as written)."
                                              : name == "Clip Chance" ? "The chance each clip of this track plays at all, notes and other lanes together (1: as set on each clip). A chance per phrase."
                                              : "How much of the notes' chance this track's Relations can take (1: as set on each lane).");
                    else ImGui::SetTooltip("%s drives nothing now (its node was removed or replaced).", name.c_str());
                }
            }
        }
        ImGui::EndChild();
        ImGui::PopID();
        ImGui::SameLine(0.0f, 6.0f * scale);
    }
    // The node the roll plays, when it is not the synth (a Piano Roll node
    // the notes go through first): its pad leads.
    ofxOceanodeNodeModel* played = nullptr;
    for(const auto& group : track->noteGroups) {
        for(const auto& binding : track->bindings)
            if(binding.id == group.gateBindingId && !binding.parameterPath.empty())
                if(auto* parameter = container->findTimelineParameter(binding.parameterPath)) played = parameter->getNodeModel();
        if(played != nullptr) break;
    }
    if(played != nullptr && played != source && std::find(chain.begin(), chain.end(), played) == chain.end()) {
        ImGui::SetCursorPosY(top);
        pad(*played, false, -1);
        ImGui::SameLine(0.0f, 3.0f * scale);
        ImGui::SetCursorPosY(top + padHeight * 0.5f - ImGui::GetFontSize() * 0.5f);
        ImGui::TextDisabled(">");
        ImGui::SameLine(0.0f, 3.0f * scale);
    }
    for(size_t i = 0; i < chain.size(); ++i) {
        if(chain[i] == nullptr) continue;
        ImGui::SetCursorPosY(top);
        pad(*chain[i], i > 0, static_cast<int>(i));
        insertAfter(*chain[i]);
    }
    // A path that splits or merges on the way (patched by hand): the pads
    // above are the line the timeline can see; the rest is on the canvas.
    if(provider != nullptr && !provider->channelPathPlain(*source)) {
        ImGui::SetCursorPosY(top);
        ImGui::BeginChild("##handPatchedPad", ImVec2(140.0f * scale, padHeight), true, ImGuiWindowFlags_NoScrollbar);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Patched by hand");
        ImGui::TextDisabled("Its path splits or\nmerges: reorder it\non the canvas.");
        if(ImGui::Button("Show in canvas", ImVec2(-1.0f, 0.0f)))
            if(auto* host = source->getHostContainer()) {
                const auto& byName = host->getParameterGroupNodesMap();
                const auto found = byName.find(source->getParameterGroup().getEscapedName());
                if(found != byName.end() && found->second != nullptr) host->showNodeInCanvas(*found->second);
            }
        ImGui::EndChild();
        ImGui::SameLine(0.0f, 3.0f * scale);
    }
    if(mixer != nullptr) {
        ImGui::SetCursorPosY(top);
        ImGui::PushID(mixer);
        // Its strip: level, pan and a send to each return (the return tracks' names).
        const int strip = provider != nullptr ? timeline.channelStripOf(*source) : -1;
        std::vector<std::pair<std::string, std::string>> stripControls = {{"Level", "Level"}, {"Pan", "Pan"}};
        if(strip >= 0)
            for(const auto& [index, name] : timeline.returnsFor(*track))
                stripControls.emplace_back("Send " + std::to_string(index + 1), "> " + name);
        const int stripColumns = static_cast<int>((stripControls.size() + 1) / 2);
        ImGui::BeginChild("##mixerPad", ImVec2(std::max(120.0f * scale, stripColumns * columnWidth + 14.0f * scale), padHeight), true,
                          ImGuiWindowFlags_NoScrollbar);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Mixer");
        ImGui::SameLine();
        if(ImGui::SmallButton("Open")) mixer->showNodeWindow();
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Its strip in the Mixer Pro window: EQ, inserts, sidechain...");
        if(strip >= 0 && provider != nullptr)
            drawStripControls(*provider, extension, *mixer, 0, strip, stripControls, accent, columnWidth, rowHeight, scale);
        else ImGui::TextDisabled("Its sound reaches\nno strip.");
        ImGui::EndChild();
        ImGui::PopID();
    }
    // The last "+" leaves the cursor moved back up with nothing after it (as
    // when the chain reaches no mixer, e.g. rewired by hand): ImGui wants an
    // item there before the row closes.
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
    // Right-click on the row's empty space: the track's graph on the canvas.
    if(ImGui::BeginPopupContextWindow("##instrumentPadsMenu", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems)) {
        if(ImGui::MenuItem("View graph on canvas")) {
            // A graph in a macro of its own (the notes' node and the mixer
            // outside it): that macro, its notes and its mixer, on their canvas.
            auto* inside = source->getHostContainer();
            auto* outer = played != nullptr ? played->getHostContainer() : nullptr;
            if(inside != nullptr && outer != nullptr && outer != inside) {
                std::vector<ofxOceanodeNode*> nodes;
                for(auto* node : outer->getAllModules()) {
                    auto& model = node->getNodeModel();
                    auto* macro = dynamic_cast<ofxOceanodeNodeMacro*>(&model);
                    if(&model == played || &model == mixer || (macro != nullptr && macro->getContainer().get() == inside))
                        nodes.push_back(node);
                }
                if(!nodes.empty()) outer->showNodesInCanvas(nodes);
            } else if(auto* host = inside) {
                std::vector<ofxOceanodeNodeModel*> models(chain.begin(), chain.end());
                if(played != nullptr) models.push_back(played);
                if(mixer != nullptr) models.push_back(mixer);
                std::vector<ofxOceanodeNode*> nodes;
                const auto& byName = host->getParameterGroupNodesMap();
                for(auto* model : models) {
                    if(model == nullptr || model->getHostContainer() != host) continue;
                    const auto found = byName.find(model->getParameterGroup().getEscapedName());
                    if(found != byName.end() && found->second != nullptr) nodes.push_back(found->second);
                }
                if(!nodes.empty()) host->showNodesInCanvas(nodes);
            }
        }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Selects this track's nodes (its notes, synth, effects and mixer) and centres the canvas on them");
        if(channel && ImGui::MenuItem("Save track graph as macro...")) openSaveTrackMacro = true;
        ImGui::EndPopup();
    }
    if(std::exchange(openSaveTrackMacro, false)) {
        std::snprintf(trackMacroName, sizeof(trackMacroName), "%s", track->name.c_str());
        trackMacroOverwrite = false;
        ImGui::OpenPopup("##saveTrackMacro");
    }
    if(ImGui::BeginPopup("##saveTrackMacro")) {
        ImGui::TextUnformatted("Save track graph as macro");
        ImGui::TextDisabled("Into the Macro library, Macros/AUDIO. Its macro controls\n"
                            "become the macro's inputs; the track then uses it.");
        if(ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(240.0f * scale);
        const bool enter = ImGui::InputText("##trackMacroName", trackMacroName, sizeof(trackMacroName),
                                            ImGuiInputTextFlags_EnterReturnsTrue);
        const std::string wanted = ofTrim(std::string(trackMacroName));
        const bool exists = !wanted.empty() && ofDirectory::doesDirectoryExist(ofxOceanodeTimelineManager::trackMacroLibraryPath(wanted));
        if(exists) ImGui::Checkbox("Replace the one with this name", &trackMacroOverwrite);
        ImGui::BeginDisabled(wanted.empty() || (exists && !trackMacroOverwrite));
        if(ImGui::Button("Save") || (enter && !wanted.empty() && (!exists || trackMacroOverwrite))) {
            timeline.requestSaveTrackMacro(shownRef, trackId, wanted, exists && trackMacroOverwrite);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if(ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::EndChild();
    ImGui::EndChild();
}

// ---- The Harmony track ----

struct ofxOceanodeTimelineController::HarmonyLoadMenu {
    std::vector<ofxOceanodeTimelineHarmonyTheory::ProgressionSource> sources;
    std::map<size_t, std::string> previews;   // each entry's chords as text, read when first hovered
    std::string message;                      // what the last load wrote
};

namespace {
// A chord's colour, by its function in the key: the tonic, dominants,
// the subdominants, others; borrowed or secondary; a scale.
ImU32 harmonyChordFill(const harmonybox::Chord& c, const harmonybox::Key& k, bool scale) {
    const int degree = harmonybox::pc(c.root - k.tonic);
    ImU32 fill = IM_COL32(60, 80, 110, 255);
    if(degree == 0) fill = IM_COL32(60, 110, 80, 255);
    else if(c.isDominant() || degree == 7) fill = IM_COL32(120, 70, 60, 255);
    else if(degree == 5 || degree == 2) fill = IM_COL32(95, 85, 125, 255);
    if(!k.contains(c.root)) fill = IM_COL32(110, 90, 50, 255);   // borrowed or secondary
    if(scale) fill = IM_COL32(40, 100, 112, 255);                // a scale
    return fill;
}
}


std::string ofxOceanodeTimelineController::harmonyHearTarget(ofxOceanodeTimelineManager& timeline,
                                                             const ofxOceanodeTimelineSequence& sequence) const {
    auto instrument = [&](const std::string& id) {
        const auto* t = id.empty() ? nullptr : timeline.getTrack(sequence, id);
        return t != nullptr && !t->noteGroups.empty();
    };
    if(instrument(sequence.harmony.auditionTrack)) return sequence.harmony.auditionTrack;
    if(instrument(harmonyPressTrack)) return harmonyPressTrack;
    if(selectedTracks.size() == 1 && instrument(*selectedTracks.begin())) return *selectedTracks.begin();
    for(const auto& t : sequence.tracks)
        for(const auto& clip : t.clips) for(const auto& lane : clip.lanes)
            if(!t.noteGroups.empty() && lane.type == ofxOceanodeTimelineLaneType::PianoRoll && lane.pianoHarmony > 0) return t.id;
    for(const auto& t : sequence.tracks) if(!t.noteGroups.empty()) return t.id;
    return {};
}

void ofxOceanodeTimelineController::beginClipDragChords(ofxOceanodeTimelineManager& timeline) {
    clipDragChords = {};
    auto& harmony = scope(timeline).harmony;
    if(!harmony.shown || harmonySelectionOf != &harmony || harmonySelection.empty() || harmonyDrag.index >= 0) return;
    for(size_t i = 0; i < harmony.chords.size(); ++i) {
        const auto& c = harmony.chords[i];
        if(std::none_of(harmonySelection.begin(), harmonySelection.end(), [&](double b) { return std::abs(b - c.beat) < 1e-6; })) continue;
        if(clipDragChords.originals.empty() || c.beat < clipDragChords.earliest) clipDragChords.earliest = c.beat;
        clipDragChords.members.push_back(static_cast<int>(i));
        clipDragChords.originals.push_back(c);
    }
    if(clipDragChords.members.empty()) return;
    clipDragChords.of = &harmony;
    clipDragChords.base = harmony.chords;
}

void ofxOceanodeTimelineController::moveClipDragChords(ofxOceanodeTimelineManager& timeline, double deltaBeats) {
    namespace theory = ofxOceanodeTimelineHarmonyTheory;
    auto& harmony = scope(timeline).harmony;
    if(clipDragChords.of != &harmony) return;   // (none along, or the shown timeline changed mid-drag)
    // Written over the chords as they were at the press, each frame (as a
    // chord group drag does): what they cover of the others goes; still selected.
    const auto placed = theory::movedChords(clipDragChords.originals, deltaBeats);
    harmony.chords = clipDragChords.base;
    theory::placeChords(harmony, clipDragChords.members, placed);
    harmonySelection.clear();
    for(const auto& c : placed) harmonySelection.push_back(c.beat);
}

void ofxOceanodeTimelineController::scaleClipDragChords(ofxOceanodeTimelineManager& timeline, double anchor, double scale) {
    namespace theory = ofxOceanodeTimelineHarmonyTheory;
    auto& harmony = scope(timeline).harmony;
    if(clipDragChords.of != &harmony || scale <= 0.0) return;
    // From their places at the press, each frame (never accumulated); a
    // chord keeps 1/24 beat (or its own length, when shorter), none before 0.
    auto placed = clipDragChords.originals;
    for(auto& c : placed) {
        c.beat = std::max(0.0, anchor + (c.beat - anchor) * scale);
        c.length = std::max(c.length * scale, std::min(c.length, 1.0 / 24.0));
    }
    harmony.chords = clipDragChords.base;
    theory::placeChords(harmony, clipDragChords.members, placed);
    harmonySelection.clear();
    for(const auto& c : placed) harmonySelection.push_back(c.beat);
}

void ofxOceanodeTimelineController::drawHarmonyRow(ofxOceanodeTimelineManager& timeline, const ofxOceanodeTimelineEditorView& view,
                                                   float contentWidth, double playheadBeat, bool playing) {
    namespace theory = ofxOceanodeTimelineHarmonyTheory;
    auto& sequence = scope(timeline);
    auto& harmony = sequence.harmony;
    const float scale = ImGui::GetFontSize() / 13.0f;
    const float keyHeight = ImGui::GetFrameHeight() * 0.85f, chordHeight = ImGui::GetFrameHeight() * 1.7f;
    // Unfolded: a strip under the chords, its knobs on the left and a
    // keyboard of what each chord plays on the right.
    // (Read once: a click on the arrow shows from the next frame.)
    bool& unfoldedView = timeline.getViewState().harmonyUnfolded;
    const bool unfolded = unfoldedView;
    const float stripHeight = unfolded ? ImGui::GetFrameHeight() * 1.6f + 2.0f * scale : 0.0f;
    const float height = keyHeight + chordHeight + 6.0f * scale + stripHeight;
    ImGui::Dummy(ImVec2(contentWidth, height));
    const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    if(ImGui::IsMouseClicked(ImGuiMouseButton_Left) && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) harmonyRowClicked = true;
    const float zoneLeft = min.x + ofxOceanodeTimelineLaneEditorUi::kLabelWidth;
    const float scrollX = timeline.getViewState().scrollX;
    const double bar = std::max(1.0 / 24.0, timeline.beatsPerBarOf(sequence));
    auto xOf = [&](double beat) { return zoneLeft - scrollX + view.beatToPixels(beat); };
    auto beatOf = [&](float x) { return std::max(0.0, view.pixelsToBeat(x - (zoneLeft - scrollX))); };
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(min, max, IM_COL32(26, 26, 30, 255));
    dl->AddRectFilled(min, ImVec2(zoneLeft, max.y), IM_COL32(150, 110, 60, 70));
    dl->AddLine(ImVec2(zoneLeft - 1.0f, min.y), ImVec2(zoneLeft - 1.0f, max.y), IM_COL32(220, 170, 90, 190));
    const float keyTop = min.y + 2.0f * scale, chordTop = keyTop + keyHeight + 2.0f * scale;
    const float stripTop = chordTop + chordHeight + 2.0f * scale;
    auto edit = [&]() { timeline.beginTimelineEdit(sequence); };   // (closed by the editor's gesture)
    // Where a chord written now goes: the playhead's bar (while playing, the next bar).
    const double writeBeat = std::max(0.0, playing ? (std::floor(playheadBeat / bar + 1e-9) + 1.0) * bar
                                                   : std::floor(playheadBeat / bar + 1e-9) * bar);

    // ---- The left column: title, follow, type, palette ----
    ImGui::PushClipRect(min, ImVec2(zoneLeft, max.y), true);
    ImGui::SetCursorScreenPos(ImVec2(min.x + 3.0f, keyTop));
    if(ofxOceanodeTimelineEditorUi::foldButton("##harmonyFold", unfolded)) unfoldedView = !unfolded;   // (a view: no undo)
    if(ImGui::IsItemHovered()) ImGui::SetTooltip(unfolded ? "Fold: hide Transpose, Shift, Inversion, Negative and the keyboards"
                                                                  : "Unfold: Transpose, Shift, Inversion, Negative, and a keyboard under each chord");
    ImGui::SameLine(0.0f, 3.0f * scale);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted((harmony.transformed() && !unfolded) || harmony.variation.on() ? "Harmony*" : "Harmony");
    ImGui::SameLine();
    if(ImGui::SmallButton("Type##harmonyType")) {
        harmonyTypeBeat = writeBeat;
        openHarmonyType = true;
    }
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Type chords from the playhead's bar: \"Dm7 G7 | Cmaj7\" (bars split by |,\none chord a bar without), or numerals in the key: \"ii7 V7 | I\"");
    ImGui::SameLine();
    if(ImGui::SmallButton("Gen##harmonyGenerate")) ImGui::OpenPopup("##harmonyGenerateMenu");
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Generate a progression (HarmonyBox's styles) from the playhead's bar");
    if(ImGui::BeginPopup("##harmonyGenerateMenu")) {
        auto& g = harmonyGenerate;
        if(!theory::generator()) {
            ImGui::TextDisabled("Needs HarmonyBox's generator (ofxOceanodeSuperCollider).");
        } else {
            const auto& styles = harmonybox::styleNames();
            g.style = std::clamp(g.style, 0, static_cast<int>(styles.size()) - 1);
            ImGui::SetNextItemWidth(160.0f * scale);
            if(ImGui::BeginCombo("Style", styles[g.style].c_str())) {
                for(int i = 0; i < static_cast<int>(styles.size()); ++i) if(ImGui::Selectable(styles[i].c_str(), i == g.style)) g.style = i;
                ImGui::EndCombo();
            }
            ImGui::SetNextItemWidth(160.0f * scale); ImGui::SliderInt("Steps", &g.bars, 1, 16);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("How many chords");
            // How long each lasts, in bars (or a beat).
            static const char* stepNames[] = {"1 beat", "1/2 bar", "1 bar", "2 bars", "4 bars", "8 bars"};
            constexpr int stepCount = sizeof(stepNames) / sizeof(stepNames[0]);
            g.stepIndex = std::clamp(g.stepIndex, 0, stepCount - 1);
            const double stepBeats = g.stepIndex == 0 ? 1.0 : g.stepIndex == 1 ? bar * 0.5 : bar * std::pow(2.0, g.stepIndex - 2);
            ImGui::SetNextItemWidth(160.0f * scale);
            ImGui::Combo("Step", &g.stepIndex, stepNames, stepCount);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("How long each chord lasts");
            ImGui::SetNextItemWidth(160.0f * scale); ImGui::SliderFloat("Color", &g.color, 0.0f, 1.0f);
            ImGui::SetNextItemWidth(160.0f * scale); ImGui::SliderFloat("Extensions", &g.extensions, 0.0f, 1.0f);
            ImGui::SetNextItemWidth(160.0f * scale); ImGui::SliderFloat("Tension", &g.tension, 0.0f, 1.0f);
            ImGui::SetNextItemWidth(160.0f * scale); ImGui::InputInt("Seed", &g.seed);
            const auto key = theory::keyAt(harmony, writeBeat);
            ImGui::TextDisabled("In %s, from beat %.0f: %d chords of %s (%g bars).", theory::keyName(key).c_str(), writeBeat,
                                g.bars, stepNames[g.stepIndex], std::round(stepBeats * g.bars / bar * 100.0) / 100.0);
            auto write = [&]() {
                theory::GenerateRequest request;
                request.style = g.style; request.key = key.tonic; request.mode = key.mode; request.count = g.bars;
                request.color = g.color; request.extensions = g.extensions; request.tension = g.tension;
                request.seed = static_cast<uint64_t>(std::max(1, g.seed));
                const auto chords = theory::generator()(request);
                if(chords.empty()) return;
                edit();
                for(size_t i = 0; i < chords.size(); ++i)
                    theory::putChord(harmony, theory::fromChord(chords[i], writeBeat + stepBeats * static_cast<double>(i), stepBeats));
            };
            if(ImGui::Button("Write")) write();
            ImGui::SameLine();
            if(ImGui::Button("Another")) { ++g.seed; write(); }
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("The next seed: another progression, over the same bars");
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if(ImGui::SmallButton("Follow##harmonyFollow")) ImGui::OpenPopup("##harmonyFollowMenu");
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Global Pitch nodes that follow the harmony (%d)", static_cast<int>(harmony.followers.size()));
    if(ImGui::BeginPopup("##harmonyFollowMenu")) {
        ImGui::TextDisabled("They take:");
        static const char* modes[3] = {"The key's scale", "The chord's scale", "The chord's tones"};
        for(int m = 0; m < 3; ++m)
            if(ImGui::RadioButton(modes[m], harmony.follow == m)) { edit(); harmony.follow = m; }
        ImGui::Separator();
        const auto nodes = timeline.globalPitchNodes();
        if(nodes.empty()) ImGui::TextDisabled("No Global Pitch node in the patch.");
        for(const auto& [key, name] : nodes) {
            const auto found = std::find(harmony.followers.begin(), harmony.followers.end(), key);
            bool following = found != harmony.followers.end();
            if(ImGui::Checkbox((name + "##" + key).c_str(), &following)) {
                edit();
                if(following) harmony.followers.push_back(key);
                else harmony.followers.erase(std::find(harmony.followers.begin(), harmony.followers.end(), key));
            }
        }
        ImGui::TextDisabled("While following, its Scale Root and Scale change with the\nchords at the playhead (set by hand, they hold until the next change).");
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if(ImGui::SmallButton("Hear##harmonyHear")) ImGui::OpenPopup("##harmonyHearMenu");
    if(ImGui::IsItemHovered()) {
        const auto* heard = timeline.getTrack(sequence, harmonyHearTarget(timeline, sequence));
        ImGui::SetTooltip("The instrument a clicked chord plays on: %s%s", heard != nullptr ? heard->name.c_str() : "none",
                          harmony.auditionTrack.empty() ? " (automatic)" : "");
    }
    if(ImGui::BeginPopup("##harmonyHearMenu")) {
        ImGui::TextDisabled("Clicked chords play on:");
        if(ImGui::RadioButton("The selected instrument track", harmony.auditionTrack.empty())) { edit(); harmony.auditionTrack.clear(); }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("The one selected when you click (else the first instrument track)");
        ImGui::Separator();
        bool any = false;
        for(const auto& t : sequence.tracks) {
            if(t.noteGroups.empty()) continue;
            any = true;
            if(ImGui::RadioButton((t.name + "##hear" + t.id).c_str(), harmony.auditionTrack == t.id)) { edit(); harmony.auditionTrack = t.id; }
        }
        if(!any) ImGui::TextDisabled("No instrument track in this timeline.");
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    {
        const bool varOn = harmony.variation.on();
        if(varOn) ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(170, 120, 60, 255));
        if(ImGui::SmallButton("Var##harmonyVariation")) ImGui::OpenPopup("##harmonyVarMenu");
        if(varOn) ImGui::PopStyleColor();
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("Variation: random transpose, random inversion and a transposition sequencer over the chords as they play\n"
                              "(written or drawn by a Markov region). And the seed of every draw (%s).",
                              harmony.seed > 0 ? ("seed " + std::to_string(harmony.seed)).c_str() : "live: anew each pass");
    }
    if(ImGui::BeginPopup("##harmonyVarMenu")) {
        auto& v = harmony.variation;
        // Every N chords, bars or loop passes (bars kept as beats).
        auto every = [&](const char* id, int& unit, double& value) {
            static const char* units[3] = {"chords", "bars", "passes"};
            ImGui::TextUnformatted("every");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(56.0f * scale);
            float shown = unit == 1 ? static_cast<float>(value / bar) : static_cast<float>(value);
            if(ImGui::DragFloat((std::string("##every") + id).c_str(), &shown, 0.05f, unit == 1 ? 0.25f : 1.0f, 64.0f,
                                unit == 1 ? "%g" : "%.0f", ImGuiSliderFlags_AlwaysClamp)) {
                edit();
                value = unit == 1 ? std::max(1.0 / 24.0, static_cast<double>(shown) * bar) : std::max(1.0, std::round(static_cast<double>(shown)));
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(80.0f * scale);
            int u = unit;
            if(ImGui::Combo((std::string("##unit") + id).c_str(), &u, units, 3) && u != unit) {
                edit();
                // (The same span in the new unit where it reads: bars <-> beats.)
                value = u == 1 ? std::max(1.0, std::round(value)) * bar : std::max(1.0, std::round(unit == 1 ? value / bar : value));
                unit = u;
            }
        };
        auto percent = [&](const char* id, float& chance) {
            ImGui::SetNextItemWidth(90.0f * scale);
            float p = chance * 100.0f;
            if(ImGui::SliderFloat(id, &p, 0.0f, 100.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp)) { edit(); chance = p / 100.0f; }
        };
        auto integer = [&](const char* id, int& value, int lo, int hi, const char* format) {
            ImGui::SetNextItemWidth(70.0f * scale);
            int x = value;
            if(ImGui::DragInt(id, &x, 0.1f, lo, hi, format, ImGuiSliderFlags_AlwaysClamp) && x != value) { edit(); value = x; }
        };
        // The seed of every draw (here and in Markov regions).
        ImGui::TextDisabled("Seed of every draw (Variation, Markov regions):");
        integer("##harmonySeed", harmony.seed, 0, 99999, harmony.seed > 0 ? "seed %d" : "live");
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("0 (live): drawn anew each loop pass and on a seek.\nAbove 0: the same draws every pass (what counts in passes still moves on).");
        ImGui::SameLine();
        if(ImGui::SmallButton("Another##harmonySeed")) { edit(); harmony.seed = harmony.seed + 1; }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("The next seed: other draws, the same every pass");
        ImGui::SameLine();
        if(ImGui::SmallButton("Live##harmonySeed") && harmony.seed != 0) { edit(); harmony.seed = 0; }
        ImGui::Separator();
        ImGui::TextUnformatted("Random transpose");
        percent("chance##varTr", v.transposeChance);
        ImGui::SameLine(); integer("##varTrRange", v.transposeRange, 0, 24, "+-%d");
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("How far: up to this many semitones (or steps along the key) up or down");
        ImGui::SameLine(); integer("##varTrQuant", v.transposeQuantize, 1, 12, "by %d");
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("In steps of this many (5 or 7: by fourths or fifths)");
        if(bool along = v.transposeDiatonic; ImGui::Checkbox("Along the key##varTr", &along)) { edit(); v.transposeDiatonic = along; }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Steps along the key's scale (I becomes ii); off: semitones, and the keys move with the chords");
        ImGui::SameLine(); every("Tr", v.transposeUnit, v.transposeEvery);
        ImGui::Separator();
        ImGui::TextUnformatted("Random inversion");
        percent("chance##varInv", v.inversionChance);
        ImGui::SameLine(); integer("##varInvRange", v.inversionRange, 0, 3, "up to %d");
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Which chord tone the bass may be: 1 the third, 2 the fifth, 3 the seventh (chords with no slash bass)");
        ImGui::SameLine(); every("Inv", v.inversionUnit, v.inversionEvery);
        ImGui::Separator();
        ImGui::TextUnformatted("Transposition sequencer");
        {
            std::string text;
            for(int x : v.sequence) text += (text.empty() ? "" : " ") + std::to_string(x);
            char buffer[128];
            std::snprintf(buffer, sizeof(buffer), "%s", text.c_str());
            ImGui::SetNextItemWidth(160.0f * scale);
            if(ImGui::InputTextWithHint("##varSequence", "5   or   0 5 7 -2", buffer, sizeof(buffer))) {
                std::vector<int> steps;
                std::stringstream in(buffer);
                std::string word;
                while(in >> word) {
                    char* end = nullptr;
                    const long x = std::strtol(word.c_str(), &end, 10);
                    if(end != word.c_str()) steps.push_back(static_cast<int>(std::clamp(x, -24L, 24L)));
                }
                if(steps != v.sequence) { edit(); v.sequence = steps; }
            }
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Intervals added one at a time, each period, cycling (5: up a fourth every period)");
        }
        ImGui::SameLine(); integer("##varSeqMod", v.sequenceModulo, 0, 48, v.sequenceModulo > 0 ? "wrap %d" : "no wrap");
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("The sum wraps at this (12: back round the octave); 0: it keeps growing");
        if(bool along = v.sequenceDiatonic; ImGui::Checkbox("Along the key##varSeq", &along)) { edit(); v.sequenceDiatonic = along; }
        ImGui::SameLine(); every("Seq", v.sequenceUnit, v.sequenceEvery);
        ImGui::Separator();
        if(ImGui::SmallButton("Reset##harmonyVariation") && !v.defaults()) { edit(); v = {}; }
        ImGui::SameLine();
        ImGui::TextDisabled(v.on() ? "On: the row shows the pass playing." : "Off.");
        ImGui::TextDisabled("Followers hear it: Global Pitch, Follow lanes (re-pitched each pass), the Harmony node.\n"
                            "A lane an Arp writes follows the reference draw (pass 0).");
        ImGui::EndPopup();
    }
    // The palette: the key's chords at the playhead, written for a bar at the playhead's bar.
    ImGui::SetCursorScreenPos(ImVec2(min.x + 5.0f, chordTop + 2.0f * scale));
    const auto key = theory::keyAt(harmony, writeBeat);
    const auto palette = theory::diatonicChords(key, harmonySevenths);
    for(size_t i = 0; i < palette.size(); ++i) {
        if(i > 0) ImGui::SameLine(0.0f, 2.0f * scale);
        const std::string numeral = harmonybox::roman(palette[i], key);
        if(ImGui::SmallButton((numeral + "##palette" + std::to_string(i)).c_str())) {
            edit();
            theory::putChord(harmony, theory::fromChord(palette[i], writeBeat, bar));
        }
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("%s: a bar of it at %s", palette[i].name(key.flats()).c_str(),
                              playing ? "the next bar" : "the playhead's bar");
    }
    ImGui::SameLine(0.0f, 4.0f * scale);
    if(ImGui::SmallButton(harmonySevenths ? "7##paletteSize" : "3##paletteSize")) harmonySevenths = !harmonySevenths;
    if(ImGui::IsItemHovered()) ImGui::SetTooltip(harmonySevenths ? "Sevenths (click for triads)" : "Triads (click for sevenths)");
    ImGui::SetCursorScreenPos(ImVec2(min.x + 5.0f, chordTop + 2.0f * scale + ImGui::GetFontSize() + 3.0f * scale));
    // (Read once: the click flips it between the push and the pop.)
    const bool mapShown = chordMapOpen;
    if(mapShown) ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(170, 120, 60, 255));
    if(ImGui::SmallButton("Map##harmonyChordMap")) chordMapOpen = !chordMapOpen;
    if(mapShown) ImGui::PopStyleColor();
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("The chord map: the chords near one, to find a progression by ear.\n"
                                                 "Click a chord to hear it, double-click to write it, right-click to go there.");
    ImGui::SameLine(0.0f, 4.0f * scale);
    if(ImGui::SmallButton("Load##harmonyLoad")) {
        if(harmonyLoad == nullptr) harmonyLoad = std::make_shared<HarmonyLoadMenu>();
        harmonyLoad->sources = theory::progressionSources() ? theory::progressionSources()() : std::vector<theory::ProgressionSource>{};
        harmonyLoad->previews.clear();
        ImGui::OpenPopup("##harmonyLoadMenu");
    }
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Load a saved progression (ChordBox's snapshots, banks and presets) at %s",
                                                 playing ? "the next bar" : "the playhead's bar");
    if(harmonyLoad != nullptr && ImGui::BeginPopup("##harmonyLoadMenu")) {
        auto& menu = *harmonyLoad;
        if(!theory::progressionSources()) ImGui::TextDisabled("Needs ChordBox (ofxOceanodeSuperCollider).");
        else if(menu.sources.empty()) ImGui::TextDisabled("No ChordBox snapshots, banks or presets saved (data/nodeSnapshots/ChordBox).");
        if(!menu.message.empty()) { ImGui::TextDisabled("%s", menu.message.c_str()); ImGui::Separator(); }
        // Its entries by group, a submenu each.
        std::vector<std::string> groups;
        for(const auto& source : menu.sources)
            if(std::find(groups.begin(), groups.end(), source.group) == groups.end()) groups.push_back(source.group);
        bool done = false;
        for(const auto& group : groups) {
            if(done || !ImGui::BeginMenu(group.c_str())) continue;
            for(size_t i = 0; i < menu.sources.size() && !done; ++i) {
                auto& source = menu.sources[i];
                if(source.group != group) continue;
                const bool picked = ImGui::MenuItem((source.name + "##harmonyLoad" + std::to_string(i)).c_str());
                if(ImGui::IsItemHovered()) {
                    // What it would write (read once).
                    auto found = menu.previews.find(i);
                    if(found == menu.previews.end()) {
                        std::vector<theory::ProgressionItem> items;
                        harmonybox::Key key;
                        std::string note, text;
                        if(!source.load || !source.load(items, key, note)) text = "Unreadable.";
                        else {
                            text = theory::keyName(key) + ": ";
                            for(size_t k = 0; k < items.size(); ++k) {
                                if(k > 0) text += k % 8 == 0 ? "\n" : "  ";
                                text += items[k].chord.name(harmonybox::spellFlats(items[k].chord, key));
                                if(items[k].beats > 1e-6 && std::abs(items[k].beats - bar) > 1e-6) text += " (" + ofToString(items[k].beats, 2) + ")";
                            }
                            if(items.empty()) text += "no chords.";
                            if(!note.empty()) text += "\n" + note;
                        }
                        found = menu.previews.emplace(i, text).first;
                    }
                    ImGui::SetTooltip("%s\n\nLengths in beats where not a bar. Click: write it at bar %d.", found->second.c_str(),
                                      static_cast<int>(std::floor(writeBeat / bar + 1e-9)) + 1);
                }
                if(!picked) continue;
                done = true;
                std::vector<theory::ProgressionItem> items;
                harmonybox::Key key;
                std::string note;
                if(!source.load || !source.load(items, key, note) || items.empty()) {
                    menu.message = "Nothing read from " + source.name + ".";
                    continue;
                }
                edit();
                // (The key only when the track has none, as ChordBox's own To Harmony track.)
                const auto written = theory::writeProgression(harmony, items, key, writeBeat, bar, false);
                harmonySelection = written;
                harmonySelectionOf = &harmony;
                harmonySelAnchorBeat = written.empty() ? -1.0 : written.front();
                menu.message = "Last: " + std::to_string(items.size()) + " chords of " + source.name + " at bar " +
                               std::to_string(static_cast<int>(std::floor(writeBeat / bar + 1e-9)) + 1) + (note.empty() ? "." : ". " + note);
            }
            ImGui::EndMenu();
        }
        ImGui::EndPopup();
    }
    // ---- Unfolded: how it sounds, live (the chords stay as written) ----
    if(unfolded) {
        ImGui::SetCursorScreenPos(ImVec2(min.x + 5.0f, stripTop + (stripHeight - ImGui::GetFrameHeight()) * 0.5f));
        // (Named inside the field: the column can be narrow.)
        auto knob = [&](const char* id, int& value, int lo, int hi, const char* format, const char* tip) {
            ImGui::SetNextItemWidth(48.0f * scale);
            int v = value;
            if(ImGui::DragInt(id, &v, 0.08f, lo, hi, format, ImGuiSliderFlags_AlwaysClamp) && v != value) { edit(); value = v; }
            if(ImGui::IsItemClicked(ImGuiMouseButton_Right) && value != 0) { edit(); value = 0; }
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s\nDrag, or double-click to type; right-click: 0.", tip);
            ImGui::SameLine(0.0f, 4.0f * scale);
        };
        knob("##harmonyTranspose", harmony.transpose, -12, 12, "Tr %+d",
             "Transpose: semitones, chords and keys. Everything that follows the harmony moves with it\n"
             "(Global Pitch followers take the moved key and chords; their own Transpose stays yours).");
        knob("##harmonyShift", harmony.degreeShift, -7, 7, "Sh %+d",
             "Shift: each chord's notes move along the key's scale (+1: I becomes ii, V becomes vi).\n"
             "Borrowed notes stay as far off the scale as they were; keys stay.");
        knob("##harmonyInversion", harmony.inversion, 0, 3, "Inv %d",
             "Inversion: which chord tone is the bass (0 the root, 1 the third...), in chords with no slash bass.\n"
             "Heard in what voices the chord: the Harmony node's notes and bass, Fill (pad and bass), Hear, the chord brush.\n"
             "Not in a scale-snapping follower (Global Pitch), nor in a lane following as bass (it takes the root).");
        const bool negative = harmony.negative;
        if(negative) ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(170, 120, 60, 255));
        if(ImGui::SmallButton("Neg##harmonyNegative")) { edit(); harmony.negative = !harmony.negative; }
        if(negative) ImGui::PopStyleColor();
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("Negative harmony (as Global Pitch's): each chord mirrored around its key's axis,\n"
                              "between the tonic's minor and major third. In C: C becomes Cm, G7 becomes Dm7b5, F becomes Gm.");
        // The chord-change glide (beats; off: the followers keep their own).
        ImGui::SameLine(0.0f, 4.0f * scale);
        ImGui::SetNextItemWidth(52.0f * scale);
        float glide = std::max(0.0f, harmony.glide);
        const bool glideOn = harmony.glide >= 0.0f;
        if(!glideOn) ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * 0.55f);
        if(ImGui::DragFloat("##harmonyGlide", &glide, 0.01f, 0.0f, 16.0f, glideOn ? "Gl %.2g" : "Gl off", ImGuiSliderFlags_AlwaysClamp) &&
           (glide != harmony.glide)) { edit(); harmony.glide = glide; }
        if(!glideOn) ImGui::PopStyleVar();
        if(ImGui::IsItemClicked(ImGuiMouseButton_Right) && glideOn) { edit(); harmony.glide = -1.0f; }
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("Glide: beats a chord or key change takes to slide the notes its Global Pitch followers hold\n"
                              "(set as their Shift Glide, in seconds at this timeline's tempo).\n"
                              "Drag, or double-click to type; right-click: off (the followers keep their own glide).");
    }
    ImGui::PopClipRect();
    // The harmony as it sounds (what the blocks name and the keyboards show):
    // chord i of it is how chord i sounds. (After the column: its edits are in.)
    // (Drawn for the pass playing now: Markov regions and Variation move with it.)
    theory::Data heardScratch;
    const auto heardRoll = theory::rollOf(timeline.playContextOf(scopeRef()));
    const auto& heard = theory::soundingAt(harmony, heardScratch, heardRoll);

    // ---- The timeline side: keys, then chords ----
    ImGui::PushClipRect(ImVec2(zoneLeft, min.y), max, true);
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool hoverZone = ImGui::IsWindowHovered() && mouse.x >= zoneLeft && mouse.x < max.x && mouse.y >= min.y && mouse.y < max.y &&
                           !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
    // A position as a musician reads it: "bar 3", "bar 3 beat 2.5".
    auto barLabel = [&](double beat) {
        const int barIndex = static_cast<int>(std::floor(beat / bar + 1e-9));
        const double inBar = beat - barIndex * bar;
        char text[48];
        if(inBar < 1e-6) std::snprintf(text, sizeof(text), "bar %d", barIndex + 1);
        else std::snprintf(text, sizeof(text), "bar %d beat %g", barIndex + 1, std::round((inBar + 1.0) * 100.0) / 100.0);
        return std::string(text);
    };
    // Keys: each to the next; before the first, C major (greyed: none set).
    const double firstKey = heard.keys.empty() ? std::max(view.endBeat, bar) : heard.keys.front().beat;
    if(firstKey > 1e-6) {
        const float x0 = xOf(0.0), x1 = xOf(firstKey);
        dl->AddRectFilled(ImVec2(x0, keyTop), ImVec2(x1 - 1.0f, keyTop + keyHeight), IM_COL32(50, 47, 42, 255), 2.0f);
        dl->AddText(ImVec2(x0 + 4.0f, keyTop + 1.0f), IM_COL32(150, 140, 120, 200), "C major (no key set)");
    }
    for(size_t i = 0; i < heard.keys.size(); ++i) {
        const double from = heard.keys[i].beat;
        const double to = i + 1 < heard.keys.size() ? heard.keys[i + 1].beat : std::max(view.endBeat, from + bar);
        const float x0 = xOf(from), x1 = xOf(to);
        dl->AddRectFilled(ImVec2(x0, keyTop), ImVec2(x1 - 1.0f, keyTop + keyHeight), IM_COL32(70, 60, 45, 255), 2.0f);
        harmonybox::Key k; k.tonic = heard.keys[i].tonic; k.mode = heard.keys[i].mode;
        dl->AddText(ImVec2(x0 + 4.0f, keyTop + 1.0f), IM_COL32(235, 210, 160, 255), theory::keyName(k).c_str());
    }
    const bool overKeys = hoverZone && mouse.y < keyTop + keyHeight;
    if(overKeys && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        harmonyKeyBeat = view.snapBeat(beatOf(mouse.x));
        // The key block under the mouse (its start), -1: before the first key.
        harmonyKeyBlockBeat = -1.0;
        for(const auto& k : harmony.keys) if(k.beat <= beatOf(mouse.x) + 1e-9) harmonyKeyBlockBeat = k.beat;
        ImGui::OpenPopup("##harmonyKeyMenu");
    }
    if(overKeys && !ImGui::IsAnyItemActive()) ImGui::SetTooltip("Right-click: change this key (its chords move with the tonic), or a new key from here");
    if(ImGui::BeginPopup("##harmonyKeyMenu")) {
        // carry: this key's chords move with its tonic (the song is heard in
        // the new key); the second tonic menu only renames the key.
        auto keyMenus = [&](double at, const char* id, bool carry) {
            const auto here = theory::keyAt(harmony, at);
            auto tonicMenu = [&](const char* label, bool moving, const char* tip) {
                const bool open = ImGui::BeginMenu((std::string(label) + "##" + id).c_str());
                if(!open && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
                if(!open) return;
                for(int t = 0; t < 12; ++t)
                    if(ImGui::MenuItem(harmonybox::pcName(t, here.flats()).c_str(), nullptr, here.tonic == t)) {
                        edit();
                        if(moving) theory::moveKey(harmony, at, t);
                        else theory::putKey(harmony, at, t, here.mode);
                    }
                ImGui::EndMenu();
            };
            if(carry) {
                tonicMenu("Tonic", true, "This key's chords move with it: the song is heard in the new key");
                tonicMenu("Tonic, chords stay", false, "Only the key's name changes (the numerals, the palette, the scale between chords)");
            } else {
                tonicMenu("Tonic", false, "The chords from here stay as written, read in the new key");
            }
            if(ImGui::BeginMenu((std::string("Mode##") + id).c_str())) {
                for(int m = 0; m < harmonybox::NUM_MODES; ++m)
                    if(ImGui::MenuItem(harmonybox::modeNames()[m].c_str(), nullptr, here.mode == m)) {
                        edit(); theory::putKey(harmony, at, here.tonic, m);
                    }
                ImGui::EndMenu();
            }
        };
        // This key (the block under the mouse): changed where it starts.
        const double block = harmonyKeyBlockBeat < 0.0 ? 0.0 : harmonyKeyBlockBeat;
        ImGui::TextDisabled("This key (%s, from %s)", theory::keyName(theory::keyAt(harmony, block)).c_str(), barLabel(block).c_str());
        keyMenus(block, "this", true);
        if(ImGui::MenuItem("Remove this key", nullptr, false, harmonyKeyBlockBeat > 1e-6)) {
            edit();
            harmony.keys.erase(std::remove_if(harmony.keys.begin(), harmony.keys.end(),
                                              [&](const auto& k) { return std::abs(k.beat - harmonyKeyBlockBeat) < 1e-6; }), harmony.keys.end());
        }
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip(harmonyKeyBlockBeat > 1e-6 ? "The key before it goes on in its place" : "The first key stays (change it instead)");
        // Or a new key from the click (on the grid).
        if(std::abs(harmonyKeyBeat - block) > 1e-6) {
            ImGui::Separator();
            ImGui::TextDisabled("A new key from %s", barLabel(harmonyKeyBeat).c_str());
            keyMenus(harmonyKeyBeat, "new", false);
        }
        ImGui::EndPopup();
    }

    // The selected chords (by their start beats) as indices this frame, on
    // this timeline's Harmony track only. (A group drag re-selects them where
    // it puts them each frame; one chord dragged keeps its old beat until
    // the release.)
    if(harmonySelectionOf != &harmony) { harmonySelection.clear(); harmonySelectionOf = &harmony; }
    // The arrangement's keys (read before this row): Cmd+A, Cmd+C, Cmd+V.
    // Delete/Backspace removes the selected chords, with the clips' guards.
    const bool keysHere = harmonyDrag.index < 0 && !harmonyMarqueePending;
    if(std::exchange(harmonySelectAllRequested, false) && keysHere) {
        harmonySelection.clear();
        for(const auto& c : harmony.chords) harmonySelection.push_back(c.beat);
    }
    if(std::exchange(harmonyCopyRequested, false) && keysHere) {
        harmonyClipboard.clear();
        for(const auto& c : harmony.chords)
            if(std::any_of(harmonySelection.begin(), harmonySelection.end(), [&](double b) { return std::abs(b - c.beat) < 1e-6; }))
                harmonyClipboard.push_back(c);
    }
    if(std::exchange(harmonyPasteRequested, false) && keysHere && !harmonyClipboard.empty() && !timeline.isEditLocked()) {
        // At the playhead (on the grid), their spacing kept, written over
        // what they cover; then they are the selection.
        double first = harmonyClipboard.front().beat;
        for(const auto& c : harmonyClipboard) first = std::min(first, c.beat);
        const auto placed = theory::movedChords(harmonyClipboard, view.snapBeat(std::max(0.0, playheadBeat)) - first);
        edit();
        for(const auto& c : placed) theory::putChord(harmony, c);
        harmonySelection.clear();
        for(const auto& c : placed) harmonySelection.push_back(c.beat);
    }
    if(keysHere && !harmonySelection.empty() && !timeline.isEditLocked() &&
       ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive() &&
       !lastClickInEditor && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) &&
       (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false))) {
        const auto picked = [&](const theory::ChordData& c) {
            return std::any_of(harmonySelection.begin(), harmonySelection.end(), [&](double b) { return std::abs(b - c.beat) < 1e-6; });
        };
        if(std::any_of(harmony.chords.begin(), harmony.chords.end(), picked)) {
            edit();
            harmony.chords.erase(std::remove_if(harmony.chords.begin(), harmony.chords.end(), picked), harmony.chords.end());
        }
        harmonySelection.clear();
    }
    std::vector<int> selected;
    if(harmonyDrag.index < 0 || harmonyDrag.group) {
        std::vector<double> kept;
        for(const double b : harmonySelection)
            for(size_t i = 0; i < harmony.chords.size(); ++i)
                if(std::abs(harmony.chords[i].beat - b) < 1e-6 && std::find(selected.begin(), selected.end(), static_cast<int>(i)) == selected.end()) {
                    selected.push_back(static_cast<int>(i));
                    kept.push_back(harmony.chords[i].beat);
                    break;
                }
        harmonySelection = std::move(kept);
        std::sort(selected.begin(), selected.end());
    }
    auto isSelected = [&](int i) { return std::find(selected.begin(), selected.end(), i) != selected.end(); };
    // Chords: blocks with the symbol and, small, the numeral in the key.
    int hovered = -1, hoveredEdge = 0;
    const float edgeGrab = 5.0f * scale;
    for(size_t i = 0; i < harmony.chords.size(); ++i) {
        // A Markov region: its chords as drawn for this pass, inside it.
        if(harmony.chords[i].isMarkov()) {
            const auto& region = harmony.chords[i];
            const float x0 = xOf(region.beat), x1 = xOf(region.beat + region.length);
            if(x1 < zoneLeft || x0 > max.x) continue;
            const bool picked = isSelected(static_cast<int>(i));
            const bool dragged = !harmonyDrag.group && harmonyDrag.index == static_cast<int>(i);
            dl->AddRectFilled(ImVec2(x0 + 1.0f, chordTop), ImVec2(x1 - 1.0f, chordTop + chordHeight), IM_COL32(78, 58, 112, 255), 3.0f);
            dl->AddRectFilled(ImVec2(x0 + 1.0f, chordTop + chordHeight - 3.0f * scale), ImVec2(x1 - 1.0f, chordTop + chordHeight),
                              IM_COL32(190, 140, 255, 230), 2.0f);
            if(picked) dl->AddRectFilled(ImVec2(x0 + 1.0f, chordTop), ImVec2(x1 - 1.0f, chordTop + chordHeight), IM_COL32(255, 255, 255, 28), 3.0f);
            dl->AddRect(ImVec2(x0 + 1.0f, chordTop), ImVec2(x1 - 1.0f, chordTop + chordHeight),
                        picked || dragged ? IM_COL32(255, 255, 255, 220) : IM_COL32(190, 140, 255, 160), 3.0f, 0, picked ? 2.0f * scale : 1.0f);
            dl->PushClipRect(ImVec2(x0, chordTop), ImVec2(x1 - 2.0f, chordTop + chordHeight), true);
            bool any = false;
            for(const auto& drawn : heard.chords) {
                if(drawn.drawnFrom != static_cast<int>(i) || drawn.length <= 1e-9) continue;
                any = true;
                const float sx0 = xOf(drawn.beat);
                if(drawn.beat > region.beat + 1e-6)
                    dl->AddLine(ImVec2(sx0, chordTop + 3.0f * scale), ImVec2(sx0, chordTop + chordHeight - 4.0f * scale), IM_COL32(190, 140, 255, 140));
                const auto dk = theory::keyAt(heard, drawn.beat);
                dl->AddText(ImVec2(sx0 + 4.0f, chordTop + 2.0f), IM_COL32(245, 240, 255, 255), theory::symbol(drawn, dk).c_str());
                dl->AddText(ImVec2(sx0 + 4.0f, chordTop + chordHeight * 0.5f + 1.0f), IM_COL32(205, 190, 230, 200), theory::roman(drawn, dk).c_str());
            }
            if(!any) dl->AddText(ImVec2(x0 + 5.0f, chordTop + 2.0f), IM_COL32(230, 200, 255, 220), "Markov (no state reads)");
            dl->PopClipRect();
            if(hoverZone && mouse.y >= chordTop && mouse.x >= x0 && mouse.x < x1) {
                hovered = static_cast<int>(i);
                hoveredEdge = mouse.x < x0 + edgeGrab ? 1 : mouse.x > x1 - edgeGrab ? 2 : 0;
            }
            continue;
        }
        // (Named, coloured and shown as it sounds; edited as written.)
        const auto& chord = i < heard.chords.size() ? heard.chords[i] : harmony.chords[i];
        const float x0 = xOf(chord.beat), x1 = xOf(chord.beat + chord.length);
        if(x1 < zoneLeft || x0 > max.x) continue;   // (off screen: not drawn, not hovered)
        const auto k = theory::keyAt(heard, chord.beat);
        const auto c = theory::toChord(chord);
        const ImU32 fill = harmonyChordFill(c, k, chord.scale);
        const bool dragged = !harmonyDrag.group && harmonyDrag.index == static_cast<int>(i);
        const bool picked = isSelected(static_cast<int>(i));
        dl->AddRectFilled(ImVec2(x0 + 1.0f, chordTop), ImVec2(x1 - 1.0f, chordTop + chordHeight), fill, 3.0f);
        if(picked) dl->AddRectFilled(ImVec2(x0 + 1.0f, chordTop), ImVec2(x1 - 1.0f, chordTop + chordHeight), IM_COL32(255, 255, 255, 28), 3.0f);
        if(dragged || picked)
            dl->AddRect(ImVec2(x0 + 1.0f, chordTop), ImVec2(x1 - 1.0f, chordTop + chordHeight), IM_COL32(255, 255, 255, picked ? 235 : 200), 3.0f, 0,
                        picked ? 2.0f * scale : 1.0f);
        dl->PushClipRect(ImVec2(x0, chordTop), ImVec2(x1 - 2.0f, chordTop + chordHeight), true);
        dl->AddText(ImVec2(x0 + 5.0f, chordTop + 2.0f), IM_COL32(245, 245, 245, 255), theory::symbol(chord, k).c_str());
        dl->AddText(ImVec2(x0 + 5.0f, chordTop + chordHeight * 0.5f + 1.0f), IM_COL32(200, 200, 210, 200),
                    (chord.scale ? "scale  " + theory::roman(chord, k) : theory::roman(chord, k)).c_str());
        // A scale's steps, small ticks along its bottom edge (one per pitch class).
        if(chord.scale && x1 - x0 > 30.0f * scale) {
            const float tick = std::min(4.0f * scale, (x1 - x0 - 10.0f) / 12.0f);
            for(int v : theory::scaleSteps(chord))
                dl->AddRectFilled(ImVec2(x0 + 5.0f + v * tick, chordTop + chordHeight - 3.0f * scale),
                                  ImVec2(x0 + 4.0f + (v + 1) * tick, chordTop + chordHeight - 1.0f), IM_COL32(170, 230, 235, 220));
        }
        dl->PopClipRect();
        // Unfolded: an octave from C under it, its notes lit (the bass brighter).
        if(unfolded) {
            const float kbLeft = x0 + 4.0f, kbTop = stripTop + 2.0f * scale, kbBottom = stripTop + stripHeight - 2.0f * scale;
            const float kbWidth = std::min(x1 - x0 - 8.0f, 7.0f * 13.0f * scale);
            if(kbWidth >= 7.0f * 4.0f) {
                uint16_t lit = 0;
                if(chord.scale) for(int v : theory::scaleSteps(chord)) lit |= static_cast<uint16_t>(1u << harmonybox::pc(chord.root + v));
                else lit = c.mask();
                const int bassPc = chord.scale ? harmonybox::pc(chord.root) : c.bassPc();
                const ImU32 on = chord.scale ? IM_COL32(120, 215, 225, 255) : IM_COL32(240, 190, 90, 255);
                const ImU32 onBass = IM_COL32(255, 120, 70, 255);
                const float white = kbWidth / 7.0f;
                static const int whites[7] = {0, 2, 4, 5, 7, 9, 11};
                for(int w = 0; w < 7; ++w) {
                    const int p = whites[w];
                    const bool isOn = (lit >> p) & 1;
                    const ImVec2 a(kbLeft + w * white, kbTop), b(kbLeft + (w + 1) * white - 1.0f, kbBottom);
                    dl->AddRectFilled(a, b, !isOn ? IM_COL32(215, 215, 210, 255) : p == bassPc ? onBass : on, 1.0f);
                }
                // Black keys over the whites, after C, D, F, G and A.
                static const int blacks[5][2] = {{1, 1}, {3, 2}, {6, 4}, {8, 5}, {10, 6}};
                const float blackWidth = white * 0.6f, blackBottom = kbTop + (kbBottom - kbTop) * 0.6f;
                for(const auto& bk : blacks) {
                    const int p = bk[0];
                    const bool isOn = (lit >> p) & 1;
                    const float cx = kbLeft + bk[1] * white - 0.5f;
                    dl->AddRectFilled(ImVec2(cx - blackWidth * 0.5f, kbTop), ImVec2(cx + blackWidth * 0.5f, blackBottom),
                                      !isOn ? IM_COL32(30, 30, 34, 255) : p == bassPc ? onBass : on, 1.0f);
                }
            }
        }
        if(hoverZone && mouse.y >= chordTop && mouse.x >= x0 && mouse.x < x1) {
            hovered = static_cast<int>(i);
            hoveredEdge = mouse.x < x0 + edgeGrab ? 1 : mouse.x > x1 - edgeGrab ? 2 : 0;
        }
    }
    const bool overChords = hoverZone && mouse.y >= chordTop;
    if(hovered >= 0 && harmonyDrag.index < 0 && !ImGui::IsAnyItemActive() && harmony.chords[hovered].isMarkov()) {
        if(hoveredEdge != 0) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        ImGui::SetTooltip("A Markov region: its chords are drawn from its steps as it plays (%s).\n"
                          "Shown here as this pass draws them. Drag to move, its edges to resize.\n"
                          "Double-click or right-click > Edit: its steps and their jumps. Right-click > Write it out: these chords, as written ones.",
                          harmony.seed > 0 ? "seed set: the same every pass" : "live: anew each pass");
    } else if(hovered >= 0 && harmonyDrag.index < 0 && !ImGui::IsAnyItemActive()) {
        if(hoveredEdge != 0) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        ImGui::SetTooltip("Click to hear it (on the Hear track, else the selected instrument track). Drag to move, its edges to resize.\n"
                          "Shift/Cmd+click: add to or take from the selection; drag over empty space: select a span; Cmd+A: all.\n"
                          "Selected: drag one to move them all, the outer edges to stretch them all.\n"
                          "Cmd+drag: a copy (of the selection, else of this one). Delete: the selected. Cmd+C, Cmd+V: copy, paste at the playhead.\n"
                          "Wheel: root by a fifth; Shift+wheel: quality (a scale: the next scale).\n"
                          "Right-click: change, make it a scale, substitute, delete.\nDouble-click empty space: type chords or scales from there.%s",
                          harmony.transformed() && hovered < static_cast<int>(harmony.chords.size())
                              ? ("\n\nWritten " + theory::symbol(harmony.chords[hovered], theory::keyAt(harmony, harmony.chords[hovered].beat)) +
                                 "; it sounds as named here (the unfolded Harmony row's Tr, Sh, Inv, Neg).").c_str() : "");
    }
    // Hear a chord or scale (as a chord), on the Hear target, else the
    // instrument track selected when the click began (a click here clears
    // the selection before it ends), else the first whose rolls show the
    // harmony, else the first instrument track.
    auto hear = [&](const theory::ChordData& chord) {
        if(chord.isMarkov()) return;   // (its chords change: nothing to hear as one)
        const std::string target = harmonyHearTarget(timeline, sequence);
        if(target.empty()) return;
        theory::Data alone;
        // (As it sounds.)
        alone.chords = {harmony.transformed() ? theory::soundingChord(chord, theory::keyAt(harmony, chord.beat), harmony) : chord};
        timeline.audition(scopeRef(), target, theory::chordStack(alone, chord.beat, 60));
    };
    // Press a chord: Shift adds every chord from the last one clicked to it;
    // Cmd on an edge toggles it in the selection; else a drag,
    // of the whole selection when it is part of one (on a body, or the
    // selection's outer edges: an inner edge resizes just that chord).
    if(hovered >= 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        const auto& io = ImGui::GetIO();
        const auto& chord = harmony.chords[hovered];
        harmonyPressTrack = selectedTracks.size() == 1 ? *selectedTracks.begin() : std::string();
        // (On macOS ImGui reads Cmd as Ctrl.)
        const bool command = io.KeyCtrl || io.KeySuper;
        const bool anchored = std::any_of(harmony.chords.begin(), harmony.chords.end(),
                                          [&](const auto& c) { return std::abs(c.beat - harmonySelAnchorBeat) < 1e-6; });
        if(io.KeyShift && anchored) {
            const double low = std::min(harmonySelAnchorBeat, chord.beat), high = std::max(harmonySelAnchorBeat, chord.beat);
            for(const auto& c : harmony.chords)
                if(c.beat >= low - 1e-6 && c.beat <= high + 1e-6 &&
                   std::none_of(harmonySelection.begin(), harmonySelection.end(), [&](double b) { return std::abs(b - c.beat) < 1e-6; }))
                    harmonySelection.push_back(c.beat);
        } else if(io.KeyShift || (command && hoveredEdge != 0)) {
            const auto found = std::find_if(harmonySelection.begin(), harmonySelection.end(), [&](double b) { return std::abs(b - chord.beat) < 1e-6; });
            if(found != harmonySelection.end()) harmonySelection.erase(found);
            else harmonySelection.push_back(chord.beat);
            harmonySelAnchorBeat = chord.beat;
        } else if(command) {
            // Cmd on a body, as on a clip: drag out a copy of the selection
            // (else of this chord). Toggled on a release that did not move.
            harmonyDrag = {hovered, 0, beatOf(mouse.x), chord.beat, chord.length};
            harmonyDrag.group = harmonyDrag.duplicate = true;
            harmonyDrag.members = isSelected(hovered) ? selected : std::vector<int>{hovered};
            harmonyDrag.base = harmony.chords;
            for(int m : harmonyDrag.members) harmonyDrag.originals.push_back(harmony.chords[m]);
        } else {
            harmonySelAnchorBeat = chord.beat;
            harmonyDrag = {hovered, hoveredEdge, beatOf(mouse.x), chord.beat, chord.length};
            const bool outer = hoveredEdge == 0 || (!selected.empty() && ((hoveredEdge == 1 && hovered == selected.front()) ||
                                                                          (hoveredEdge == 2 && hovered == selected.back())));
            if(isSelected(hovered) && selected.size() > 1 && outer) {
                harmonyDrag.group = true;
                harmonyDrag.members = selected;
                harmonyDrag.base = harmony.chords;
                for(int m : selected) harmonyDrag.originals.push_back(harmony.chords[m]);
            } else if(!isSelected(hovered)) harmonySelection = {chord.beat};
        }
    }
    if(harmonyDrag.index >= 0 && harmonyDrag.group) {
        // The selection together: moved (one shift for all), or stretched
        // around its other outer edge; written over the chords as they were
        // at the press (what it covers of the others goes), still selected.
        if(ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if(ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f)) {
                if(!harmonyDrag.moved) edit();   // (the click's gesture: one undo step)
                harmonyDrag.moved = true;
                const double delta = beatOf(mouse.x) - harmonyDrag.grabBeat;
                std::vector<theory::ChordData> placed;
                if(harmonyDrag.mode == 0) {
                    placed = theory::movedChords(harmonyDrag.originals, view.snapBeat(harmonyDrag.beat + delta) - harmonyDrag.beat);
                } else {
                    const double grabbed = harmonyDrag.mode == 1 ? harmonyDrag.beat : harmonyDrag.beat + harmonyDrag.length;
                    placed = theory::stretchedChords(harmonyDrag.originals, harmonyDrag.mode == 1, view.snapBeat(grabbed + delta),
                                                     std::max(1.0 / 24.0, view.editIncrement()));
                }
                harmony.chords = harmonyDrag.base;
                if(harmonyDrag.duplicate) {
                    // The copies over the chords as they were (the originals stay where not covered).
                    auto sorted = placed;
                    std::sort(sorted.begin(), sorted.end(), [](const auto& x, const auto& y) { return x.beat < y.beat; });
                    for(const auto& c : sorted) theory::putChord(harmony, c);
                } else theory::placeChords(harmony, harmonyDrag.members, placed);
                harmonySelection.clear();
                for(const auto& c : placed) harmonySelection.push_back(c.beat);
            }
        } else {
            if(harmonyDrag.duplicate && !harmonyDrag.moved) {
                // Cmd+click: this chord in or out of the selection.
                const auto found = std::find_if(harmonySelection.begin(), harmonySelection.end(),
                                                [&](double b) { return std::abs(b - harmonyDrag.beat) < 1e-6; });
                if(found != harmonySelection.end()) harmonySelection.erase(found);
                else harmonySelection.push_back(harmonyDrag.beat);
                harmonySelAnchorBeat = harmonyDrag.beat;
            } else
            // A click on one of them (not moved): that one alone, heard.
            if(!harmonyDrag.moved && harmonyDrag.index < static_cast<int>(harmony.chords.size())) {
                harmonySelection = {harmony.chords[harmonyDrag.index].beat};
                hear(harmony.chords[harmonyDrag.index]);
            }
            harmonyDrag = {};
        }
    } else if(harmonyDrag.index >= 0) {
        // One chord: move or resize, on the grid.
        if(harmonyDrag.index < static_cast<int>(harmony.chords.size()) && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            // Nothing moves until the mouse does (a click only plays it).
            if(ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f)) {
                auto& chord = harmony.chords[harmonyDrag.index];
                const double delta = beatOf(mouse.x) - harmonyDrag.grabBeat;
                // (Never longer than it was for a grid coarser than it.)
                const double minimum = std::min(harmonyDrag.length, std::max(1.0 / 24.0, view.editIncrement()));
                if(harmonyDrag.mode == 0) chord.beat = std::max(0.0, view.snapBeat(harmonyDrag.beat + delta));
                else if(harmonyDrag.mode == 2)
                    chord.length = std::max(minimum, view.snapBeat(harmonyDrag.beat + harmonyDrag.length + delta) - chord.beat);
                else {
                    const double end = harmonyDrag.beat + harmonyDrag.length;
                    chord.beat = std::clamp(view.snapBeat(harmonyDrag.beat + delta), 0.0, std::max(0.0, end - minimum));
                    chord.length = std::max(minimum, end - chord.beat);
                }
            }
        } else {
            // Released: it takes its place (what it covers of the others goes).
            if(harmonyDrag.index < static_cast<int>(harmony.chords.size())) {
                const auto moved = harmony.chords[harmonyDrag.index];
                // A click (not moved): hear it.
                if(std::abs(moved.beat - harmonyDrag.beat) < 1e-9 && std::abs(moved.length - harmonyDrag.length) < 1e-9) hear(moved);
                harmony.chords.erase(harmony.chords.begin() + harmonyDrag.index);
                theory::putChord(harmony, moved);
                // Still selected where it went (in a selection, the rest stay with it).
                const auto found = std::find_if(harmonySelection.begin(), harmonySelection.end(),
                                                [&](double b) { return std::abs(b - harmonyDrag.beat) < 1e-6; });
                if(found != harmonySelection.end()) *found = moved.beat;
                else harmonySelection = {moved.beat};
            }
            harmonyDrag = {};
        }
    }
    // Drag over empty chord space: a box that selects the chords it spans
    // (Shift/Cmd adds to the selection); a plain click there drops it.
    if(overChords && hovered < 0 && harmonyDrag.index < 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        const auto& io = ImGui::GetIO();
        harmonyMarqueePending = true;
        harmonyMarqueeActive = false;
        harmonyMarqueeStartX = mouse.x;
        harmonyMarqueeAdditive = io.KeyShift || io.KeySuper || io.KeyCtrl;
    }
    if(harmonyMarqueePending) {
        const float bx0 = std::min(harmonyMarqueeStartX, mouse.x), bx1 = std::max(harmonyMarqueeStartX, mouse.x);
        const double b0 = beatOf(bx0), b1 = beatOf(bx1);
        auto spanned = [&](const theory::ChordData& c) { return c.beat < b1 - 1e-9 && c.beat + c.length > b0 + 1e-9; };
        if(ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if(!harmonyMarqueeActive && std::abs(mouse.x - harmonyMarqueeStartX) >= std::max(4.0f, ImGui::GetIO().MouseDragThreshold))
                harmonyMarqueeActive = true;
            if(harmonyMarqueeActive) {
                for(const auto& c : harmony.chords)
                    if(spanned(c))
                        dl->AddRectFilled(ImVec2(xOf(c.beat) + 1.0f, chordTop), ImVec2(xOf(c.beat + c.length) - 1.0f, chordTop + chordHeight),
                                          IM_COL32(255, 255, 255, 60), 3.0f);
                dl->AddRectFilled(ImVec2(bx0, chordTop), ImVec2(bx1, chordTop + chordHeight), IM_COL32(120, 170, 255, 40));
                dl->AddRect(ImVec2(bx0, chordTop), ImVec2(bx1, chordTop + chordHeight), IM_COL32(150, 190, 255, 200));
            }
        } else {
            if(!harmonyMarqueeAdditive) harmonySelection.clear();
            if(harmonyMarqueeActive)
                for(const auto& c : harmony.chords)
                    if(spanned(c) && std::none_of(harmonySelection.begin(), harmonySelection.end(), [&](double b) { return std::abs(b - c.beat) < 1e-6; }))
                        harmonySelection.push_back(c.beat);
            harmonyMarqueePending = harmonyMarqueeActive = false;
        }
    }
    // A plain click elsewhere in the timeline (not on this row) drops the
    // selection; not one on a selected clip, which drags the chords with it.
    // (clipScreenRects: the clips as last frame drew them; refilled after this row.)
    const bool onSelectedClip = std::any_of(clipScreenRects.begin(), clipScreenRects.end(), [&](const auto& rect) {
        return mouse.x >= rect.x1 && mouse.x <= rect.x2 && mouse.y >= rect.y1 && mouse.y <= rect.y2 &&
               selectedClips.count({rect.trackId, rect.clipId}) > 0;
    });
    if(!harmonySelection.empty() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::GetIO().KeyShift &&
       !ImGui::GetIO().KeySuper && !ImGui::GetIO().KeyCtrl && !onSelectedClip && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) &&
       !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) &&
       !(mouse.x >= min.x && mouse.x < max.x && mouse.y >= min.y && mouse.y < max.y))
        harmonySelection.clear();
    // Wheel: the root by a fifth; with Shift, the quality. (The view's wheel
    // leaves it alone while the mouse is over a region; macOS turns
    // Shift+wheel into a horizontal one.)
    if(hovered >= 0) harmonyWheelFrame = ImGui::GetFrameCount();
    if(hovered >= 0 && ImGui::GetIO().KeyShift && std::abs(ImGui::GetIO().MouseWheel) < 0.001f)
        ImGui::GetIO().MouseWheel = ImGui::GetIO().MouseWheelH;
    if(hovered >= 0 && !harmony.chords[hovered].isMarkov() && std::abs(ImGui::GetIO().MouseWheel) > 0.001f) {
        static const char* qualities[] = {"", "m", "7", "maj7", "m7", "sus4", "sus2", "dim", "m7b5", "add9", "m9", "9"};
        constexpr int count = sizeof(qualities) / sizeof(qualities[0]);
        edit();
        auto& chord = harmony.chords[hovered];
        auto c = theory::toChord(chord);
        const int step = ImGui::GetIO().MouseWheel > 0.0f ? 1 : -1;
        if(chord.scale) {
            // A scale: its root by a fifth, or (Shift) the next scale of the list.
            auto steps = theory::scaleSteps(chord);
            int root = chord.root;
            if(ImGui::GetIO().KeyShift) {
                const auto& types = theory::scaleTypes();
                const int n = static_cast<int>(types.size());
                int at = -1;
                for(int t = 0; t < n; ++t) if(types[t].steps == steps) at = t;
                steps = types[((at + step) % n + n) % n].steps;
            } else root += 7 * step;
            chord = theory::fromScale(root, steps, chord.beat, chord.length);
            ImGui::GetIO().MouseWheel = 0.0f;
        } else if(ImGui::GetIO().KeyShift) {
            int at = 0;
            for(int q = 0; q < count; ++q) if(c.quality == qualities[q]) at = q;
            c = harmonybox::makeChord(c.root, qualities[((at + step) % count + count) % count], c.bass);
        } else {
            c = harmonybox::fromIntervals(c.root + 7 * step, c.iv, -1);
        }
        if(!chord.scale) chord = theory::fromChord(c, chord.beat, chord.length);
        ImGui::GetIO().MouseWheel = 0.0f;   // (the view doesn't scroll as well)
        ImGui::GetIO().MouseWheelH = 0.0f;
    }
    // Pick a region from lists: its root, a chord quality or a scale, and a
    // chord's bass. True when changed (`region` keeps its beat and length).
    auto pickRegion = [&](theory::ChordData& region, const harmonybox::Key& k) {
        bool changed = false;
        const bool flats = k.flats();
        ImGui::SetNextItemWidth(64.0f * scale);
        if(ImGui::BeginCombo("##pickRoot", harmonybox::pcName(harmonybox::pc(region.root), flats).c_str())) {
            for(int r = 0; r < 12; ++r) {
                const int pitch = harmonybox::pc(k.tonic + r);   // from the key's tonic up
                const std::string label = harmonybox::pcName(pitch, flats) + (k.contains(pitch) ? "" : "  (outside the key)");
                if(ImGui::Selectable(label.c_str(), harmonybox::pc(region.root) == pitch)) {
                    if(region.scale) region = theory::fromScale(pitch, theory::scaleSteps(region), region.beat, region.length);
                    else region = theory::fromChord(harmonybox::fromIntervals(pitch, region.intervals, region.bass), region.beat, region.length);
                    changed = true;
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        const std::string kindLabel = region.scale ? theory::scaleName(theory::scaleSteps(region))
                                                   : (region.quality.empty() ? std::string("major") : region.quality);
        ImGui::SetNextItemWidth(150.0f * scale);
        if(ImGui::BeginCombo("##pickKind", kindLabel.c_str(), ImGuiComboFlags_HeightLarge)) {
            ImGui::TextDisabled("Chords");
            std::vector<std::string> seen;
            for(const auto& q : harmonybox::qualities()) {
                if(std::find(seen.begin(), seen.end(), q.name) != seen.end()) continue;
                seen.push_back(q.name);
                const std::string label = (q.name.empty() ? std::string("major") : q.name) + "##q" + q.name;
                if(ImGui::Selectable(label.c_str(), !region.scale && region.quality == q.name)) {
                    region = theory::fromChord(harmonybox::makeChord(region.root, q.name, region.scale ? -1 : region.bass), region.beat, region.length);
                    changed = true;
                }
            }
            ImGui::Separator();
            ImGui::TextDisabled("Scales");
            const auto steps = region.scale ? theory::scaleSteps(region) : std::vector<int>();
            for(const auto& type : theory::scaleTypes())
                if(ImGui::Selectable((std::string(type.name) + "##s").c_str(), region.scale && steps == type.steps)) {
                    region = theory::fromScale(region.root, type.steps, region.beat, region.length);
                    changed = true;
                }
            ImGui::EndCombo();
        }
        if(!region.scale) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(64.0f * scale);
            const std::string bassLabel = region.bass < 0 ? std::string("/ root") : "/ " + harmonybox::pcName(harmonybox::pc(region.bass), flats);
            if(ImGui::BeginCombo("##pickBass", bassLabel.c_str())) {
                if(ImGui::Selectable("its root", region.bass < 0)) { region.bass = -1; changed = true; }
                for(int r = 0; r < 12; ++r) {
                    const int pitch = harmonybox::pc(k.tonic + r);
                    if(pitch == harmonybox::pc(region.root)) continue;
                    if(ImGui::Selectable(("/ " + harmonybox::pcName(pitch, flats)).c_str(), region.bass == pitch)) {
                        region.bass = pitch;
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Its bass (a slash chord)");
        }
        // Its notes on an octave of keys: click one to add or take it away,
        // right-click one to make it the root. Heard as it changes.
        {
            std::set<int> pcs;
            pcs.insert(harmonybox::pc(region.root));
            for(int v : region.intervals) pcs.insert(harmonybox::pc(region.root + v));
            const float keyW = 15.0f * scale, keyH = 44.0f * scale, blackW = keyW * 0.62f, blackH = keyH * 0.6f;
            static const int whitePcs[7] = {0, 2, 4, 5, 7, 9, 11};
            static const int blackPcs[5] = {1, 3, 6, 8, 10};
            static const int blackAfter[5] = {0, 1, 3, 4, 5};   // the white key each black one sits after
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            ImGui::InvisibleButton("##pickKeys", ImVec2(keyW * 7.0f, keyH), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
            const bool leftClick = ImGui::IsItemClicked(ImGuiMouseButton_Left), rightClick = ImGui::IsItemClicked(ImGuiMouseButton_Right);
            const bool keysHovered = ImGui::IsItemHovered();
            auto blackRect = [&](int i) {
                const float x = origin.x + keyW * static_cast<float>(blackAfter[i] + 1) - blackW * 0.5f;
                return std::make_pair(ImVec2(x, origin.y), ImVec2(x + blackW, origin.y + blackH));
            };
            // The key under the mouse (black ones over white), -1 none.
            int under = -1;
            if(keysHovered) {
                const ImVec2 m = ImGui::GetIO().MousePos;
                for(int i = 0; i < 5 && under < 0; ++i) {
                    const auto r = blackRect(i);
                    if(m.x >= r.first.x && m.x < r.second.x && m.y >= r.first.y && m.y < r.second.y) under = blackPcs[i];
                }
                if(under < 0) under = whitePcs[std::clamp(static_cast<int>((m.x - origin.x) / keyW), 0, 6)];
            }
            ImDrawList* kdl = ImGui::GetWindowDrawList();
            const int rootPc = harmonybox::pc(region.root), bassPc = region.scale || region.bass < 0 ? -1 : harmonybox::pc(region.bass);
            auto keyColor = [&](int p, bool black) {
                if(p == rootPc) return IM_COL32(255, 180, 70, 255);
                if(pcs.count(p)) return black ? IM_COL32(190, 120, 40, 255) : IM_COL32(240, 200, 130, 255);
                return black ? IM_COL32(30, 30, 34, 255) : IM_COL32(215, 215, 220, 255);
            };
            for(int i = 0; i < 7; ++i) {
                const ImVec2 a(origin.x + keyW * i, origin.y), b(origin.x + keyW * (i + 1) - 1.0f, origin.y + keyH);
                kdl->AddRectFilled(a, b, keyColor(whitePcs[i], false), 2.0f);
                if(under == whitePcs[i]) kdl->AddRect(a, b, IM_COL32(120, 170, 255, 255), 2.0f, 0, 1.5f);
            }
            for(int i = 0; i < 5; ++i) {
                const auto r = blackRect(i);
                kdl->AddRectFilled(r.first, r.second, keyColor(blackPcs[i], true), 2.0f);
                if(under == blackPcs[i]) kdl->AddRect(r.first, r.second, IM_COL32(120, 170, 255, 255), 2.0f, 0, 1.5f);
            }
            // The bass of a slash chord: a dot at the foot of its key.
            if(bassPc >= 0) {
                float cx = 0.0f, cy = origin.y + keyH - 6.0f * scale;
                for(int i = 0; i < 7; ++i) if(whitePcs[i] == bassPc) cx = origin.x + keyW * (i + 0.5f);
                for(int i = 0; i < 5; ++i) if(blackPcs[i] == bassPc) { const auto r = blackRect(i); cx = (r.first.x + r.second.x) * 0.5f; cy = r.second.y - 5.0f * scale; }
                kdl->AddCircleFilled(ImVec2(cx, cy), 2.5f * scale, IM_COL32(60, 110, 220, 255));
            }
            if(keysHovered)
                ImGui::SetTooltip("Click a key: add it or take it away. Right-click: make it the root.\n"
                                  "(The root, in orange, stays; a blue dot marks a slash bass.)");
            if(under >= 0 && (leftClick || rightClick)) {
                int root = rootPc;
                if(rightClick) { root = under; pcs.insert(under); }
                else if(under != rootPc) { if(!pcs.erase(under)) pcs.insert(under); }
                std::vector<int> steps;
                for(int p : pcs) steps.push_back(harmonybox::pc(p - root));
                std::sort(steps.begin(), steps.end());
                if(region.scale) region = theory::fromScale(root, steps, region.beat, region.length);
                else {
                    const int bass = region.bass < 0 || harmonybox::pc(region.bass) == root ? -1 : region.bass;
                    region = theory::fromChord(harmonybox::fromIntervals(root, steps, bass), region.beat, region.length);
                }
                changed = true;
                hear(region);
            }
        }
        return changed;
    };
    // A Markov region from chords (their span): its states those chords (as
    // numerals where they read back the same), any to any other; from one
    // chord, the key's chords on its seven degrees, a step each.
    auto makeMarkov = [&](std::vector<int> members) {
        members.erase(std::remove_if(members.begin(), members.end(), [&](int m) {
            return m < 0 || m >= static_cast<int>(harmony.chords.size()) || harmony.chords[m].isMarkov(); }), members.end());
        if(members.empty()) return;
        std::sort(members.begin(), members.end());
        double from = harmony.chords[members.front()].beat, to = from;
        for(int m : members) { from = std::min(from, harmony.chords[m].beat); to = std::max(to, harmony.chords[m].beat + harmony.chords[m].length); }
        const auto k = theory::keyAt(harmony, from);
        auto textOf = [&](const theory::ChordData& c) {
            if(c.scale) return theory::symbol(c, k);
            const std::string numeral = theory::roman(c, k);
            theory::ChordData back;
            if(theory::parseRegion(numeral, k, 0.0, 1.0, back) && !back.scale && back.root == c.root && back.intervals == c.intervals &&
               back.bass == c.bass) return numeral;
            return theory::symbol(c, k);
        };
        ofxOceanodeTimelineHarmonyMarkov m;
        if(members.size() == 1) {
            m.step = std::min(bar, to - from);
            for(const auto& c : theory::diatonicChords(k, harmonySevenths)) {
                ofxOceanodeTimelineHarmonyMarkovState st;
                st.text = harmonybox::roman(c, k);
                m.states.push_back(st);
            }
        } else {
            m.step = harmony.chords[members.front()].length;
            for(int i : members) {
                ofxOceanodeTimelineHarmonyMarkovState st;
                st.text = textOf(harmony.chords[i]);
                // (A numeral the key's choices list is picked; anything else is typed.)
                bool listed = false;
                for(const auto& group : theory::stepChoices(k)) listed |= std::find(group.second.begin(), group.second.end(), st.text) != group.second.end();
                st.typed = !listed;
                if(std::any_of(m.states.begin(), m.states.end(), [&](const auto& x) { return x.text == st.text; })) continue;
                m.states.push_back(st);
            }
        }
        const size_t n = m.states.size();
        for(size_t a = 0; a < n; ++a) {
            m.states[a].weights.assign(n, 1.0f);
            if(n > 1) m.states[a].weights[a] = 0.0f;
        }
        edit();
        theory::ChordData region;
        region.beat = from;
        region.length = to - from;
        region.root = k.tonic;
        region.markov = {m};
        for(auto it = members.rbegin(); it != members.rend(); ++it) harmony.chords.erase(harmony.chords.begin() + *it);
        theory::putChord(harmony, region);
        harmonySelection = {from};
    };
    // A Markov region's chords as this pass draws them, written in its place.
    auto writeOut = [&](int index) {
        if(index < 0 || index >= static_cast<int>(harmony.chords.size()) || !harmony.chords[index].isMarkov()) return;
        auto drawn = theory::drawRegion(harmony, static_cast<size_t>(index), heardRoll);
        edit();
        harmony.chords.erase(harmony.chords.begin() + index);
        for(auto c : drawn) { c.drawnFrom = -1; theory::putChord(harmony, c); }
    };
    // Double-click a Markov region: its editor.
    if(hovered >= 0 && harmony.chords[hovered].isMarkov() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        harmonyMarkovBeat = harmony.chords[hovered].beat;
        openHarmonyMarkov = true;
    }
    // Right-click a chord: change it, delete it.
    if(hovered >= 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        harmonyMenuIndex = hovered;
        std::snprintf(harmonyText, sizeof(harmonyText), "%s", theory::symbol(harmony.chords[hovered], theory::keyAt(harmony, harmony.chords[hovered].beat)).c_str());
        ImGui::OpenPopup("##harmonyChordMenu");
    }
    if(ImGui::BeginPopup("##harmonyChordMenu")) {
        if(harmonyMenuIndex >= 0 && harmonyMenuIndex < static_cast<int>(harmony.chords.size()) && harmony.chords[harmonyMenuIndex].isMarkov()) {
            const auto& region = harmony.chords[harmonyMenuIndex];
            ImGui::TextDisabled("Markov region (%d steps)", static_cast<int>(region.markov.front().states.size()));
            if(ImGui::MenuItem("Edit its steps...")) {
                harmonyMarkovBeat = region.beat;
                openHarmonyMarkov = true;
            }
            if(ImGui::MenuItem("Write it out")) { writeOut(harmonyMenuIndex); harmonyMenuIndex = -1; }
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Its chords as this pass draws them (shown in it), as written chords in its place");
            if(harmonyMenuIndex >= 0 && ImGui::MenuItem("Delete")) {
                edit();
                harmony.chords.erase(harmony.chords.begin() + harmonyMenuIndex);
                harmonyMenuIndex = -1;
            }
        } else if(harmonyMenuIndex >= 0 && harmonyMenuIndex < static_cast<int>(harmony.chords.size())) {
            auto& chord = harmony.chords[harmonyMenuIndex];
            {
                const auto k = theory::keyAt(harmony, chord.beat);
                auto picked = chord;
                ImGui::TextDisabled("Root, chord or scale, bass:");
                if(pickRegion(picked, k)) {
                    edit();
                    harmony.chords[harmonyMenuIndex] = picked;
                    std::snprintf(harmonyText, sizeof(harmonyText), "%s", theory::symbol(picked, k).c_str());
                }
            }
            ImGui::TextDisabled("Or type it (Dm7, ii7, C dorian, D [0 2 4 7 9]; Enter):");
            if(ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
            ImGui::SetNextItemWidth(200.0f * scale);
            if(ImGui::InputText("##harmonyChordText", harmonyText, sizeof(harmonyText), ImGuiInputTextFlags_EnterReturnsTrue)) {
                theory::ChordData region;
                if(theory::parseRegion(harmonyText, theory::keyAt(harmony, chord.beat), chord.beat, chord.length, region)) {
                    edit();
                    chord = region;
                    harmonyTypeError.clear();
                    ImGui::CloseCurrentPopup();
                } else harmonyTypeError = harmonyText;
            }
            if(ImGui::IsWindowAppearing()) harmonyTypeError.clear();
            if(!harmonyTypeError.empty())
                ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "\"%s\" is not a chord or a scale", harmonyTypeError.c_str());
            // A scale on its root instead (or back to a chord).
            if(ImGui::BeginMenu(chord.scale ? "Another scale" : "Make it a scale")) {
                const auto k = theory::keyAt(harmony, chord.beat);
                const auto steps = chord.scale ? theory::scaleSteps(chord) : std::vector<int>();
                if(!chord.scale) {
                    const auto c = theory::toChord(chord);
                    std::vector<int> own;
                    for(float d : harmonybox::chordScale(c, k)) own.push_back(static_cast<int>(d));
                    if(ImGui::MenuItem(("Its own scale (" + theory::scaleName(theory::scaleSteps(theory::fromScale(c.root, own, 0, 1))) + ")").c_str())) {
                        edit();
                        chord = theory::fromScale(c.root, own, chord.beat, chord.length);
                    }
                    if(ImGui::IsItemHovered()) ImGui::SetTooltip("The key's scale bent to the chord, as Snap and Follow as Scale take it now");
                    ImGui::Separator();
                }
                const std::string rootName = harmonybox::pcName(harmonybox::pc(chord.root), k.flats());
                for(const auto& type : theory::scaleTypes())
                    if(ImGui::MenuItem((rootName + " " + type.name).c_str(), nullptr, chord.scale && steps == type.steps)) {
                        edit();
                        chord = theory::fromScale(chord.root, type.steps, chord.beat, chord.length);
                    }
                ImGui::EndMenu();
            }
            if(chord.scale) {
                const auto c = theory::toChord(chord);
                const auto k = theory::keyAt(harmony, chord.beat);
                if(ImGui::MenuItem(("Back to a chord: " + c.name(k.flats())).c_str())) {
                    edit();
                    chord = theory::fromChord(c, chord.beat, chord.length);
                }
                if(ImGui::IsItemHovered()) ImGui::SetTooltip("Its 1-3-5(-7), what a pad, the brush, the arp and Follow as Chord play of it");
            }
            if(ImGui::BeginMenu("Substitute", !chord.scale)) {
                const auto k = theory::keyAt(harmony, chord.beat);
                for(const auto& sub : theory::substitutes(chord)) {
                    // (Before it: in the first half of its time, so it must be two grid steps long.)
                    const bool fits = !sub.before || chord.length > 2.0 * view.editIncrement();
                    const bool picked = ImGui::MenuItem((sub.label + ": " + sub.chord.name(k.flats())).c_str(), nullptr, false, fits);
                    if(!fits && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                        ImGui::SetTooltip("Too short to share with another chord: make it longer, or a finer grid");
                    if(!picked) continue;
                    edit();
                    if(sub.before && chord.length > 2.0 * view.editIncrement()) {
                        // The first half of its time to its secondary dominant.
                        const double half = view.snapBeat(chord.length * 0.5);
                        theory::putChord(harmony, theory::fromChord(sub.chord, chord.beat, std::max(view.editIncrement(), half)));
                    } else if(!sub.before) {
                        chord = theory::fromChord(sub.chord, chord.beat, chord.length);
                    }
                    harmonyMenuIndex = -1;
                    break;
                }
                ImGui::EndMenu();
            }
            if(harmonyMenuIndex >= 0) {
                std::vector<int> members = isSelected(harmonyMenuIndex) && selected.size() > 1 ? selected : std::vector<int>{harmonyMenuIndex};
                const std::string label = members.size() > 1 ? "Make a Markov region of the " + std::to_string(members.size()) + " selected"
                                                             : std::string("Make a Markov region here");
                if(ImGui::MenuItem(label.c_str())) {
                    makeMarkov(members);
                    harmonyMarkovBeat = harmony.chords.empty() ? -1.0 : harmonySelection.empty() ? -1.0 : harmonySelection.front();
                    openHarmonyMarkov = harmonyMarkovBeat >= 0.0;
                    harmonyMenuIndex = -1;
                }
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip(members.size() > 1 ? "Their span, drawn as it plays: these chords as its steps, any to any other (edit the jumps)"
                                                         : "Its span, drawn as it plays: the key's seven chords as its steps, a bar each (edit them)");
            }
            if(harmonyMenuIndex >= 0 && ImGui::MenuItem("Delete")) {
                edit();
                harmony.chords.erase(harmony.chords.begin() + harmonyMenuIndex);
                harmonyMenuIndex = -1;
            }
        } else ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    // Double-click empty space: type chords from there.
    if(overChords && hovered < 0 && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        harmonyTypeBeat = view.snapBeat(beatOf(mouse.x));
        openHarmonyType = true;
    }
    if(std::exchange(openHarmonyType, false)) {
        harmonyText[0] = '\0';
        ImGui::OpenPopup("##harmonyTypeMenu");
    }
    if(ImGui::BeginPopup("##harmonyTypeMenu")) {
        ImGui::TextDisabled("Chords or scales from %s (Enter):", barLabel(harmonyTypeBeat).c_str());
        if(ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(320.0f * scale);
        if(ImGui::InputTextWithHint("##harmonyTyped", "Dm7 G7 | Cmaj7 Am7 |  or  ii7 V7 | I vi  or  C dorian | F lydian", harmonyText, sizeof(harmonyText),
                                    ImGuiInputTextFlags_EnterReturnsTrue)) {
            int unread = 0;
            std::vector<std::string> words;
            const auto typed = theory::typeChords(harmony, harmonyText, harmonyTypeBeat, bar, &unread, &words);
            if(!typed.empty()) {
                edit();
                for(const auto& chord : typed) theory::putChord(harmony, chord);
            }
            harmonyTypeError.clear();
            for(const auto& word : words) harmonyTypeError += (harmonyTypeError.empty() ? "" : ", ") + word;
            if(unread == 0) ImGui::CloseCurrentPopup();
        }
        if(ImGui::IsWindowAppearing()) harmonyTypeError.clear();
        if(!harmonyTypeError.empty())
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "Not read (the rest was written): %s", harmonyTypeError.c_str());
        ImGui::TextDisabled("Bars split by |; without, one chord a bar. A scale: a root and its name\n"
                            "(C dorian, ii:phrygian, D whole tone) or its steps (Eb [0 2 4 7 9]).");
        ImGui::Separator();
        // Or picked from lists, a bar at a time.
        {
            const auto k = theory::keyAt(harmony, harmonyTypeBeat);
            if(ImGui::IsWindowAppearing()) harmonyPick = theory::fromChord(harmonybox::makeChord(k.tonic, ""), 0.0, bar);
            ImGui::TextDisabled("Or pick one (a bar at %s):", barLabel(harmonyTypeBeat).c_str());
            pickRegion(harmonyPick, k);
            ImGui::SameLine();
            if(ImGui::Button("Insert")) {
                edit();
                auto region = harmonyPick;
                region.beat = harmonyTypeBeat;
                region.length = bar;
                theory::putChord(harmony, region);
                harmonyTypeBeat += bar;   // (the next one after it)
            }
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Writes it for a bar, then moves on a bar: pick and Insert again for the next");
        }
        if(ImGui::BeginMenu("Progressions")) {
            for(const auto& [name, numerals] : theory::progressions())
                if(ImGui::MenuItem(name.c_str())) {
                    const auto typed = theory::typeChords(harmony, numerals, harmonyTypeBeat, bar);
                    edit();
                    for(const auto& chord : typed) theory::putChord(harmony, chord);
                    ImGui::CloseCurrentPopup();
                }
            ImGui::EndMenu();
        }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("A common progression in the key there, one chord a bar, from beat %.2f", harmonyTypeBeat);
        ImGui::EndPopup();
    }
    // ---- The Markov region editor: a card per step, each its chord or
    // scale and a multislider of how likely each step comes after it.
    if(std::exchange(openHarmonyMarkov, false)) ImGui::OpenPopup("##harmonyMarkovEditor");
    if(ImGui::BeginPopup("##harmonyMarkovEditor")) {
        int index = -1;
        for(size_t i = 0; i < harmony.chords.size(); ++i)
            if(harmony.chords[i].isMarkov() && std::abs(harmony.chords[i].beat - harmonyMarkovBeat) < 1e-6) index = static_cast<int>(i);
        if(index < 0) {
            ImGui::TextDisabled("That Markov region is gone.");
            if(ImGui::Button("Close")) ImGui::CloseCurrentPopup();
        } else {
            auto& region = harmony.chords[index];
            auto& m = region.markov.front();
            const auto k = theory::keyAt(harmony, region.beat);
            const int n = static_cast<int>(m.states.size());
            ImGui::Text("Markov region from %s, %g bars, in %s", barLabel(region.beat).c_str(),
                        std::round(region.length / bar * 100.0) / 100.0, theory::keyName(k).c_str());
            static const char* stepNames[] = {"1 beat", "1/2 bar", "1 bar", "2 bars", "4 bars"};
            auto stepBeats = [&](int i) { return i == 0 ? 1.0 : i == 1 ? bar * 0.5 : bar * std::pow(2.0, i - 2); };
            int current = -1;
            for(int i = 0; i < 5; ++i) if(std::abs(stepBeats(i) - m.step) < 1e-6) current = i;
            char custom[32];
            std::snprintf(custom, sizeof(custom), "%g beats", m.step);
            ImGui::SetNextItemWidth(90.0f * scale);
            if(ImGui::BeginCombo("Step##markov", current >= 0 ? stepNames[current] : custom)) {
                for(int i = 0; i < 5; ++i)
                    if(ImGui::Selectable(stepNames[i], i == current)) { edit(); m.step = stepBeats(i); }
                ImGui::EndCombo();
            }
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("How long each step lasts (the region starts on step 1)");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(150.0f * scale);
            if(ImGui::BeginCombo("##markovPreset", "Set the jumps...")) {
                auto fill = [&](const std::function<float(int, int)>& weight) {
                    edit();
                    for(int a = 0; a < n; ++a) {
                        m.states[a].weights.assign(n, 0.0f);
                        for(int b = 0; b < n; ++b) m.states[a].weights[b] = std::clamp(weight(a, b), 0.0f, 1.0f);
                    }
                };
                if(ImGui::Selectable("Even: any to any other")) fill([&](int a, int b) { return n == 1 || a != b ? 1.0f : 0.0f; });
                if(ImGui::Selectable("In order: each to the next")) fill([&](int a, int b) { return b == (a + 1) % std::max(1, n) ? 1.0f : 0.0f; });
                if(ImGui::Selectable("Stay or go on")) fill([&](int a, int b) { return a == b || b == (a + 1) % std::max(1, n) ? 1.0f : 0.0f; });
                if(ImGui::Selectable("Functional: tonic, subdominant, dominant")) {
                    // Each step's function in the key (-1: none: even to all).
                    std::vector<int> function(n, -1);
                    for(int a = 0; a < n; ++a) {
                        theory::ChordData c;
                        if(!theory::stateChord(m.states[a].text, k, region.beat, 1.0, c)) continue;
                        const auto& steps = harmonybox::modeScale(k.mode);
                        for(int d = 0; d < 7; ++d)
                            if(harmonybox::pc(k.tonic + steps[d]) == harmonybox::pc(c.root))
                                function[a] = (d == 0 || d == 2 || d == 5) ? 0 : (d == 1 || d == 3) ? 1 : 2;
                    }
                    static const float pull[3][3] = {{0.15f, 0.7f, 0.35f}, {0.15f, 0.15f, 0.7f}, {1.0f, 0.1f, 0.1f}};
                    fill([&](int a, int b) {
                        if(function[a] < 0 || function[b] < 0) return 0.5f;
                        return pull[function[a]][function[b]];
                    });
                }
                ImGui::EndCombo();
            }
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Every card's jumps at once");
            ImGui::SameLine();
            if(ImGui::SmallButton("+ Step")) {
                edit();
                for(auto& st : m.states) { st.weights.resize(n, 0.0f); st.weights.push_back(0.5f); }
                ofxOceanodeTimelineHarmonyMarkovState added;
                added.text = "I";
                added.weights.assign(n + 1, 0.5f);
                added.weights[n] = 0.0f;
                m.states.push_back(added);
            }
            ImGui::SameLine();
            if(ImGui::SmallButton("Write it out")) { writeOut(index); ImGui::CloseCurrentPopup(); }
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Its chords as this pass draws them, as written chords in its place");
            // Drift and Smooth / Bold: how it changes from pass to pass, and how far it moves.
            {
                ImGui::SetNextItemWidth(150.0f * scale);
                float drift = m.drift * 100.0f;
                if(ImGui::SliderFloat("Drift##markov", &drift, 0.0f, 100.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp) &&
                   std::abs(drift / 100.0f - m.drift) > 1e-6f) { edit(); m.drift = drift / 100.0f; }
                if(ImGui::IsItemClicked(ImGuiMouseButton_Right) && m.drift != 1.0f) { edit(); m.drift = 1.0f; }
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("Each loop pass, the chance a chord is drawn again; otherwise it plays what it played last pass.\n"
                                      "0%%: a loop of what it first drew; about 20%%: it changes slowly; 100%% (right-click): a new walk each pass.");
                ImGui::SameLine(0.0f, 24.0f * scale);
                ImGui::TextUnformatted("Smooth");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(130.0f * scale);
                float bold = m.boldness;
                if(ImGui::SliderFloat("##markovBold", &bold, -1.0f, 1.0f, std::abs(bold) < 0.005f ? "as weighted" : "%+.2f", ImGuiSliderFlags_AlwaysClamp) &&
                   std::abs(bold - m.boldness) > 1e-6f) { edit(); m.boldness = std::abs(bold) < 0.02f ? 0.0f : bold; }
                if(ImGui::IsItemClicked(ImGuiMouseButton_Right) && m.boldness != 0.0f) { edit(); m.boldness = 0.0f; }
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("Tilts the jumps: left, toward chords sharing notes with the one playing (C to Am, F to Dm);\n"
                                      "right, toward distant ones (C to Ab, C to F#m). Centre (right-click): the weights as set.");
                ImGui::SameLine();
                ImGui::TextUnformatted("Bold");
            }
            // The step playing now (its card lit), as this pass draws them.
            int playingStep = -1;
            {
                std::vector<int> steps;
                const auto drawnNow = theory::drawRegion(harmony, static_cast<size_t>(index), heardRoll, &steps);
                for(size_t d = 0; d < drawnNow.size(); ++d)
                    if(playheadBeat >= drawnNow[d].beat - 1e-9 && playheadBeat < drawnNow[d].beat + drawnNow[d].length - 1e-9) playingStep = steps[d];
            }
            // The cards, a few to a row.
            int removeAt = -1;
            const float sliderH = 64.0f * scale;
            const float barW = std::clamp(150.0f * scale / std::max(1, n), 9.0f * scale, 22.0f * scale);
            const float cardW = std::max(200.0f * scale, barW * n + 16.0f * scale);
            // As tall as the card with the most lines: its title, a row per chord in its
            // pool (and a field under each typed one), + alternative, the jumps.
            int lines = 0;
            for(const auto& st : m.states) {
                int own = 1 + (st.typed ? 1 : 0);
                for(const auto& alt : st.alternatives) own += 1 + (alt.typed ? 1 : 0);
                lines = std::max(lines, own);
            }
            const float rowH = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.y;
            const float cardH = sliderH + rowH * static_cast<float>(lines + 2) + ImGui::GetTextLineHeight() + 30.0f * scale;
            const int perRow = std::max(1, std::min(n, static_cast<int>(std::floor(760.0f * scale / (cardW + 8.0f * scale)))));
            for(int r = 0; r < n; ++r) {
                auto& st = m.states[r];
                if(r % perRow != 0) ImGui::SameLine(0.0f, 8.0f * scale);
                ImGui::PushID(r);
                if(r == playingStep) ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(190, 140, 255, 255));
                ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(44, 36, 60, 255));
                ImGui::BeginChild("##card", ImVec2(cardW, cardH), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
                ImGui::PopStyleColor();
                ImGui::Text("Step %d", r + 1);
                // The landing flag: the region's last chord is this step.
                ImGui::SameLine(cardW - (n > 1 ? 78.0f : 54.0f) * scale);
                const bool lands = m.landing == r;
                if(lands) ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(47, 110, 82, 255));
                if(ImGui::SmallButton("Land##land")) { edit(); m.landing = lands ? -1 : r; }
                if(lands) ImGui::PopStyleColor();
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip(lands ? "The region ends on this step (click: off)" : "Land here: the region's last chord is always this step");
                if(n > 1) {
                    ImGui::SameLine();
                    if(ImGui::SmallButton("x")) removeAt = r;
                    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Remove this step");
                }
                // What it plays: a pool of chords or scales, each one of the
                // key's choices or "User" (typed), each with its weight.
                const auto choices = theory::stepChoices(k);
                const int poolSize = 1 + static_cast<int>(st.alternatives.size());
                int removeChoice = -1;
                float poolSum = st.weight;
                for(const auto& alt : st.alternatives) poolSum += alt.weight;
                for(int c = 0; c < poolSize; ++c) {
                    std::string& text = c == 0 ? st.text : st.alternatives[c - 1].text;
                    bool& typed = c == 0 ? st.typed : st.alternatives[c - 1].typed;
                    float& weight = c == 0 ? st.weight : st.alternatives[c - 1].weight;
                    ImGui::PushID(2000 + c);
                    theory::ChordData probe;
                    const bool reads = theory::stateChord(text, k, region.beat, 1.0, probe);
                    const float weightW = 46.0f * scale, removeW = poolSize > 1 ? 20.0f * scale : 0.0f;
                    const float spacing = ImGui::GetStyle().ItemSpacing.x;
                    ImGui::SetNextItemWidth(std::max(40.0f * scale, cardW - 16.0f * scale - weightW - removeW - spacing * (poolSize > 1 ? 2.0f : 1.0f)));
                    const std::string shown = typed ? "User" : text;
                    if(!reads) ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 120, 110, 255));
                    const bool open = ImGui::BeginCombo("##choice", shown.c_str(), ImGuiComboFlags_HeightLarge);
                    if(!reads) ImGui::PopStyleColor();
                    if(open) {
                        for(const auto& [group, texts] : choices) {
                            ImGui::TextDisabled("%s", group.c_str());
                            for(const auto& option : texts) {
                                theory::ChordData o;
                                const std::string label = option + "  " + (theory::stateChord(option, k, region.beat, 1.0, o) ? theory::symbol(o, k) : std::string());
                                if(ImGui::Selectable((label + "##" + option).c_str(), !typed && text == option)) { edit(); text = option; typed = false; }
                            }
                            ImGui::Separator();
                        }
                        if(ImGui::Selectable("User (type a chord, numeral or scale)", typed)) { edit(); typed = true; }
                        ImGui::EndCombo();
                    }
                    if(ImGui::IsItemHovered())
                        ImGui::SetTooltip("%s\nPick one of the key's chords or scales (numerals: they follow the key), or User to type one.",
                                          reads ? ("Plays " + theory::symbol(probe, k)).c_str() : "Not a chord or a scale");
                    // Its weight: a little bar, dragged sideways; its share of the pool written on it.
                    ImGui::SameLine();
                    const ImVec2 wOrigin = ImGui::GetCursorScreenPos();
                    const float wH = ImGui::GetFrameHeight();
                    ImGui::InvisibleButton("##weight", ImVec2(weightW, wH), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
                    if(ImGui::IsItemActivated()) edit();
                    if(ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left))
                        weight = std::clamp((ImGui::GetIO().MousePos.x - wOrigin.x) / weightW, 0.0f, 1.0f);
                    if(ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) { edit(); weight = 0.0f; }
                    {
                        ImDrawList* wdl = ImGui::GetWindowDrawList();
                        wdl->AddRectFilled(wOrigin, ImVec2(wOrigin.x + weightW, wOrigin.y + wH), IM_COL32(26, 22, 34, 255), 2.0f);
                        if(weight > 0.0f) wdl->AddRectFilled(wOrigin, ImVec2(wOrigin.x + weightW * weight, wOrigin.y + wH), IM_COL32(200, 150, 80, 255), 2.0f);
                        const std::string share = poolSize == 1 ? std::string("100%")
                            : poolSum > 0.0f ? std::to_string(static_cast<int>(std::lround(100.0f * weight / poolSum))) + "%" : (c == 0 ? "100%" : "0%");
                        const ImVec2 ts = ImGui::CalcTextSize(share.c_str());
                        wdl->AddText(ImVec2(wOrigin.x + (weightW - ts.x) * 0.5f, wOrigin.y + (wH - ts.y) * 0.5f), IM_COL32(245, 240, 255, 255), share.c_str());
                    }
                    if(ImGui::IsItemHovered())
                        ImGui::SetTooltip(poolSize == 1 ? "Its weight among the chords this step may play: add an alternative to share it.\nDrag sideways; right-click: never."
                                                        : "How often this one plays when the step is drawn (its share of the pool).\nDrag sideways; right-click: never.");
                    if(poolSize > 1) {
                        ImGui::SameLine();
                        if(ImGui::SmallButton("x")) removeChoice = c;
                        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Take this one out of the step");
                    }
                    if(typed) {
                        char buffer[64];
                        std::snprintf(buffer, sizeof(buffer), "%s", text.c_str());
                        ImGui::SetNextItemWidth(cardW - 16.0f * scale);
                        if(!reads) ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 120, 110, 255));
                        if(ImGui::InputTextWithHint("##text", "Cmaj7#11, bVII, D dorian", buffer, sizeof(buffer)) && text != buffer) { edit(); text = buffer; }
                        if(!reads) ImGui::PopStyleColor();
                        if(ImGui::IsItemHovered())
                            ImGui::SetTooltip("%s\nA chord, read as ChordBox reads it (Dm7, Cmaj7#11, Ebm(maj7), C/E: stays as written),\n"
                                              "a numeral in the key (ii7, bVII: follows the key), or a scale (C dorian, D hirajoshi, ii:phrygian).",
                                              reads ? ("Plays " + theory::symbol(probe, k)).c_str() : "Not a chord or a scale");
                    }
                    ImGui::PopID();
                }
                if(removeChoice >= 0) {
                    edit();
                    if(removeChoice == 0) {
                        // (Its first goes: the next one takes its place.)
                        const auto next = st.alternatives.front();
                        st.text = next.text; st.typed = next.typed; st.weight = next.weight;
                        st.alternatives.erase(st.alternatives.begin());
                    } else st.alternatives.erase(st.alternatives.begin() + (removeChoice - 1));
                }
                if(ImGui::SmallButton("+ alternative")) {
                    edit();
                    ofxOceanodeTimelineHarmonyMarkovChoice added;
                    // (The first of the key's chords not in the pool yet.)
                    added.text = choices.empty() || choices[0].second.empty() ? std::string("I") : choices[0].second[0];
                    if(!choices.empty())
                        for(const auto& option : choices[0].second) {
                            bool used = option == st.text;
                            for(const auto& alt : st.alternatives) used |= alt.text == option;
                            if(!used) { added.text = option; break; }
                        }
                    added.weight = 0.5f;
                    st.alternatives.push_back(added);
                }
                if(ImGui::IsItemHovered()) ImGui::SetTooltip("Another chord or scale this step may play instead: the jumps choose the step, its pool the colour");
                // Suggest: what could join the pool, from the first chord (picked one at a time).
                ImGui::SameLine();
                if(ImGui::SmallButton("Suggest")) ImGui::OpenPopup("##suggest");
                if(ImGui::IsItemHovered()) ImGui::SetTooltip("Chords that could stand in for %s: the same function in the key, or its substitutes", st.text.c_str());
                if(ImGui::BeginPopup("##suggest")) {
                    const auto suggestions = theory::suggestAlternatives(st, k);
                    if(suggestions.empty()) ImGui::TextDisabled("Nothing to suggest for %s.", st.text.c_str());
                    std::string lastGroup;
                    for(size_t g = 0; g < suggestions.size(); ++g) {
                        const auto& sug = suggestions[g];
                        if(sug.group != lastGroup) {
                            if(!lastGroup.empty()) ImGui::Separator();
                            ImGui::TextDisabled("%s", sug.group.c_str());
                            lastGroup = sug.group;
                        }
                        theory::ChordData c;
                        const std::string label = sug.text + "  " + (theory::stateChord(sug.text, k, region.beat, 1.0, c) ? theory::symbol(c, k) : std::string());
                        if(ImGui::Selectable((label + "##sug" + std::to_string(g)).c_str())) {
                            edit();
                            ofxOceanodeTimelineHarmonyMarkovChoice added;
                            added.text = sug.text;
                            added.typed = sug.typed;
                            added.weight = 0.5f;
                            st.alternatives.push_back(added);
                        }
                    }
                    ImGui::EndPopup();
                }
                // The jumps: a bar per step, its height how likely that step comes next.
                const ImVec2 origin = ImGui::GetCursorScreenPos();
                ImGui::InvisibleButton("##jumps", ImVec2(barW * n, sliderH), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
                const bool hoveredBars = ImGui::IsItemHovered();
                const ImVec2 mp = ImGui::GetIO().MousePos;
                const int under = std::clamp(static_cast<int>((mp.x - origin.x) / barW), 0, n - 1);
                if(ImGui::IsItemActivated()) edit();   // (the drag: one undo step)
                if(ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                    if(static_cast<int>(st.weights.size()) < n) st.weights.resize(n, 0.0f);
                    st.weights[under] = std::clamp(1.0f - (mp.y - origin.y) / sliderH, 0.0f, 1.0f);
                }
                if(hoveredBars && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
                    edit();
                    if(static_cast<int>(st.weights.size()) < n) st.weights.resize(n, 0.0f);
                    st.weights[under] = 0.0f;
                }
                float sum = 0.0f;
                for(int t = 0; t < n; ++t) sum += t < static_cast<int>(st.weights.size()) ? st.weights[t] : 0.0f;
                ImDrawList* cdl = ImGui::GetWindowDrawList();
                cdl->AddRectFilled(origin, ImVec2(origin.x + barW * n, origin.y + sliderH), IM_COL32(26, 22, 34, 255), 2.0f);
                for(int t = 0; t < n; ++t) {
                    const float w = t < static_cast<int>(st.weights.size()) ? st.weights[t] : 0.0f;
                    const float x0 = origin.x + barW * t + 1.0f, x1 = origin.x + barW * (t + 1) - 1.0f;
                    const ImU32 color = t == r ? IM_COL32(150, 150, 170, 255) : IM_COL32(190, 140, 255, 255);
                    if(w > 0.0f) cdl->AddRectFilled(ImVec2(x0, origin.y + sliderH * (1.0f - w)), ImVec2(x1, origin.y + sliderH), color, 1.0f);
                    if(hoveredBars && t == under) cdl->AddRect(ImVec2(x0, origin.y), ImVec2(x1, origin.y + sliderH), IM_COL32(255, 255, 255, 120), 1.0f);
                }
                // Step numbers under the bars (where they fit).
                if(barW >= ImGui::CalcTextSize("88").x)
                    for(int t = 0; t < n; ++t) {
                        const std::string label = std::to_string(t + 1);
                        const float tw = ImGui::CalcTextSize(label.c_str()).x;
                        cdl->AddText(ImVec2(origin.x + barW * (t + 0.5f) - tw * 0.5f, origin.y + sliderH + 1.0f), IM_COL32(170, 160, 190, 255), label.c_str());
                    }
                ImGui::Dummy(ImVec2(barW * n, ImGui::GetTextLineHeight()));
                if(hoveredBars) {
                    const float w = under < static_cast<int>(st.weights.size()) ? st.weights[under] : 0.0f;
                    ImGui::SetTooltip("Then step %d (%s): %s\nDrag up and down across the bars; right-click: never.%s", under + 1, m.states[under].text.c_str(),
                                      sum > 0.0f ? (std::to_string(static_cast<int>(std::lround(100.0f * w / sum))) + "%").c_str() : "none set: the next step",
                                      under == r ? "\n(This bar: it plays again.)" : "");
                }
                ImGui::EndChild();
                if(r == playingStep) ImGui::PopStyleColor();
                ImGui::PopID();
            }
            if(removeAt >= 0) {
                edit();
                m.states.erase(m.states.begin() + removeAt);
                for(auto& st : m.states) if(static_cast<int>(st.weights.size()) > removeAt) st.weights.erase(st.weights.begin() + removeAt);
                if(m.landing == removeAt) m.landing = -1;
                else if(m.landing > removeAt) --m.landing;
            }
            ImGui::TextDisabled("Each step plays for the step's length, then its bars draw the next (taller: likelier; grey: itself again,\n"
                                "which joins into one longer chord). Land on a card: the region ends there.\n"
                                "Seed: %s (the Var button). Transpose and inversion: Var, over every chord.",
                                harmony.seed > 0 ? std::to_string(harmony.seed).c_str() : "live, anew each pass");
        }
        ImGui::EndPopup();
    }
    // The playhead.
    const float px = xOf(playheadBeat);
    if(px >= zoneLeft) dl->AddLine(ImVec2(px, min.y), ImVec2(px, max.y), IM_COL32(255, 255, 255, 150));
    ImGui::PopClipRect();
    ImGui::SetCursorScreenPos(ImVec2(min.x, max.y));
    // (Before what follows: lanes that follow move with a chord it writes, in the same undo step.)
    if(chordMapOpen) drawChordMap(timeline, writeBeat, bar);
    ImGui::SetCursorScreenPos(ImVec2(min.x, max.y));
    // Following lanes move with a chord changed here, in the same undo step.
    if(timeline.reharmonize(sequence, false) > 0) {
        edit();
        timeline.reharmonize(sequence);
    }
    // ...and so does an arp that takes its chords from here.
    if(timeline.refreshPianoTools(sequence) > 0) edit();
}

// The chord map: the chords near a centre one, in three rings (the key's,
// its colours, moves from the centre), each placed by its root round the
// circle of fifths (the key's tonic at the top, the dominant side to the
// right). Click: hear; double-click: write at the cursor and go there;
// right-click: go there without writing.
void ofxOceanodeTimelineController::drawChordMap(ofxOceanodeTimelineManager& timeline, double writeBeat, double bar) {
    namespace theory = ofxOceanodeTimelineHarmonyTheory;
    auto& sequence = scope(timeline);
    auto& harmony = sequence.harmony;
    const float scale = ImGui::GetFontSize() / 13.0f;
    auto edit = [&]() { timeline.beginTimelineEdit(sequence); };   // (closed by the editor's gesture)
    // Another timeline shown: start over.
    if(chordMapOf != &harmony) {
        chordMapOf = &harmony;
        chordMapHasCentre = false;
        chordMapCursor = -1.0;
        chordMapBass = -1;
        chordMapSeenSelection.clear();
    }
    static const char* stepNames[] = {"1 beat", "1/2 bar", "1 bar", "2 bars"};
    chordMapStep = std::clamp(chordMapStep, 0, 3);
    const double step = chordMapStep == 0 ? 1.0 : chordMapStep == 1 ? bar * 0.5 : chordMapStep == 2 ? bar : bar * 2.0;
    // A chord selected on the track (the last of a selection) becomes the
    // centre, the cursor after it.
    if(harmonySelectionOf == &harmony && harmonySelection != chordMapSeenSelection) {
        chordMapSeenSelection = harmonySelection;
        if(!harmonySelection.empty()) {
            const double last = *std::max_element(harmonySelection.begin(), harmonySelection.end());
            for(const auto& c : harmony.chords)
                if(std::abs(c.beat - last) < 1e-6 && !c.isMarkov()) {
                    chordMapCentre = c;
                    chordMapHasCentre = true;
                    chordMapCursor = c.beat + c.length;
                }
        }
    }
    const double cursor = chordMapCursor >= 0.0 ? chordMapCursor : writeBeat;
    const auto key = theory::keyAt(harmony, cursor);
    // None picked: the chord before the cursor (it follows the playhead), else the key's I.
    if(!chordMapHasCentre) {
        const auto* before = cursor > 1e-6 ? theory::chordAt(harmony, cursor - 1e-6) : nullptr;
        if(before != nullptr && !before->isMarkov()) chordMapCentre = *before;
        else chordMapCentre = theory::fromChord(theory::diatonicChords(key, harmonySevenths).front(), 0.0, bar);
    }
    const auto centre = theory::toChord(chordMapCentre);
    const std::string target = harmonyHearTarget(timeline, sequence);
    // Heard as it sounds (the row's Tr, Sh, Inv, Neg), near the last one heard.
    auto hear = [&](const harmonybox::Chord& c) {
        if(target.empty()) return;
        theory::Data alone;
        const auto data = theory::fromChord(c, 0.0, 1.0);
        alone.chords = {harmony.transformed() ? theory::soundingChord(data, key, harmony) : data};
        const int around = chordMapBass < 0 ? 60 : std::clamp(chordMapBass + 6, 46, 66);
        const auto stack = theory::chordStack(alone, 0.0, around);
        if(stack.empty()) return;
        chordMapBass = stack.front();
        timeline.audition(scopeRef(), target, stack);
    };
    auto write = [&](const harmonybox::Chord& c) {
        edit();
        const auto data = theory::fromChord(c, cursor, step);
        theory::putChord(harmony, data);
        chordMapCentre = data;
        chordMapHasCentre = true;
        chordMapCursor = cursor + step;
        harmonySelection = {data.beat};
        harmonySelectionOf = &harmony;
        harmonySelAnchorBeat = data.beat;
        chordMapSeenSelection = harmonySelection;
        hear(c);
    };
    auto goTo = [&](const harmonybox::Chord& c) {
        chordMapCentre = theory::fromChord(c, cursor, step);
        chordMapHasCentre = true;
        if(chordMapCursor < 0.0) chordMapCursor = cursor;
    };
    auto nameOf = [&](const harmonybox::Chord& c) { return c.name(harmonybox::spellFlats(c, key)); };

    ImGui::SetNextWindowSize(ImVec2(540.0f * scale, 600.0f * scale), ImGuiCond_FirstUseEver);
    bool open = true;
    const std::string title = "Chord map##timelineChordMap" + std::to_string(windowId);
    if(!ImGui::Begin(title.c_str(), &open)) {
        ImGui::End();
        chordMapOpen = open;
        return;
    }
    // ---- The header: the key, the cursor, the step, the centre ----
    const int barNumber = static_cast<int>(std::floor(cursor / bar + 1e-9)) + 1;
    const double inBar = cursor - (barNumber - 1) * bar;
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%s.  Writes at bar %d%s, each", theory::keyName(key).c_str(), barNumber,
                inBar > 1e-6 ? (" beat " + ofToString(inBar + 1.0, 2)).c_str() : "");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(80.0f * scale);
    ImGui::Combo("##chordMapStep", &chordMapStep, stepNames, 4);
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("How long a chord written from the map lasts");
    ImGui::SameLine();
    if(ImGui::SmallButton("Playhead##chordMap")) {
        chordMapHasCentre = false;
        chordMapCursor = -1.0;
    }
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Write from the playhead's bar again, the chord before it in the centre\n(it follows the playhead until you pick one)");
    ImGui::SameLine();
    if(ImGui::SmallButton(harmonySevenths ? "7##chordMapSize" : "3##chordMapSize")) harmonySevenths = !harmonySevenths;
    if(ImGui::IsItemHovered()) ImGui::SetTooltip(harmonySevenths ? "Sevenths (click for triads)" : "Triads (click for sevenths)");
    if(target.empty()) ImGui::TextColored(ImVec4(0.9f, 0.6f, 0.4f, 1.0f), "Nothing to hear it on: add an instrument track (or pick one in Hear).");
    else ImGui::TextDisabled("Click: hear.  Double-click: write it and go there.  Right-click: go there.  Glow: likely next.");

    // ---- Shared by the tabs ----
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float pillHeight = ImGui::GetFontSize() * 2.3f;
    const float pi = 3.14159265f;
    // A chord dragged from a tab to the pool (a plain copy: root, bass, intervals).
    struct ChordMapDrag { int root = 0, bass = -1, count = 0; int iv[16] = {}; };
    auto addToPool = [&](const harmonybox::Chord& c, int at = -1) {
        const auto data = theory::fromChord(c, 0.0, step);
        if(at < 0 || at >= static_cast<int>(chordMapPool.size())) chordMapPool.push_back(data);
        else chordMapPool.insert(chordMapPool.begin() + at, data);
    };
    auto dragSource = [&](const harmonybox::Chord& c) {
        if(!ImGui::BeginDragDropSource()) return;
        ChordMapDrag d;
        d.root = c.root;
        d.bass = c.bass;
        d.count = std::min(16, static_cast<int>(c.iv.size()));
        for(int k = 0; k < d.count; ++k) d.iv[k] = c.iv[k];
        ImGui::SetDragDropPayload("CHORDMAP_CHORD", &d, sizeof(d));
        ImGui::Text("%s: to the pool", nameOf(c).c_str());
        ImGui::EndDragDropSource();
    };
    auto dropped = [](const ImGuiPayload* payload) {
        ChordMapDrag d;
        std::memcpy(&d, payload->Data, sizeof(d));
        return harmonybox::fromIntervals(d.root, std::vector<int>(d.iv, d.iv + std::clamp(d.count, 0, 16)), d.bass);
    };
    // Hovered: its tooltip, and the clicks (hear, write, go there).
    // (A tab can take the clicks over: the Axes tab's key areas.)
    std::function<void(const harmonybox::Chord&, bool)> interactInstead;
    auto interact = [&](const harmonybox::Chord& c, const std::string& relation, float likely, bool isCentre) {
        if(interactInstead) { interactInstead(c, isCentre); return; }
        const std::string name = nameOf(c), numeral = harmonybox::roman(c, key);
        if(ImGui::GetDragDropPayload() == nullptr)
            ImGui::SetTooltip("%s  (%s)\n%s%s\n\nClick: hear it.  Double-click: write it at bar %d (%s) and go there.  Right-click: go there.\n"
                              "Drag it to the pool below (or Shift+click) to build a progression there.",
                              name.c_str(), numeral.c_str(), relation.c_str(),
                              isCentre ? "" : ("\nFollows " + nameOf(centre) + ": " + std::to_string(static_cast<int>(std::lround(likely * 100.0f))) + "%").c_str(),
                              barNumber, stepNames[chordMapStep]);
        if(ImGui::IsMouseClicked(ImGuiMouseButton_Left) && ImGui::GetIO().KeyShift) { addToPool(c); hear(c); }
        else if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) write(c);
        else if(ImGui::IsMouseClicked(ImGuiMouseButton_Left)) hear(c);
        else if(ImGui::IsMouseClicked(ImGuiMouseButton_Right) && !isCentre) goTo(c);
    };
    // A chord: a pill with its name and numeral, coloured by function; a
    // glow as strong as it is likely to follow the centre. Faint: there,
    // but nothing new (a mode's chord the key has already).
    auto node = [&](const std::string& id, const harmonybox::Chord& c, ImVec2 pos, float halfWidth, const std::string& name,
                    const std::string& numeral, float likely, const std::string& relation, bool isCentre, bool faint = false, ImU32 colour = 0) {
        const float halfHeight = pillHeight * 0.5f * (isCentre ? 1.15f : 1.0f);
        const ImVec2 a(pos.x - halfWidth, pos.y - halfHeight), b(pos.x + halfWidth, pos.y + halfHeight);
        ImGui::SetCursorScreenPos(a);
        ImGui::InvisibleButton(id.c_str(), ImVec2(b.x - a.x, b.y - a.y));
        const bool hovered = ImGui::IsItemHovered();
        dragSource(c);
        if(likely > 0.45f) {
            const int alpha = static_cast<int>(std::clamp((likely - 0.45f) / 0.55f, 0.0f, 1.0f) * 200.0f) + 40;
            dl->AddRect(ImVec2(a.x - 3.0f * scale, a.y - 3.0f * scale), ImVec2(b.x + 3.0f * scale, b.y + 3.0f * scale),
                        IM_COL32(255, 200, 90, alpha), halfHeight, 0, 2.5f * scale);
        }
        const ImU32 fill = colour != 0 ? colour : harmonyChordFill(c, key, false);
        dl->AddRectFilled(a, b, faint ? ((fill & 0x00FFFFFFu) | (80u << 24)) : fill, halfHeight);
        if(hovered) dl->AddRectFilled(a, b, IM_COL32(255, 255, 255, 40), halfHeight);
        if(isCentre || hovered || c.same(centre))
            dl->AddRect(a, b, IM_COL32(255, 255, 255, isCentre || c.same(centre) ? 230 : 150), halfHeight, 0, isCentre || c.same(centre) ? 2.0f * scale : 1.0f);
        const ImVec2 nameSize = ImGui::CalcTextSize(name.c_str()), numeralSize = ImGui::CalcTextSize(numeral.c_str());
        dl->AddText(ImVec2(pos.x - nameSize.x * 0.5f, pos.y - nameSize.y + 1.0f), IM_COL32(245, 245, 245, faint ? 130 : 255), name.c_str());
        dl->AddText(ImVec2(pos.x - numeralSize.x * 0.5f, pos.y + 1.0f), IM_COL32(205, 205, 215, faint ? 100 : 200), numeral.c_str());
        if(hovered) interact(c, relation, likely, isCentre);
    };
    auto pillHalfWidth = [&](const std::string& name, const std::string& numeral) {
        return std::max(ImGui::CalcTextSize(name.c_str()).x, ImGui::CalcTextSize(numeral.c_str()).x) * 0.5f + 6.0f * scale;
    };
    // How many notes two chords share.
    auto common = [](const harmonybox::Chord& a, const harmonybox::Chord& b) { return harmonybox::maskCount(static_cast<uint16_t>(a.mask() & b.mask())); };

    // ---- Neighbours: three rings round the centre ----
    auto neighbours = [&]() {
        const auto map = theory::chordMap(centre, key, harmonySevenths);
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        const float side = std::max(200.0f * scale, std::min(avail.x, avail.y));
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const ImVec2 mid(origin.x + avail.x * 0.5f, origin.y + side * 0.5f);
        const float outer = side * 0.5f - pillHeight * 0.6f;
        const float radii[4] = {0.0f, outer * 0.40f, outer * 0.70f, outer * 0.98f};
        static const char* const ringNames[4] = {"", "the key", "colours", "moves"};
        for(int ring = 1; ring <= 3; ++ring) {
            dl->AddCircle(mid, radii[ring], IM_COL32(255, 255, 255, 22), 96, 1.0f);
            // (At the bottom: the tritone's place, where the key has no chord.)
            const ImVec2 size = ImGui::CalcTextSize(ringNames[ring]);
            dl->AddText(ImVec2(mid.x - size.x * 0.5f, mid.y + radii[ring] - size.y - 2.0f), IM_COL32(255, 255, 255, 70), ringNames[ring]);
        }
        // Each chord's place: its ring, its root round the circle of fifths;
        // chords of a ring that would touch are pushed apart along it.
        struct Placed { ImVec2 pos; float halfWidth = 0.0f; std::string name, numeral; };
        std::vector<Placed> placed(map.size());
        std::vector<float> angle(map.size());
        for(size_t i = 0; i < map.size(); ++i) {
            const int fifths = harmonybox::pc((map[i].chord.root - key.tonic) * 7);
            angle[i] = -pi * 0.5f + fifths * (2.0f * pi / 12.0f);
            placed[i].name = nameOf(map[i].chord);
            placed[i].numeral = harmonybox::roman(map[i].chord, key);
            placed[i].halfWidth = std::max(ImGui::CalcTextSize(placed[i].name.c_str()).x, ImGui::CalcTextSize(placed[i].numeral.c_str()).x) * 0.5f + 6.0f * scale;
        }
        for(int ring = 1; ring <= 3; ++ring) {
            std::vector<size_t> members;
            for(size_t i = 0; i < map.size(); ++i) if(map[i].ring == ring) members.push_back(i);
            if(members.size() < 2) continue;
            for(int pass = 0; pass < 40; ++pass) {
                std::sort(members.begin(), members.end(), [&](size_t a, size_t b) { return angle[a] < angle[b]; });
                bool moved = false;
                for(size_t k = 0; k < members.size(); ++k) {
                    const size_t a = members[k], b = members[(k + 1) % members.size()];
                    float gap = angle[b] - angle[a];
                    while(gap < 0.0f) gap += 2.0f * pi;
                    const float need = (std::max(placed[a].halfWidth, pillHeight * 0.5f) + std::max(placed[b].halfWidth, pillHeight * 0.5f) + 3.0f * scale) / radii[ring];
                    if(gap >= need) continue;
                    angle[a] -= (need - gap) * 0.5f;
                    angle[b] += (need - gap) * 0.5f;
                    moved = true;
                }
                for(size_t i : members) { while(angle[i] < -pi) angle[i] += 2.0f * pi; while(angle[i] >= pi) angle[i] -= 2.0f * pi; }
                if(!moved) break;
            }
        }
        for(size_t i = 0; i < map.size(); ++i)
            placed[i].pos = ImVec2(mid.x + std::cos(angle[i]) * radii[map[i].ring], mid.y + std::sin(angle[i]) * radii[map[i].ring]);
        // The progression up to the cursor (its last four chords), as a trail.
        {
            std::vector<harmonybox::Chord> trail;
            for(const auto& c : harmony.chords)
                if(c.beat < cursor - 1e-6 && !c.isMarkov()) trail.push_back(theory::toChord(c));
            if(trail.size() > 4) trail.erase(trail.begin(), trail.end() - 4);
            auto where = [&](const harmonybox::Chord& c, ImVec2& at) {
                if(c.same(centre)) { at = mid; return true; }
                for(size_t i = 0; i < map.size(); ++i) if(map[i].chord.same(c)) { at = placed[i].pos; return true; }
                return false;
            };
            for(size_t k = 0; k + 1 < trail.size(); ++k) {
                ImVec2 a, b;
                if(!where(trail[k], a) || !where(trail[k + 1], b)) continue;
                const float fade = 60.0f + 120.0f * static_cast<float>(k + 1) / static_cast<float>(trail.size());
                dl->AddLine(a, b, IM_COL32(255, 255, 255, static_cast<int>(fade)), 2.0f * scale);
                // An arrowhead short of the chord it goes to.
                const float dx = b.x - a.x, dy = b.y - a.y, length = std::sqrt(dx * dx + dy * dy);
                if(length < 30.0f * scale) continue;
                const float ux = dx / length, uy = dy / length;
                const ImVec2 tip(b.x - ux * pillHeight * 0.6f, b.y - uy * pillHeight * 0.6f);
                const float w = 5.0f * scale;
                dl->AddTriangleFilled(tip, ImVec2(tip.x - ux * 2.0f * w - uy * w, tip.y - uy * 2.0f * w + ux * w),
                                      ImVec2(tip.x - ux * 2.0f * w + uy * w, tip.y - uy * 2.0f * w - ux * w), IM_COL32(255, 255, 255, static_cast<int>(fade)));
            }
        }
        for(size_t i = 0; i < map.size(); ++i)
            node("##chordMap" + std::to_string(i), map[i].chord, placed[i].pos, placed[i].halfWidth, placed[i].name, placed[i].numeral,
                 map[i].likely, map[i].relation, false);
        {
            const std::string name = nameOf(centre), numeral = harmonybox::roman(centre, key);
            const float halfWidth = std::max(ImGui::CalcTextSize(name.c_str()).x, ImGui::CalcTextSize(numeral.c_str()).x) * 0.5f + 10.0f * scale;
            node("##chordMapCentre", centre, mid, halfWidth, name, numeral, 0.0f, chordMapHasCentre ? "The centre" : "The centre: the chord before the cursor", true);
        }
        ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + side));
        ImGui::Dummy(ImVec2(1.0f, 1.0f));
    };

    // ---- Tonnetz: the triads on the note lattice ----
    // Fifths to the right, major thirds up-right, minor thirds up-left; an
    // up-triangle a major triad, a down-triangle a minor one. Each edge is a
    // one-note move (P, L, R); the centre's triad in the middle.
    auto tonnetz = [&]() {
        int origin = key.tonic;
        bool up = true;
        if(!theory::tonnetzOrigin(centre, origin, up)) {
            origin = key.tonic;
            up = true;
            ImGui::TextDisabled("%s has no major or minor triad: the key's tonic in the middle.", nameOf(centre).c_str());
        }
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        const ImVec2 o = ImGui::GetCursorScreenPos();
        const float edge = 64.0f * scale, height = edge * 0.8660254f;
        auto lattice = [&](float i, float j) { return ImVec2(i * edge + j * edge * 0.5f, -j * height); };
        // The middle triangle's centroid at the canvas's middle.
        const ImVec2 c0 = up ? ImVec2((lattice(0, 0).x + lattice(1, 0).x + lattice(0, 1).x) / 3.0f, (lattice(0, 0).y + lattice(1, 0).y + lattice(0, 1).y) / 3.0f)
                             : ImVec2((lattice(1, 0).x + lattice(0, 1).x + lattice(1, 1).x) / 3.0f, (lattice(1, 0).y + lattice(0, 1).y + lattice(1, 1).y) / 3.0f);
        const ImVec2 mid(o.x + avail.x * 0.5f, o.y + avail.y * 0.5f);
        auto at = [&](int i, int j) { const ImVec2 p = lattice(static_cast<float>(i), static_cast<float>(j)); return ImVec2(p.x - c0.x + mid.x, p.y - c0.y + mid.y); };
        // The whole canvas takes the clicks (no window drag); the triangle under the mouse plays.
        ImGui::InvisibleButton("##chordMapTonnetz", ImVec2(std::max(1.0f, avail.x), std::max(1.0f, avail.y)));
        const bool canvasHovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
        const bool canvasPressed = ImGui::IsItemActivated();
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        dl->PushClipRect(o, ImVec2(o.x + avail.x, o.y + avail.y), true);
        // The 24 triads' scores after the centre, once.
        std::vector<harmonybox::Chord> triads;
        for(int r = 0; r < 12; ++r) { triads.push_back(harmonybox::makeChord(r, "")); triads.push_back(harmonybox::makeChord(r, "m")); }
        const auto scores = theory::likelyAfter(centre, triads, key);
        auto scoreOf = [&](const harmonybox::Chord& c) { return scores[static_cast<size_t>(harmonybox::pc(c.root) * 2 + (c.isMinor() ? 1 : 0))]; };
        auto inside = [](ImVec2 p, ImVec2 a, ImVec2 b, ImVec2 c) {
            auto cross = [](ImVec2 u, ImVec2 v, ImVec2 w) { return (v.x - u.x) * (w.y - u.y) - (v.y - u.y) * (w.x - u.x); };
            const float d1 = cross(a, b, p), d2 = cross(b, c, p), d3 = cross(c, a, p);
            return !((d1 < 0 || d2 < 0 || d3 < 0) && (d1 > 0 || d2 > 0 || d3 > 0));
        };
        const int rows = static_cast<int>(std::ceil(avail.y * 0.5f / height)) + 2;
        const int cols = static_cast<int>(std::ceil(avail.x * 0.5f / edge)) + rows + 2;
        bool found = false;
        harmonybox::Chord hoveredChord;
        bool hoveredCentre = false;
        for(int j = -rows; j <= rows; ++j)
            for(int i = -cols; i <= cols; ++i)
                for(int half = 0; half < 2; ++half) {
                    const bool isUp = half == 0;
                    const ImVec2 a = isUp ? at(i, j) : at(i + 1, j), b = isUp ? at(i + 1, j) : at(i + 1, j + 1), c = at(i, j + 1);
                    const float minX = std::min({a.x, b.x, c.x}), maxX = std::max({a.x, b.x, c.x});
                    const float minY = std::min({a.y, b.y, c.y}), maxY = std::max({a.y, b.y, c.y});
                    if(maxX < o.x || minX > o.x + avail.x || maxY < o.y || minY > o.y + avail.y) continue;
                    const auto triad = theory::tonnetzTriad(origin, i, j, isUp);
                    const bool middle = i == 0 && j == 0 && isUp == up;
                    const bool same = middle || triad.same(centre);   // (the middle: the centre's triad, even of a seventh)
                    const bool over = canvasHovered && !found && inside(mouse, a, b, c);
                    ImU32 fill = harmonyChordFill(triad, key, false);
                    if(!key.contains(triad.root) || !key.contains(triad.root + (triad.isMinor() ? 3 : 4)) || !key.contains(triad.root + 7))
                        fill = (fill & 0x00FFFFFFu) | (110u << 24);   // (notes outside the key: dimmer)
                    dl->AddTriangleFilled(a, b, c, fill);
                    if(over) dl->AddTriangleFilled(a, b, c, IM_COL32(255, 255, 255, 50));
                    const float likely = scoreOf(triad);
                    if(likely > 0.45f && !same)
                        dl->AddTriangle(a, b, c, IM_COL32(255, 200, 90, static_cast<int>(std::clamp((likely - 0.45f) / 0.55f, 0.0f, 1.0f) * 200.0f) + 40), 2.0f * scale);
                    if(same) dl->AddTriangle(a, b, c, IM_COL32(255, 255, 255, middle ? 235 : 110), middle ? 2.5f * scale : 1.0f);
                    const ImVec2 centroid((a.x + b.x + c.x) / 3.0f, (a.y + b.y + c.y) / 3.0f);
                    const std::string name = nameOf(triad);
                    const ImVec2 size = ImGui::CalcTextSize(name.c_str());
                    dl->AddText(ImVec2(centroid.x - size.x * 0.5f, centroid.y - size.y * 0.5f), IM_COL32(245, 245, 245, 230), name.c_str());
                    if(over) { found = true; hoveredChord = triad; hoveredCentre = middle || triad.same(centre); }
                }
        // The lattice's edges and its notes.
        for(int j = -rows; j <= rows + 1; ++j)
            for(int i = -cols; i <= cols + 1; ++i) {
                const ImVec2 p = at(i, j);
                if(p.x < o.x - edge || p.x > o.x + avail.x + edge || p.y < o.y - edge || p.y > o.y + avail.y + edge) continue;
                dl->AddLine(p, at(i + 1, j), IM_COL32(20, 20, 24, 255), 1.5f);
                dl->AddLine(p, at(i, j + 1), IM_COL32(20, 20, 24, 255), 1.5f);
                dl->AddLine(at(i + 1, j), at(i, j + 1), IM_COL32(20, 20, 24, 255), 1.5f);
                const int note = theory::tonnetzNote(origin, i, j);
                const std::string label = harmonybox::pcName(note, key.flats());
                const ImVec2 size = ImGui::CalcTextSize(label.c_str());
                const bool inKey = key.contains(note);
                dl->AddCircleFilled(p, size.x * 0.5f + 4.0f * scale, inKey ? IM_COL32(48, 48, 56, 255) : IM_COL32(32, 32, 36, 255));
                dl->AddText(ImVec2(p.x - size.x * 0.5f, p.y - size.y * 0.5f), inKey ? IM_COL32(230, 230, 235, 255) : IM_COL32(150, 150, 155, 255), label.c_str());
            }
        dl->PopClipRect();
        // A drag from the canvas carries the triad pressed (the canvas is the last item).
        if(canvasPressed && found) { chordMapDragChord = theory::fromChord(hoveredChord, 0.0, 1.0); chordMapDragValid = true; }
        if(chordMapDragValid) dragSource(theory::toChord(chordMapDragChord));
        if(!ImGui::IsMouseDown(ImGuiMouseButton_Left) && ImGui::GetDragDropPayload() == nullptr) chordMapDragValid = false;
        if(found && ImGui::GetDragDropPayload() == nullptr) {
            const int shared = common(hoveredChord, centre);
            const std::string relation = hoveredCentre ? std::string("The centre's triad")
                                       : shared == 2 ? "One note moves from " + nameOf(centre) + " (a shared edge: P, L or R)"
                                       : std::to_string(shared) + " note" + (shared == 1 ? "" : "s") + " shared with " + nameOf(centre);
            interact(hoveredChord, relation, hoveredCentre ? 0.0f : scoreOf(hoveredChord), hoveredCentre);
        }
    };

    // ---- Functions: the key's chords by function and by where they come from ----
    auto functions = [&]() {
        const auto grid = theory::functionGrid(key, harmonySevenths);
        std::vector<harmonybox::Chord> chords;
        for(const auto& g : grid) chords.push_back(g.chord);
        const auto scores = theory::likelyAfter(centre, chords, key);
        static const char* const columnNames[3] = {"Tonic", "Subdominant", "Dominant"};
        static const char* const rowNames[3] = {"In the key", "Borrowed", "Secondary,\nsubstitutes"};
        const ImVec2 o = ImGui::GetCursorScreenPos();
        const float avail = ImGui::GetContentRegionAvail().x;
        const float labelWidth = 90.0f * scale, gap = 4.0f * scale;
        const float columnWidth = (avail - labelWidth) / 3.0f;
        float y = o.y;
        for(int c = 0; c < 3; ++c) {
            const ImVec2 size = ImGui::CalcTextSize(columnNames[c]);
            dl->AddText(ImVec2(o.x + labelWidth + columnWidth * (c + 0.5f) - size.x * 0.5f, y), IM_COL32(220, 220, 225, 255), columnNames[c]);
        }
        y += ImGui::GetTextLineHeightWithSpacing() + gap;
        for(int r = 0; r < 3; ++r) {
            // Each column's chords flow and wrap in its width; the row is as tall as its tallest column.
            float rowHeight = pillHeight;
            std::vector<std::pair<size_t, ImVec2>> places;
            for(int c = 0; c < 3; ++c) {
                float x = 0.0f, line = 0.0f;
                for(size_t k = 0; k < grid.size(); ++k) {
                    if(grid[k].row != r || grid[k].column != c) continue;
                    const float half = pillHalfWidth(nameOf(grid[k].chord), grid[k].label);
                    if(x > 0.0f && x + 2.0f * half > columnWidth - gap) { x = 0.0f; line += pillHeight + gap; }
                    places.push_back({k, ImVec2(o.x + labelWidth + columnWidth * c + gap + x + half, y + line + pillHeight * 0.5f)});
                    x += 2.0f * half + gap;
                }
                rowHeight = std::max(rowHeight, line + pillHeight);
            }
            dl->AddRectFilled(ImVec2(o.x, y - gap * 0.5f), ImVec2(o.x + avail, y + rowHeight + gap * 0.5f), IM_COL32(255, 255, 255, r % 2 == 0 ? 10 : 4));
            dl->AddText(ImVec2(o.x + 4.0f * scale, y + 2.0f * scale), IM_COL32(200, 200, 205, 220), rowNames[r]);
            for(const auto& [k, pos] : places)
                node("##chordMapGrid" + std::to_string(k), grid[k].chord, pos, pillHalfWidth(nameOf(grid[k].chord), grid[k].label), nameOf(grid[k].chord),
                     grid[k].label, scores[k], std::string(columnNames[grid[k].column]) + " function, " +
                     (r == 0 ? "in the key" : r == 1 ? "borrowed from the parallel mode" : "a secondary dominant or substitute"), false);
            y += rowHeight + gap * 2.0f;
        }
        ImGui::SetCursorScreenPos(ImVec2(o.x, y));
        ImGui::Dummy(ImVec2(1.0f, 1.0f));
    };

    // ---- Modes: each degree's chord in every mode on the key's tonic ----
    auto modes = [&]() {
        const auto table = theory::modalInterchange(key.tonic, harmonySevenths);
        const auto own = theory::diatonicChords(key, harmonySevenths);
        // Brightest to darkest, then the minor key's other two.
        static const int order[] = {harmonybox::MODE_LYDIAN, harmonybox::MODE_MAJOR, harmonybox::MODE_MIXOLYDIAN, harmonybox::MODE_DORIAN,
                                    harmonybox::MODE_MINOR, harmonybox::MODE_PHRYGIAN, harmonybox::MODE_LOCRIAN, harmonybox::MODE_HARMONIC,
                                    harmonybox::MODE_MELODIC};
        std::vector<harmonybox::Chord> chords;
        for(const auto& row : table) for(const auto& c : row) chords.push_back(c);
        const auto scores = theory::likelyAfter(centre, chords, key);
        const ImVec2 o = ImGui::GetCursorScreenPos();
        const float avail = ImGui::GetContentRegionAvail().x;
        const float labelWidth = 104.0f * scale, gap = 3.0f * scale;
        const float cellWidth = (avail - labelWidth) / 7.0f;
        float y = o.y;
        for(int d = 0; d < 7; ++d) {
            const std::string number = std::to_string(d + 1);
            const ImVec2 size = ImGui::CalcTextSize(number.c_str());
            dl->AddText(ImVec2(o.x + labelWidth + cellWidth * (d + 0.5f) - size.x * 0.5f, y), IM_COL32(200, 200, 205, 220), number.c_str());
        }
        y += ImGui::GetTextLineHeightWithSpacing() + gap;
        for(int mode : order) {
            const bool current = mode == key.mode;
            if(current) dl->AddRectFilled(ImVec2(o.x, y - gap * 0.5f), ImVec2(o.x + avail, y + pillHeight + gap * 0.5f), IM_COL32(170, 120, 60, 60), 3.0f);
            const std::string label = harmonybox::pcName(key.tonic, key.flats()) + " " + harmonybox::modeNames()[mode];
            dl->AddText(ImVec2(o.x + 4.0f * scale, y + (pillHeight - ImGui::GetFontSize()) * 0.5f), IM_COL32(220, 220, 225, current ? 255 : 200), label.c_str());
            for(int d = 0; d < 7 && d < static_cast<int>(table[mode].size()); ++d) {
                const auto& c = table[mode][d];
                const bool inKey = std::any_of(own.begin(), own.end(), [&](const auto& k) { return k.same(c); });
                const std::string name = nameOf(c), numeral = harmonybox::roman(c, key);
                const float half = std::min(pillHalfWidth(name, numeral), cellWidth * 0.5f - gap);
                node("##chordMapMode" + std::to_string(mode * 7 + d), c, ImVec2(o.x + labelWidth + cellWidth * (d + 0.5f), y + pillHeight * 0.5f), half, name,
                     numeral, scores[static_cast<size_t>(mode * 7 + d)],
                     "Degree " + std::to_string(d + 1) + " of " + label + (inKey ? " (the key has it)" : " (borrowed into " + theory::keyName(key) + ")"),
                     false, inKey && !current);
            }
            y += pillHeight + gap * 2.0f;
        }
        ImGui::SetCursorScreenPos(ImVec2(o.x, y));
        ImGui::Dummy(ImVec2(1.0f, 1.0f));
    };

    // ---- Axes: Bartók's axis system as a wheel ----
    // The roots round the circle of fifths (the tonic at the top), each
    // coloured by its axis: tonic, subdominant, dominant. Lines join each
    // axis's pole and counterpole (thick) and its secondary branch (thin);
    // majors outside, minors inside. Chords on one axis stand in for each other.
    auto axes = [&]() {
        static const ImU32 axisColours[3] = {IM_COL32(60, 110, 80, 255), IM_COL32(95, 85, 125, 255), IM_COL32(120, 70, 60, 255)};
        static const char* const axisNames[3] = {"tonic", "subdominant", "dominant"};
        // Chords, or key areas: an axis's roots are keys too (Eb major keeps C's tonic function).
        if(ImGui::RadioButton("Chords##chordMapAxes", !chordMapAxisKeys)) chordMapAxisKeys = false;
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Each root as a chord: double-click writes it");
        ImGui::SameLine();
        if(ImGui::RadioButton("Keys##chordMapAxes", chordMapAxisKeys)) chordMapAxisKeys = true;
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Each root as a key area (all its chords): double-click writes a key change\n"
                                                     "at the cursor, on the key row; the chords stay as written");
        if(chordMapAxisKeys) {
            interactInstead = [&](const harmonybox::Chord& c, bool isCentre) {
                const int mode = c.isMinor() ? harmonybox::MODE_MINOR : harmonybox::MODE_MAJOR;
                harmonybox::Key area;
                area.tonic = harmonybox::pc(c.root);
                area.mode = mode;
                const auto place = theory::axisOf(c.root, key);
                const auto tonic = harmonybox::makeChord(c.root, mode == harmonybox::MODE_MINOR ? "m" : "");
                ImGui::SetTooltip("%s: a key area\n%s of %s: it %s.\n\nClick: hear its tonic chord.  Double-click: a key change to it at bar %d"
                                  " (the chords stay as written).",
                                  theory::keyName(area).c_str(), theory::axisLabel(place).c_str(), theory::keyName(key).c_str(),
                                  place.axis == 0 ? "keeps the tonic function" : place.axis == 1 ? "takes the subdominant function" : "takes the dominant function",
                                  barNumber);
                if(ImGui::IsMouseClicked(ImGuiMouseButton_Left) && ImGui::GetIO().KeyShift) { addToPool(tonic); hear(tonic); return; }
                if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    if(isCentre && area.tonic == key.tonic && area.mode == key.mode) return;   // (already the key)
                    edit();
                    theory::putKey(harmony, cursor, area.tonic, area.mode);
                    chordMapCentre = theory::fromChord(tonic, cursor, step);
                    chordMapHasCentre = true;
                    if(chordMapCursor < 0.0) chordMapCursor = cursor;
                    hear(tonic);
                } else if(ImGui::IsMouseClicked(ImGuiMouseButton_Left)) hear(tonic);
            };
        }
        const auto wheel = theory::axisWheel(key, harmonySevenths && !chordMapAxisKeys);
        std::vector<harmonybox::Chord> chords;
        for(const auto& w : wheel) chords.push_back(w.chord);
        const auto scores = theory::likelyAfter(centre, chords, key);
        const auto centrePlace = theory::axisOf(centre.root, key);
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        const float legend = ImGui::GetTextLineHeightWithSpacing() * 2.0f;
        const float side = std::max(200.0f * scale, std::min(avail.x, avail.y - legend));
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const ImVec2 mid(origin.x + avail.x * 0.5f, origin.y + side * 0.5f);
        const float outer = side * 0.5f - pillHeight * 0.6f;
        const float majorRadius = outer * 0.84f, minorRadius = outer * 0.54f, lineRadius = outer * 0.34f;
        auto angleOf = [&](int step) { return -pi * 0.5f + step * (2.0f * pi / 12.0f); };
        auto pointAt = [&](int step, float radius) { const float a = angleOf(step); return ImVec2(mid.x + std::cos(a) * radius, mid.y + std::sin(a) * radius); };
        // Each root's sector, in its axis's colour.
        for(int step = 0; step < 12; ++step) {
            const int axis = theory::axisOf(harmonybox::pc(key.tonic + 7 * step), key).axis;
            const float a0 = angleOf(step) - pi / 12.0f, a1 = angleOf(step) + pi / 12.0f;
            dl->PathArcTo(mid, outer + pillHeight * 0.45f, a0, a1, 12);
            dl->PathArcTo(mid, minorRadius - pillHeight * 0.65f, a1, a0, 12);
            dl->PathFillConvex((axisColours[axis] & 0x00FFFFFFu) | ((axis == centrePlace.axis ? 70u : 34u) << 24));
        }
        // Each axis: pole to counterpole, and its secondary branch.
        for(int axis = 0; axis < 3; ++axis) {
            const int pole = axis == 0 ? 0 : axis == 2 ? 1 : 11;
            const bool current = axis == centrePlace.axis;
            const ImU32 colour = (axisColours[axis] & 0x00FFFFFFu) | ((current ? 255u : 130u) << 24);
            dl->AddLine(pointAt(pole, lineRadius), pointAt(pole + 6, lineRadius), colour, (current ? 4.0f : 2.5f) * scale);
            dl->AddLine(pointAt(pole + 3, lineRadius), pointAt(pole + 9, lineRadius), colour, (current ? 2.0f : 1.0f) * scale);
        }
        for(size_t k = 0; k < wheel.size(); ++k) {
            const auto& w = wheel[k];
            const std::string name = nameOf(w.chord), numeral = harmonybox::roman(w.chord, key);
            const bool sameAxis = w.place.axis == centrePlace.axis;
            node("##chordMapAxis" + std::to_string(k), w.chord, pointAt(w.step, w.minor ? minorRadius : majorRadius), pillHalfWidth(name, numeral), name, numeral,
                 scores[k], theory::axisLabel(w.place) + (sameAxis && !w.chord.same(centre) ? "\nOn the centre's axis: it can stand in for " + nameOf(centre) : std::string()),
                 false, false, axisColours[w.place.axis]);
        }
        {
            const std::string name = nameOf(centre), numeral = harmonybox::roman(centre, key);
            node("##chordMapAxisCentre", centre, mid, pillHalfWidth(name, numeral) + 4.0f * scale, name, numeral, 0.0f,
                 "The centre: " + theory::axisLabel(centrePlace), true, false, axisColours[centrePlace.axis]);
        }
        ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + side));
        for(int axis = 0; axis < 3; ++axis) {
            if(axis > 0) ImGui::SameLine(0.0f, 12.0f * scale);
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float box = ImGui::GetFontSize();
            dl->AddRectFilled(ImVec2(p.x, p.y + 2.0f), ImVec2(p.x + box, p.y + box), axisColours[axis], 2.0f);
            ImGui::Dummy(ImVec2(box, box));
            ImGui::SameLine(0.0f, 4.0f * scale);
            ImGui::TextDisabled("%s axis", axisNames[axis]);
        }
        ImGui::TextDisabled(chordMapAxisKeys ? "Thick line: pole and counterpole (a tritone apart); thin: the secondary branch. Major keys outside, minor inside."
                                             : "Thick line: pole and counterpole (a tritone apart); thin: the secondary branch. Majors outside, minors inside.");
        interactInstead = nullptr;
    };

    // The tabs above, the pool under them.
    const float poolHeight = pillHeight + ImGui::GetStyle().ScrollbarSize + ImGui::GetFrameHeightWithSpacing() + 14.0f * scale;
    ImGui::BeginChild("##chordMapTabsArea", ImVec2(0.0f, -poolHeight), false);
    dl = ImGui::GetWindowDrawList();
    if(ImGui::BeginTabBar("##chordMapTabs")) {
        if(ImGui::BeginTabItem("Neighbours")) { neighbours(); ImGui::EndTabItem(); }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Three rings round the centre: the key's chords, its colours, moves from the centre");
        if(ImGui::BeginTabItem("Tonnetz")) { tonnetz(); ImGui::EndTabItem(); }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("The triads on the note lattice: neighbouring triangles share two notes (one note moves)");
        if(ImGui::BeginTabItem("Functions")) { functions(); ImGui::EndTabItem(); }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("The key's chords by function (tonic, subdominant, dominant) and where they come from");
        if(ImGui::BeginTabItem("Modes")) { modes(); ImGui::EndTabItem(); }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Each degree's chord in every mode on the key's tonic: what each mode lends the key");
        if(ImGui::BeginTabItem("Axes")) { axes(); ImGui::EndTabItem(); }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Bartok's axis system: the circle of fifths in three axes (tonic, subdominant, dominant);\n"
                                                     "chords on one axis stand in for each other");
        ImGui::EndTabBar();
    }
    ImGui::EndChild();
    dl = ImGui::GetWindowDrawList();

    // ---- The pool: a progression built by hand, then sent to the Harmony track ----
    ImGui::Separator();
    double poolBeats = 0.0;
    for(const auto& c : chordMapPool) poolBeats += c.length;
    auto lengthName = [&](double beats) {
        if(std::abs(beats - bar) < 1e-6) return std::string("1 bar");
        if(std::abs(beats - bar * std::round(beats / bar)) < 1e-6 && beats > bar) return ofToString(std::lround(beats / bar)) + " bars";
        if(std::abs(beats - bar * 0.5) < 1e-6) return std::string("1/2 bar");
        return ofToString(beats, 2) + (std::abs(beats - 1.0) < 1e-6 ? " beat" : " beats");
    };
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Pool: %d chord%s, %s", static_cast<int>(chordMapPool.size()), chordMapPool.size() == 1 ? "" : "s",
                chordMapPool.empty() ? "empty" : lengthName(poolBeats).c_str());
    ImGui::SameLine();
    ImGui::BeginDisabled(chordMapPool.empty());
    if(ImGui::SmallButton("To Harmony track##chordMapPool")) {
        std::vector<theory::ProgressionItem> items;
        for(const auto& c : chordMapPool) items.push_back({theory::toChord(c), c.length});
        edit();
        const auto written = theory::writeProgression(harmony, items, key, cursor, bar, false);
        harmonySelection = written;
        harmonySelectionOf = &harmony;
        harmonySelAnchorBeat = written.empty() ? -1.0 : written.front();
        chordMapSeenSelection = harmonySelection;
        chordMapCentre = theory::fromChord(items.back().chord, cursor + poolBeats - chordMapPool.back().length, chordMapPool.back().length);
        chordMapHasCentre = true;
        chordMapCursor = cursor + poolBeats;
        chordMapPoolMessage = "Wrote " + std::to_string(items.size()) + " chords at bar " + std::to_string(barNumber) + ".";
    }
    if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Write the pool's chords at bar %d, one after another (over what is there), selected; the cursor moves after them", barNumber);
    ImGui::SameLine();
    if(ImGui::SmallButton("Clear##chordMapPool")) { chordMapPool.clear(); chordMapPoolMessage.clear(); }
    ImGui::EndDisabled();
    if(!chordMapPoolMessage.empty()) { ImGui::SameLine(); ImGui::TextDisabled("%s", chordMapPoolMessage.c_str()); }
    // Its chords, as wide as they last; drag in from the tabs, drag to reorder.
    ImGui::BeginChild("##chordMapPool", ImVec2(0.0f, pillHeight + ImGui::GetStyle().ScrollbarSize + 6.0f * scale), false, ImGuiWindowFlags_HorizontalScrollbar);
    {
        ImDrawList* pdl = ImGui::GetWindowDrawList();
        const ImVec2 start = ImGui::GetCursorScreenPos();
        const float perBar = 72.0f * scale, gap = 3.0f * scale;
        float x = start.x;
        int moveFrom = -1, moveTo = -1, insertAt = -1;
        harmonybox::Chord inserted;
        auto acceptDrops = [&](int at) {
            if(!ImGui::BeginDragDropTarget()) return;
            if(const auto* payload = ImGui::AcceptDragDropPayload("CHORDMAP_CHORD")) { inserted = dropped(payload); insertAt = at; }
            if(const auto* payload = ImGui::AcceptDragDropPayload("CHORDMAP_POOL")) { moveFrom = *static_cast<const int*>(payload->Data); moveTo = at; }
            ImGui::EndDragDropTarget();
        };
        for(int i = 0; i < static_cast<int>(chordMapPool.size()); ++i) {
            const auto& data = chordMapPool[i];
            const auto c = theory::toChord(data);
            const std::string name = nameOf(c), length = lengthName(data.length);
            const float width = std::max({ImGui::CalcTextSize(name.c_str()).x, ImGui::CalcTextSize(length.c_str()).x + 4.0f * scale,
                                          static_cast<float>(perBar * data.length / bar)}) + 10.0f * scale;
            const ImVec2 a(x, start.y), b(x + width, start.y + pillHeight);
            ImGui::SetCursorScreenPos(a);
            ImGui::InvisibleButton(("##chordMapPoolItem" + std::to_string(i)).c_str(), ImVec2(width, pillHeight));
            const bool hovered = ImGui::IsItemHovered();
            if(ImGui::BeginDragDropSource()) {
                ImGui::SetDragDropPayload("CHORDMAP_POOL", &i, sizeof(i));
                ImGui::Text("%s: move it", name.c_str());
                ImGui::EndDragDropSource();
            }
            acceptDrops(i);
            pdl->AddRectFilled(a, b, harmonyChordFill(c, key, false), 4.0f * scale);
            if(hovered) pdl->AddRectFilled(a, b, IM_COL32(255, 255, 255, 40), 4.0f * scale);
            pdl->AddText(ImVec2(a.x + 5.0f * scale, a.y + 2.0f * scale), IM_COL32(245, 245, 245, 255), name.c_str());
            pdl->AddText(ImVec2(a.x + 5.0f * scale, a.y + pillHeight * 0.5f + 1.0f), IM_COL32(205, 205, 215, 200), length.c_str());
            if(hovered && ImGui::GetDragDropPayload() == nullptr) {
                ImGui::SetTooltip("%s, %s\nClick: hear it.  Drag: move it.  Right-click: its length, duplicate, remove.", name.c_str(), length.c_str());
                if(ImGui::IsMouseClicked(ImGuiMouseButton_Left)) hear(c);
                if(ImGui::IsMouseClicked(ImGuiMouseButton_Right)) { chordMapPoolMenu = i; ImGui::OpenPopup("##chordMapPoolMenu"); }
            }
            x += width + gap;
        }
        // The rest of the strip: a drop lands at the end.
        const float rest = std::max(120.0f * scale, start.x + ImGui::GetContentRegionAvail().x - x);
        ImGui::SetCursorScreenPos(ImVec2(x, start.y));
        ImGui::InvisibleButton("##chordMapPoolEnd", ImVec2(rest, pillHeight));
        acceptDrops(static_cast<int>(chordMapPool.size()));
        if(chordMapPool.empty())
            pdl->AddText(ImVec2(x + 6.0f * scale, start.y + (pillHeight - ImGui::GetFontSize()) * 0.5f), IM_COL32(255, 255, 255, 90),
                         "Drag chords here from any tab (or Shift+click them) to build a progression");
        else pdl->AddRect(ImVec2(x, start.y), ImVec2(x + rest, start.y + pillHeight), IM_COL32(255, 255, 255, 25), 4.0f * scale);
        // (Applied after drawing: the list does not change under its own loop.)
        if(insertAt >= 0) addToPool(inserted, insertAt);
        if(moveFrom >= 0 && moveFrom < static_cast<int>(chordMapPool.size()) && moveTo >= 0) {
            const auto item = chordMapPool[moveFrom];
            chordMapPool.erase(chordMapPool.begin() + moveFrom);
            if(moveTo > moveFrom) --moveTo;
            chordMapPool.insert(chordMapPool.begin() + std::min<int>(moveTo, static_cast<int>(chordMapPool.size())), item);
        }
        if(ImGui::BeginPopup("##chordMapPoolMenu")) {
            if(chordMapPoolMenu >= 0 && chordMapPoolMenu < static_cast<int>(chordMapPool.size())) {
                auto& item = chordMapPool[chordMapPoolMenu];
                const double lengths[] = {1.0, bar * 0.5, bar, bar * 2.0, bar * 4.0};
                for(double length : lengths)
                    if(ImGui::MenuItem(lengthName(length).c_str(), nullptr, std::abs(item.length - length) < 1e-6)) item.length = length;
                ImGui::Separator();
                if(ImGui::MenuItem("Duplicate")) chordMapPool.insert(chordMapPool.begin() + chordMapPoolMenu + 1, item);
                else if(ImGui::MenuItem("Remove")) chordMapPool.erase(chordMapPool.begin() + chordMapPoolMenu);
            }
            ImGui::EndPopup();
        }
    }
    ImGui::EndChild();
    ImGui::End();
    chordMapOpen = open;
}
