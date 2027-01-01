//
//  ofxOceanodeTimelineTempoLfoControls.h
//  ofxOceanodeTimeline
//
//  The controls of a BPM lane's tempo LFOs (Timeline/ofxOceanodeTimelineTempoLfo.h):
//  in the lane's "LFOs" popup, and under Wander in a free timeline's tempo
//  points popup. Returns whether anything changed; the caller writes it back.
//

#pragma once

#include "imgui.h"
#include "Timeline/ofxOceanodeTimelineTempoLfo.h"

inline bool ofxOceanodeTimelineTempoLfoControls(ofxOceanodeTimelineTempoLive& live) {
    namespace tools = ofxOceanodeTimelineTempoLfoTools;
    bool changed = false;
    ImGui::TextUnformatted("Tempo LFOs");
    if(ImGui::IsItemHovered())
        ImGui::SetTooltip("Move the tempo while it plays, on top of the points. Seed 0: another tempo in every pass of the loop\n"
                          "and every play; above 0: the same one always. Notes, clips, loops and Render Audio all follow it.\n"
                          "The timeline's ruler, seconds and clip widths stay on the written points, and while an\n"
                          "external clock sets the tempo the LFOs wait.");
    int remove = -1;
    for(size_t i = 0; i < live.lfos.size(); ++i) {
        auto& l = live.lfos[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::Separator();
        changed |= ImGui::Checkbox("##on", &l.on);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(130.0f);
        changed |= ImGui::Combo("##shape", &l.shape, tools::shapeNames(), tools::ShapeCount);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(60.0f);
        changed |= ImGui::InputDouble("beats##every", &l.every, 0.0, 0.0, "%.4g");
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("One cycle, in beats from beat 0");
        ImGui::SameLine();
        if(ImGui::SmallButton("x")) remove = static_cast<int>(i);
        int mode = l.toward ? 1 : 0;
        ImGui::SetNextItemWidth(90.0f);
        if(ImGui::Combo("##mode", &mode, "Add BPM\0Toward\0")) {
            l.toward = mode == 1;
            l.low = l.toward ? 60.0f : -10.0f;
            l.high = l.toward ? 90.0f : 10.0f;
            changed = true;
        }
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("Add BPM: from Low to High over the shape, added to the tempo.\n"
                              "Toward: pulls it to a tempo drawn between Low and High each cycle, all the way at the shape's top\n"
                              "(one under the Minimum counts as the Minimum: a Low far under it makes that likelier).");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(170.0f);
        changed |= ImGui::DragFloatRange2("##range", &l.low, &l.high, 0.5f, -999.0f, 999.0f, l.toward ? "%.0f" : "%+.1f", l.toward ? "%.0f" : "%+.1f");
        float chance = l.chance * 100.0f;
        ImGui::SetNextItemWidth(90.0f);
        if(ImGui::SliderFloat("##chance", &chance, 0.0f, 100.0f, "chance %.0f%%", ImGuiSliderFlags_AlwaysClamp)) { l.chance = chance / 100.0f; changed = true; }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("How likely each cycle is to act (a random shape: each of its points)");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(50.0f);
        changed |= ImGui::InputInt("seed##seed", &l.seed, 0);
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("0: drawn again in every pass and every play");
        ImGui::SetNextItemWidth(90.0f);
        changed |= ImGui::SliderFloat("##phase", &l.phase, 0.0f, 1.0f, "phase %.2f", ImGuiSliderFlags_AlwaysClamp);
        if(!tools::randomShape(l.shape)) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(90.0f);
            float wait = l.wait * 100.0f;
            if(ImGui::SliderFloat("##wait", &wait, 0.0f, 99.0f, "wait %.0f%%", ImGuiSliderFlags_AlwaysClamp)) { l.wait = wait / 100.0f; changed = true; }
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("This part of the cycle passes first, and the shape takes the rest:\na ritardando in its last beats is a Smooth ramp that waits.");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(90.0f);
            changed |= ImGui::DragFloat("##curve", &l.curve, 0.05f, 0.1f, 20.0f, "curve %.1f", ImGuiSliderFlags_AlwaysClamp);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("1: as the shape is. Above: it starts later, under 1 sooner.");
        }
        ImGui::PopID();
    }
    if(remove >= 0) { live.lfos.erase(live.lfos.begin() + remove); changed = true; }
    ImGui::Separator();
    if(ImGui::Button("Add LFO") && live.lfos.size() < 16) { live.lfos.emplace_back(); changed = true; }
    if(!live.lfos.empty()) {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(150.0f);
        changed |= ImGui::DragFloatRange2("held between##lfoRange", &live.minimum, &live.maximum, 0.5f, 1.0f, 999.0f, "%.0f", "%.0f");
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("The tempo never goes under or over these");
    }
    if(changed) tools::clamp(live);
    return changed;
}
