//
//  ofxOceanodeTimelineKnob.h
//  ofxOceanodeTimeline
//
//  A small knob, Ableton-sized, for the track graph's pads: drag up or
//  down to turn it (Shift: fine), double-click to reset it. Its label and
//  value sit under it. Header only.
//
//  (MixerPro, PolyMixer and the timeline itself have knobs of their own;
//  this one could become the shared one in core later.)
//

#pragma once

#include "imgui.h"
#include "imgui_internal.h"
#include <algorithm>
#include <cmath>
#include <string>

namespace ofxOceanodeTimelineKnob {

constexpr float kWidth = 50.0f;   // one column of a pad
constexpr float kHeight = 52.0f;  // knob, label and value

// value: in [lo, hi]. integer: rounds. mixed: the value shown is one of
// several (a vector whose entries differ): drawn hollow. driven: something
// else sets it (a cable, the timeline): it follows and cannot be turned.
// Returns true when the user changed it.
inline bool knob(const char* id, float& value, float lo, float hi, float resetTo, const char* label,
                 const std::string& valueText, bool integer, bool mixed, bool driven, ImU32 accent) {
    const float scale = ImGui::GetFontSize() / 13.0f;
    const ImVec2 size(kWidth * scale, kHeight * scale);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, size);
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    bool changed = false;
    const float range = hi > lo ? hi - lo : 1.0f;
    if(!driven) {
        // The drag runs on an unrounded value kept while the knob is held:
        // an integer's steps are smaller than one frame's movement, and
        // rounding each frame would snap it back every time.
        ImGuiStorage* storage = ImGui::GetStateStorage();
        const ImGuiID dragKey = ImGui::GetItemID();
        if(ImGui::IsItemActivated()) storage->SetFloat(dragKey, value);
        if(active && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)) {
            const float dy = -ImGui::GetIO().MouseDelta.y;
            if(dy != 0.0f) {
                const bool fine = ImGui::GetIO().KeyShift;
                float perPixel = range / (fine ? 900.0f : 160.0f);
                // A few integer steps (a mode, an octave) still move every ~20 px.
                if(integer) perPixel = std::max(perPixel, 1.0f / (fine ? 60.0f : 20.0f));
                const float dragged = std::clamp(storage->GetFloat(dragKey, value) + dy * perPixel, lo, hi);
                storage->SetFloat(dragKey, dragged);
                const float next = integer ? std::round(dragged) : dragged;
                if(next != value) { value = next; changed = true; }
            }
        }
        if(hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            const float next = std::clamp(resetTo, lo, hi);
            if(next != value) { value = next; changed = true; }
        }
    }

    auto* draw = ImGui::GetWindowDrawList();
    const float radius = 12.0f * scale;
    const ImVec2 centre(at.x + size.x * 0.5f, at.y + radius + 2.0f * scale);
    const float start = IM_PI * 0.75f, sweep = IM_PI * 1.5f;
    const float t = std::clamp((value - lo) / range, 0.0f, 1.0f);
    const ImU32 track = ImGui::GetColorU32(ImGuiCol_FrameBg);
    const ImU32 on = driven ? ImGui::GetColorU32(ImGuiCol_TextDisabled) : accent;
    draw->PathArcTo(centre, radius, start, start + sweep, 24);
    draw->PathStroke(track, 0, 3.0f * scale);
    if(t > 0.0f) {
        draw->PathArcTo(centre, radius, start, start + sweep * t, 24);
        draw->PathStroke(on, 0, 3.0f * scale);
    }
    const float angle = start + sweep * t;
    const ImVec2 tip(centre.x + std::cos(angle) * radius * 0.7f, centre.y + std::sin(angle) * radius * 0.7f);
    const ImU32 text = ImGui::GetColorU32(driven ? ImGuiCol_TextDisabled : ImGuiCol_Text);
    draw->AddLine(centre, tip, text, 2.0f * scale);
    if(mixed) draw->AddCircle(centre, radius * 0.35f, on, 12, 1.0f * scale);
    else draw->AddCircleFilled(centre, 2.0f * scale, text);

    // Label and value, small, clipped to the column.
    auto* font = ImGui::GetFont();
    const float small = ImGui::GetFontSize() * 0.82f;
    auto line = [&](const std::string& s, float y, ImU32 colour) {
        const ImVec2 extent = font->CalcTextSizeA(small, FLT_MAX, 0.0f, s.c_str());
        const float x = at.x + std::max(0.0f, (size.x - extent.x) * 0.5f);
        draw->PushClipRect(at, ImVec2(at.x + size.x, at.y + size.y), true);
        draw->AddText(font, small, ImVec2(x, y), colour, s.c_str());
        draw->PopClipRect();
    };
    const float labelY = centre.y + radius + 3.0f * scale;
    line(label, labelY, text);
    line(valueText, labelY + small + 1.0f * scale, ImGui::GetColorU32(ImGuiCol_TextDisabled));
    if((hovered || active) && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId))
        ImGui::SetTooltip("%s: %s%s", label, valueText.c_str(),
                          driven ? "\n(set by a cable or the timeline)" : "\nDrag; Shift: fine; double-click: reset; Cmd-click: type");
    return changed;
}

} // namespace ofxOceanodeTimelineKnob
