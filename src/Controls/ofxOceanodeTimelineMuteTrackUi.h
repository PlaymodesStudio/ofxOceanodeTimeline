//
//  ofxOceanodeTimelineMuteTrackUi.h
//  ofxOceanodeTimeline
//
//  The editor's side of Mute Tracks (ofxOceanodeTimelineTrack::isMuteTrack):
//  the Targets button on a Mute Track's pad with its popup (all channel
//  tracks or only some, each track ticked in or out, the glide), and the
//  "Mute tracks" submenu of a track that one can silence. Free functions of
//  the controller's translation unit (no controller state: the edits go
//  through the manager inside the controller's frame edit, so they undo).
//

#pragma once

#include "Timeline/ofxOceanodeTimeline.h"
#include "imgui.h"

#include <string>

namespace ofxOceanodeTimelineMuteTrackUi {

// "All", "All but 2", "3 tracks", "None": what the button says.
inline std::string targetsLabel(const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTrack& mute) {
    int channels = 0, targeted = 0, others = 0;
    for(const auto& track : sequence.tracks) {
        if(track.isChannelTrack() && !track.isMuteTrack) ++channels;
        if(!ofxOceanodeTimelineManager::muteTrackTargets(sequence, mute, track)) continue;
        if(track.isChannelTrack()) ++targeted; else ++others;
    }
    std::string label;
    if(mute.muteAll && targeted == channels && channels > 0) label = "All";
    else if(mute.muteAll && targeted > 0) label = "All but " + std::to_string(channels - targeted);
    else if(targeted > 0) label = std::to_string(targeted) + (targeted == 1 ? " track" : " tracks");
    if(others > 0) label += (label.empty() ? "" : " + ") + std::to_string(others) + (others == 1 ? " return" : " returns");
    return label.empty() ? "None" : label;
}

// The popup's body: mode, the tracks, the glide.
inline void drawTargets(ofxOceanodeTimelineManager& timeline, ofxOceanodeTimelineSequence& sequence, const std::string& muteId) {
    const auto* mute = timeline.getTrack(sequence, muteId);
    if(mute == nullptr || !mute->isMuteTrack) return;
    ImGui::TextUnformatted("While a block of this track is on, it silences:");
    int mode = mute->muteAll ? 0 : 1;
    if(ImGui::RadioButton("Every channel track", mode == 0)) timeline.setMuteTrackAll(sequence, muteId, true);
    if(ImGui::IsItemHovered())
        ImGui::SetTooltip("Every instrument track, the ones added later too, except those unticked below.\n"
                          "Returns (reverbs, echoes) and groups only when ticked: their tails ring through the gaps.");
    ImGui::SameLine();
    if(ImGui::RadioButton("Only the ticked ones", mode == 1)) timeline.setMuteTrackAll(sequence, muteId, false);
    ImGui::Separator();
    bool any = false;
    // (Indexes, not references: an edit may not move tracks, but stays safe.)
    for(size_t i = 0; i < sequence.tracks.size(); ++i) {
        const auto& candidate = sequence.tracks[i];
        if(!ofxOceanodeTimelineManager::muteTrackTargetable(candidate)) continue;
        any = true;
        int depth = 0;
        for(const auto* up = sequence.parentOf(candidate); up != nullptr && depth < 16; up = sequence.parentOf(*up)) ++depth;
        if(depth > 0) ImGui::Indent(14.0f * depth);
        ImGui::PushID(candidate.id.c_str());
        bool on = false;
        if(candidate.isFolder && !candidate.isMixerTrack()) {
            // A folder: ticked when every channel track in it is.
            int inside = 0, ticked = 0;
            for(const auto& other : sequence.tracks) {
                if(!other.isChannelTrack()) continue;
                for(const auto* up = sequence.parentOf(other); up != nullptr; up = sequence.parentOf(*up))
                    if(up == &candidate) { ++inside; if(ofxOceanodeTimelineManager::muteTrackTargets(sequence, *mute, other)) ++ticked; break; }
            }
            on = inside > 0 && ticked == inside;
            const ImU32 swatch = IM_COL32(candidate.color.r, candidate.color.g, candidate.color.b, 255);
            ImGui::PushStyleColor(ImGuiCol_CheckMark, swatch);
            const std::string label = candidate.name + "  (folder: " + std::to_string(ticked) + "/" + std::to_string(inside) + ")";
            if(ImGui::Checkbox(label.c_str(), &on)) {
                // Each channel track in it, one by one (ids first: the edits
                // touch only the Mute track, but keep it plain).
                std::vector<std::string> inside;
                for(const auto& other : sequence.tracks) {
                    if(!other.isChannelTrack()) continue;
                    for(const auto* up = sequence.parentOf(other); up != nullptr; up = sequence.parentOf(*up))
                        if(up == &candidate) { inside.push_back(other.id); break; }
                }
                for(const auto& id : inside) timeline.setMuteTrackTarget(sequence, muteId, id, on);
            }
            ImGui::PopStyleColor();
        } else {
            on = ofxOceanodeTimelineManager::muteTrackTargets(sequence, *mute, candidate);
            const ImU32 swatch = IM_COL32(candidate.color.r, candidate.color.g, candidate.color.b, 255);
            ImGui::PushStyleColor(ImGuiCol_CheckMark, swatch);
            std::string label = candidate.name;
            if(candidate.mixerRole == "return") label += "  (return)";
            else if(candidate.mixerRole == "group") label += "  (group bus)";
            if(ImGui::Checkbox(label.c_str(), &on)) timeline.setMuteTrackTarget(sequence, muteId, candidate.id, on);
            ImGui::PopStyleColor();
        }
        ImGui::PopID();
        if(depth > 0) ImGui::Unindent(14.0f * depth);
        mute = timeline.getTrack(sequence, muteId);
        if(mute == nullptr) return;
    }
    if(!any) ImGui::TextDisabled("No channel tracks yet: tracks made from \"+ Track > Instrument\".");
    ImGui::Separator();
    float glide = mute->muteGlideMs;
    ImGui::SetNextItemWidth(160.0f);
    if(ImGui::SliderFloat("Glide", &glide, 0.0f, 100.0f, "%.1f ms", ImGuiSliderFlags_AlwaysClamp))
        timeline.setMuteTrackGlide(sequence, muteId, glide);
    if(ImGui::IsItemHovered())
        ImGui::SetTooltip("The fade in and out of every gap, linear. It ends on the block's edges: a hit\n"
                          "where a block starts is already silent, the first one after it is whole.\n"
                          "5-20 ms is click-free and tight; longer softens the cuts.");
    int missing = 0;
    const int strips = timeline.muteTrackStripCount(sequence, *mute, &missing);
    if(missing > 0) ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.35f, 1.0f), "%d ticked track%s reach%s no mixer strip: not silenced.",
                                       missing, missing == 1 ? "" : "s", missing == 1 ? "es" : "");
    else ImGui::TextDisabled("%d mixer strip%s.", strips, strips == 1 ? "" : "s");
}

// The pad's button, the popup under it. Returns true when it was clicked.
inline bool drawTargetsButton(ofxOceanodeTimelineManager& timeline, ofxOceanodeTimelineSequence& sequence,
                              const ofxOceanodeTimelineTrack& mute, const std::string& label) {
    const std::string popup = "##muteTargets" + mute.id;
    const bool clicked = ImGui::SmallButton((label + "##muteTargetsButton" + mute.id).c_str());
    if(clicked) ImGui::OpenPopup(popup.c_str());
    if(ImGui::IsItemHovered() && !ImGui::IsPopupOpen(popup.c_str()))
        ImGui::SetTooltip("What this Mute track silences (click to choose)");
    if(ImGui::BeginPopup(popup.c_str())) {
        drawTargets(timeline, sequence, mute.id);
        ImGui::EndPopup();
    }
    return clicked;
}

// A track's menu: the Mute tracks of its timeline that silence it, ticked.
inline void drawMutedByMenu(ofxOceanodeTimelineManager& timeline, ofxOceanodeTimelineSequence& sequence,
                            const ofxOceanodeTimelineTrack& candidate) {
    if(!ofxOceanodeTimelineManager::muteTrackTargetable(candidate) || (candidate.isFolder && !candidate.isMixerTrack())) return;
    std::vector<std::string> mutes;
    for(const auto& track : sequence.tracks) if(track.isMuteTrack) mutes.push_back(track.id);
    if(mutes.empty()) return;
    const std::string candidateId = candidate.id;
    if(ImGui::BeginMenu("Mute tracks")) {
        for(const auto& id : mutes) {
            const auto* mute = timeline.getTrack(sequence, id);
            const auto* target = timeline.getTrack(sequence, candidateId);
            if(mute == nullptr || target == nullptr) continue;
            const bool on = ofxOceanodeTimelineManager::muteTrackTargets(sequence, *mute, *target);
            if(ImGui::MenuItem((mute->name + "##mutedBy" + id).c_str(), nullptr, on))
                timeline.setMuteTrackTarget(sequence, id, candidateId, !on);
        }
        ImGui::EndMenu();
    } else if(ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Which Mute tracks silence this track (a tick: their blocks cut it).");
    }
}

}
