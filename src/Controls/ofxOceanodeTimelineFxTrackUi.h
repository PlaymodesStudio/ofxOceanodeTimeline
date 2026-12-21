//
//  ofxOceanodeTimelineFxTrackUi.h
//  ofxOceanodeTimeline
//
//  The editor's side of FX Tracks (ofxOceanodeTimelineTrack::isFxTrack): the
//  Targets button on an FX Track's pad with its popup (as a Mute Track's,
//  plus the glide and the seed), and its Effects window: the effects (added
//  from a menu: the track makes their nodes and strips), the values each
//  sets while its blocks play, and the selected clip's draws (the chance a
//  block plays an effect, each effect's weight) and block pattern. Free
//  functions of the controller's translation unit; the edits go through the
//  manager (or straight into the track) inside the controller's gesture, so
//  each is one undo step.
//

#pragma once

#include "Timeline/ofxOceanodeTimeline.h"
#include "Timeline/ofxOceanodeTimelineAudioGraph.h"
#include "ofxOceanodeContainer.h"
#include "ofxOceanodeNodeModel.h"
#include "imgui.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <string>

namespace ofxOceanodeTimelineFxTrackUi {

inline std::string targetsLabel(const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTrack& fx) {
    int channels = 0, targeted = 0, groups = 0;
    for(const auto& track : sequence.tracks) {
        if(track.isChannelTrack()) ++channels;
        if(!ofxOceanodeTimelineManager::fxTrackTargets(sequence, fx, track)) continue;
        if(track.isChannelTrack()) ++targeted; else if(track.isMixerTrack()) ++groups;
    }
    std::string label;
    if(fx.fxAll && targeted == channels && channels > 0) label = "All";
    else if(fx.fxAll && targeted > 0) label = "All but " + std::to_string(channels - targeted);
    else if(targeted > 0) label = std::to_string(targeted) + (targeted == 1 ? " track" : " tracks");
    if(groups > 0) label += (label.empty() ? "" : " + ") + std::to_string(groups) + (groups == 1 ? " group" : " groups");
    return label.empty() ? "None" : label;
}

inline void drawTargets(ofxOceanodeTimelineManager& timeline, ofxOceanodeTimelineSequence& sequence, const std::string& fxId) {
    const auto* fx = timeline.getTrack(sequence, fxId);
    if(fx == nullptr || !fx->isFxTrack) return;
    ImGui::TextUnformatted("Its blocks play their effects on:");
    const int mode = fx->fxAll ? 0 : 1;
    if(ImGui::RadioButton("Every channel track", mode == 0)) timeline.setFxTrackAll(sequence, fxId, true);
    if(ImGui::IsItemHovered())
        ImGui::SetTooltip("Every instrument track, the ones added later too, except those unticked below.\n"
                          "Groups and returns only when ticked (a ticked return's reverb or echo goes through the effects too;\n"
                          "unticked, it gets the tracks' sends dry and rings on).");
    ImGui::SameLine();
    if(ImGui::RadioButton("Only the ticked ones", mode == 1)) timeline.setFxTrackAll(sequence, fxId, false);
    ImGui::Separator();
    bool any = false;
    for(size_t i = 0; i < sequence.tracks.size(); ++i) {
        const auto& candidate = sequence.tracks[i];
        if(!ofxOceanodeTimelineManager::fxTrackTargetable(candidate)) continue;
        any = true;
        int depth = 0;
        for(const auto* up = sequence.parentOf(candidate); up != nullptr && depth < 16; up = sequence.parentOf(*up)) ++depth;
        if(depth > 0) ImGui::Indent(14.0f * depth);
        ImGui::PushID(candidate.id.c_str());
        const ImU32 swatch = IM_COL32(candidate.color.r, candidate.color.g, candidate.color.b, 255);
        ImGui::PushStyleColor(ImGuiCol_CheckMark, swatch);
        if(candidate.isFolder && !candidate.isMixerTrack()) {
            std::vector<std::string> inside;
            int ticked = 0;
            for(const auto& other : sequence.tracks) {
                if(!other.isChannelTrack()) continue;
                for(const auto* up = sequence.parentOf(other); up != nullptr; up = sequence.parentOf(*up))
                    if(up == &candidate) {
                        inside.push_back(other.id);
                        if(ofxOceanodeTimelineManager::fxTrackTargets(sequence, *fx, other)) ++ticked;
                        break;
                    }
            }
            bool on = !inside.empty() && ticked == static_cast<int>(inside.size());
            const std::string label = candidate.name + "  (folder: " + std::to_string(ticked) + "/" + std::to_string(inside.size()) + ")";
            if(ImGui::Checkbox(label.c_str(), &on))
                for(const auto& id : inside) timeline.setFxTrackTarget(sequence, fxId, id, on);
        } else {
            bool on = ofxOceanodeTimelineManager::fxTrackTargets(sequence, *fx, candidate);
            std::string label = candidate.name;
            if(candidate.mixerRole == "group") label += "  (group bus)";
            else if(candidate.mixerRole == "return") label += "  (return)";
            if(ImGui::Checkbox(label.c_str(), &on)) timeline.setFxTrackTarget(sequence, fxId, candidate.id, on);
        }
        ImGui::PopStyleColor();
        ImGui::PopID();
        if(depth > 0) ImGui::Unindent(14.0f * depth);
        fx = timeline.getTrack(sequence, fxId);
        if(fx == nullptr) return;
    }
    if(!any) ImGui::TextDisabled("No channel tracks yet: tracks made from \"+ Track > Instrument\".");
    ImGui::Separator();
    float glide = fx->fxGlideMs;
    ImGui::SetNextItemWidth(160.0f);
    if(ImGui::SliderFloat("Glide", &glide, 0.0f, 100.0f, "%.1f ms", ImGuiSliderFlags_AlwaysClamp))
        timeline.setFxTrackGlide(sequence, fxId, glide);
    if(ImGui::IsItemHovered())
        ImGui::SetTooltip("The crossfade between the dry sound and an effect, each way, linear. It ends on\n"
                          "the block's edges: the block starts fully wet, the beat after it fully dry.");
    int seed = fx->fxSeed;
    ImGui::SetNextItemWidth(160.0f);
    if(ImGui::DragInt("Seed", &seed, 1.0f, 0, 99999)) timeline.setFxTrackSeed(sequence, fxId, seed);
    if(ImGui::IsItemHovered())
        ImGui::SetTooltip("0: new draws on every loop pass and every play.\nAbove 0: the same draws every time you play.");
    int missing = 0;
    const int strips = timeline.fxTrackStripCount(sequence, *fx, &missing);
    if(missing > 0) ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.35f, 1.0f), "%d ticked track%s reach%s no strip of its mixer (or play into a group): dry.",
                                       missing, missing == 1 ? "" : "s", missing == 1 ? "es" : "");
    else ImGui::TextDisabled("%d mixer strip%s play through it.", strips, strips == 1 ? "" : "s");
}

inline bool drawTargetsButton(ofxOceanodeTimelineManager& timeline, ofxOceanodeTimelineSequence& sequence,
                              const ofxOceanodeTimelineTrack& fx, const std::string& label) {
    const std::string popup = "##fxTargets" + fx.id;
    const bool clicked = ImGui::SmallButton((label + "##fxTargetsButton" + fx.id).c_str());
    if(clicked) ImGui::OpenPopup(popup.c_str());
    if(ImGui::IsItemHovered() && !ImGui::IsPopupOpen(popup.c_str()))
        ImGui::SetTooltip("Which tracks this FX track plays its effects on (click to choose)");
    if(ImGui::BeginPopup(popup.c_str())) {
        drawTargets(timeline, sequence, fx.id);
        ImGui::EndPopup();
    }
    return clicked;
}

// Which FX tracks have their Effects window open (by track id).
inline std::map<std::string, bool>& windowsOpen() {
    static std::map<std::string, bool> open;
    return open;
}

inline bool drawEffectsButton(const ofxOceanodeTimelineTrack& fx) {
    bool& open = windowsOpen()[fx.id];
    if(open) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    const bool clicked = ImGui::SmallButton(("FX##fxEffectsButton" + fx.id).c_str());
    if(open) ImGui::PopStyleColor();
    if(clicked) open = !open;
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Its effects, what their blocks set, and the selected clip's draws");
    return clicked;
}

inline float buttonWidth(const char* label) {
    return ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2.0f;
}

// A parameter's range for the value editors: integer, toggle.
struct ValueRange { float lo = 0.0f, hi = 1.0f; bool integer = false, toggle = false; bool ok = false; };
inline ValueRange rangeOf(ofxOceanodeAbstractParameter& parameter) {
    ValueRange range;
    const std::string type = parameter.valueType();
    if(type == typeid(float).name()) {
        auto& p = parameter.cast<float>().getParameter();
        range = {p.getMin(), p.getMax(), false, false, true};
    } else if(type == typeid(int).name()) {
        auto& p = parameter.cast<int>().getParameter();
        range = {static_cast<float>(p.getMin()), static_cast<float>(p.getMax()), true, false, true};
    } else if(type == typeid(bool).name()) {
        range = {0.0f, 1.0f, false, true, true};
    } else if(type == typeid(std::vector<float>).name()) {
        auto& p = parameter.cast<std::vector<float>>().getParameter();
        range = {p.getMin().empty() ? 0.0f : p.getMin()[0], p.getMax().empty() ? 1.0f : p.getMax()[0], false, false, true};
    } else if(type == typeid(std::vector<int>).name()) {
        auto& p = parameter.cast<std::vector<int>>().getParameter();
        range = {p.getMin().empty() ? 0.0f : static_cast<float>(p.getMin()[0]),
                 p.getMax().empty() ? 1.0f : static_cast<float>(p.getMax()[0]), true, false, true};
    }
    if(range.hi <= range.lo) range.hi = range.lo + 1.0f;
    return range;
}
inline float currentValue(ofxOceanodeAbstractParameter& parameter) {
    const std::string type = parameter.valueType();
    if(type == typeid(float).name()) return parameter.cast<float>().getParameter().get();
    if(type == typeid(int).name()) return static_cast<float>(parameter.cast<int>().getParameter().get());
    if(type == typeid(bool).name()) return parameter.cast<bool>().getParameter().get() ? 1.0f : 0.0f;
    if(type == typeid(std::vector<float>).name()) {
        const auto& v = parameter.cast<std::vector<float>>().getParameter().get();
        return v.empty() ? 0.0f : v[0];
    }
    if(type == typeid(std::vector<int>).name()) {
        const auto& v = parameter.cast<std::vector<int>>().getParameter().get();
        return v.empty() ? 0.0f : static_cast<float>(v[0]);
    }
    return 0.0f;
}
inline ofxOceanodeAbstractParameter* parameterOf(ofxOceanodeNodeModel* node, const std::string& name) {
    if(node == nullptr) return nullptr;
    for(auto& entry : node->getParameterGroup())
        if(entry->getEscapedName() == name) return dynamic_cast<ofxOceanodeAbstractParameter*>(entry.get());
    return nullptr;
}

// One number of a value row: a slider, a toggle, or a whole number.
inline bool valueEditor(const char* id, float& value, const ValueRange& range, float width) {
    ImGui::SetNextItemWidth(width);
    if(range.toggle) {
        bool on = value >= 0.5f;
        if(ImGui::Checkbox(id, &on)) { value = on ? 1.0f : 0.0f; return true; }
        return false;
    }
    if(range.integer) {
        int number = static_cast<int>(std::lround(value));
        if(ImGui::DragInt(id, &number, 0.1f, static_cast<int>(range.lo), static_cast<int>(range.hi))) { value = static_cast<float>(number); return true; }
        return false;
    }
    const float speed = (range.hi - range.lo) / 400.0f;
    return ImGui::DragFloat(id, &value, speed, range.lo, range.hi, "%.3g", ImGuiSliderFlags_AlwaysClamp);
}

// The Effects window of FX track `fxId`; `clipId` the selected clip of it (empty: none).
inline void drawWindow(ofxOceanodeTimelineManager& timeline, ofxOceanodeTimelineSequence& sequence, const std::string& fxId,
                       ofxOceanodeContainer* canvas, const std::string& clipId) {
    auto open = windowsOpen().find(fxId);
    if(open == windowsOpen().end() || !open->second) return;
    auto* fx = timeline.getTrack(sequence, fxId);
    if(fx == nullptr || !fx->isFxTrack) { windowsOpen().erase(fxId); return; }
    ImGui::SetNextWindowSize(ImVec2(560.0f, 520.0f), ImGuiCond_FirstUseEver);
    bool visible = true;
    const std::string title = "FX: " + fx->name + "###fxTrackWindow" + fxId;
    if(!ImGui::Begin(title.c_str(), &visible)) {
        ImGui::End();
        open->second = visible;
        return;
    }
    open->second = visible;
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();

    // ---- The track: targets, glide, seed, its return ----
    drawTargetsButton(timeline, sequence, *fx, "Targets: " + targetsLabel(sequence, *fx));
    fx = timeline.getTrack(sequence, fxId);
    if(fx == nullptr) { ImGui::End(); return; }
    ImGui::SameLine();
    if(timeline.fxReturnNode(*fx) != nullptr)
        ImGui::TextDisabled("FX output %d, return %s", fx->fxSlot + 1, fx->fxReturn.c_str());
    else
        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.35f, 1.0f), "Its return node is not made (needs the Song's mixer).");

    // ---- Effects ----
    ImGui::SeparatorText("Effects");
    ImGui::TextDisabled("Each block plays one of them (or none): the effect's strip opens, the dry one closes.");
    std::string removeEffect;
    for(size_t k = 0; k < fx->fxEffects.size(); ++k) {
        auto& effect = fx->fxEffects[k];
        ImGui::PushID(effect.id.c_str());
        auto* node = timeline.fxEffectNode(*fx, effect);
        ImVec4 color(effect.color.r / 255.0f, effect.color.g / 255.0f, effect.color.b / 255.0f, 1.0f);
        ImGui::ColorButton("##swatch", color, ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoInputs, ImVec2(12, 12));
        ImGui::SameLine();
        char name[128];
        std::snprintf(name, sizeof(name), "%s", effect.name.c_str());
        ImGui::SetNextItemWidth(160.0f);
        if(ImGui::InputText("##name", name, sizeof(name))) effect.name = name;
        ImGui::SameLine();
        if(node == nullptr) ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.4f, 1.0f), "node missing");
        else ImGui::TextDisabled("%s", node->getParameterGroup().getName().c_str());
        ImGui::SameLine();
        if(ImGui::SmallButton("Remove")) removeEffect = effect.id;
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Its node goes (its strip stays, unpatched); its blocks play the others.");
        // Its values: what its blocks set.
        std::string removeValue;
        for(size_t j = 0; j < effect.values.size(); ++j) {
            auto& value = effect.values[j];
            ImGui::PushID(static_cast<int>(j));
            auto* valueNode = value.node == effect.node ? node : nullptr;
            auto* parameter = parameterOf(valueNode, value.parameter);
            const ValueRange range = parameter != nullptr ? rangeOf(*parameter) : ValueRange{0.0f, 1.0f, false, false, false};
            ImGui::Indent(20.0f);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(value.parameter.c_str());
            ImGui::SameLine(150.0f);
            ImGui::TextDisabled("block");
            ImGui::SameLine();
            valueEditor("##block", value.block, range, 70.0f);
            if(!range.toggle) {
                ImGui::SameLine();
                ImGui::Checkbox("ramp to##ramp", &value.ramp);
                if(ImGui::IsItemHovered()) ImGui::SetTooltip("Sweep from the block value to this one over the block (in 1/64 beat steps, on the grid).");
                if(value.ramp) { ImGui::SameLine(); valueEditor("##end", value.end, range, 70.0f); }
            }
            ImGui::SameLine();
            ImGui::TextDisabled("rest");
            ImGui::SameLine();
            valueEditor("##rest", value.rest, range, 70.0f);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Outside its blocks, while playing. (Stopped, the node keeps what it has: set it there and hear it.)");
            // Or one of a list, drawn per block ("4, 2.667, 2": a repeater's lengths).
            {
                static std::map<std::string, std::string> drafts;   // (the field while typed in)
                const std::string key = fxId + "/" + effect.id + "/" + std::to_string(j);
                std::string text;
                for(size_t c = 0; c < value.choices.size(); ++c) {
                    char number[32];
                    std::snprintf(number, sizeof(number), "%s%g", c ? ", " : "", value.choices[c]);
                    text += number;
                }
                auto draft = drafts.find(key);
                char buffer[256];
                std::snprintf(buffer, sizeof(buffer), "%s", draft != drafts.end() ? draft->second.c_str() : text.c_str());
                ImGui::SameLine();
                ImGui::SetNextItemWidth(130.0f);
                if(ImGui::InputTextWithHint("##choices", "or draw from...", buffer, sizeof(buffer))) drafts[key] = buffer;
                if(ImGui::IsItemDeactivatedAfterEdit()) {
                    value.choices.clear();
                    for(const auto& token : ofSplitString(buffer, ",", true, true))
                        if(!token.empty()) value.choices.push_back(ofToFloat(token));
                    drafts.erase(key);
                }
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("A list (comma separated): each block draws one of them, evenly, instead of the\n"
                                      "block value. BeatRepeat Pro's Repeat: 4 a beat, 2.667 a dotted beat, 2 half a bar...");
            }
            ImGui::SameLine();
            if(ImGui::SmallButton("Now") && parameter != nullptr) value.block = value.end = currentValue(*parameter);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Its block value from what the node has now (stop, set it on the node, then Now).");
            ImGui::SameLine();
            if(ImGui::SmallButton("x")) removeValue = std::to_string(j);
            ImGui::Unindent(20.0f);
            ImGui::PopID();
        }
        if(!removeValue.empty()) timeline.removeFxValue(sequence, fxId, effect.id, static_cast<size_t>(std::stoul(removeValue)));
        // A value to add: one of its node's controls.
        ImGui::Indent(20.0f);
        if(node != nullptr && ImGui::BeginCombo("##addValue", "+ Value", ImGuiComboFlags_NoArrowButton | ImGuiComboFlags_HeightLarge)) {
            for(auto& entry : node->getParameterGroup()) {
                auto* parameter = dynamic_cast<ofxOceanodeAbstractParameter*>(entry.get());
                if(parameter == nullptr || !rangeOf(*parameter).ok) continue;
                const std::string escaped = parameter->getEscapedName();
                if(escaped == "N_Chan" || escaped == "N Chan") continue;
                if(ImGui::Selectable(parameter->getName().c_str()))
                    timeline.addFxValue(sequence, fxId, effect.id, effect.node, escaped);
            }
            ImGui::EndCombo();
        }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("A control of the effect its blocks set (a filter's cutoff, a repeater's Go...).\n"
                                                     "Everything else stays as you set it on the node.");
        ImGui::Unindent(20.0f);
        ImGui::PopID();
        fx = timeline.getTrack(sequence, fxId);
        if(fx == nullptr) { ImGui::End(); return; }
    }
    if(!removeEffect.empty()) timeline.requestFxEffectRemoval(sequence, fxId, removeEffect);
    // + Effect: any effect the audio addon offers.
    if(ImGui::Button("+ Effect")) ImGui::OpenPopup("##fxAddEffect");
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Makes the effect's node, fed by this track's return, and a mixer strip for it.");
    if(ImGui::BeginPopup("##fxAddEffect")) {
        static char filter[64] = "";
        if(ImGui::IsWindowAppearing()) { filter[0] = '\0'; ImGui::SetKeyboardFocusHere(); }
        ImGui::SetNextItemWidth(220.0f);
        ImGui::InputTextWithHint("##fxFilter", "Search effects", filter, sizeof(filter));
        auto lower = [](std::string text) { for(char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); return text; };
        const std::string wanted = lower(filter);
        std::vector<ofxOceanodeTimelineAudioModel> models;
        if(provider != nullptr && canvas != nullptr) models = provider->audioModels(*canvas);
        ImGui::BeginChild("##fxModels", ImVec2(320.0f, 300.0f));
        bool any = false;
        for(const auto& model : models) {
            if(model.role != ofxOceanodeTimelineAudioModel::Role::Effect) continue;
            const std::string label = model.label + "  - " + model.category;
            if(!wanted.empty() && lower(label).find(wanted) == std::string::npos) continue;
            any = true;
            if(ImGui::Selectable((label + "##" + model.name).c_str())) {
                timeline.requestFxEffect(sequence, fxId, model.name, model.label);
                ImGui::CloseCurrentPopup();
            }
        }
        if(!any) ImGui::TextDisabled("No effect matches.");
        ImGui::EndChild();
        ImGui::EndPopup();
    }

    // ---- The selected clip: its draws and its blocks ----
    ImGui::SeparatorText("Selected clip");
    auto* clip = clipId.empty() ? nullptr : timeline.getClip(sequence, fxId, clipId);
    if(clip == nullptr) {
        ImGui::TextDisabled("Select a clip of this track: its blocks draw their effect from its chances.");
    } else {
        ImGui::Text("%s", clip->name.c_str());
        float chance = clip->fxChance * 100.0f;
        ImGui::SetNextItemWidth(200.0f);
        if(ImGui::SliderFloat("Plays an effect", &chance, 0.0f, 100.0f, "%.0f %%", ImGuiSliderFlags_AlwaysClamp))
            timeline.setClipFxChance(sequence, fxId, clipId, chance / 100.0f);
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("The chance each block plays an effect at all (else it stays dry).");
        double total = 0.0;
        for(const auto& effect : fx->fxEffects) {
            const auto found = clip->fxWeights.find(effect.id);
            total += found == clip->fxWeights.end() ? 1.0 : found->second;
        }
        for(const auto& effect : fx->fxEffects) {
            const auto found = clip->fxWeights.find(effect.id);
            float weight = found == clip->fxWeights.end() ? 1.0f : found->second;
            ImGui::PushID(effect.id.c_str());
            ImGui::SetNextItemWidth(200.0f);
            const float share = total > 0.0 ? static_cast<float>(weight / total) * clip->fxChance * 100.0f : 0.0f;
            char format[48];
            std::snprintf(format, sizeof(format), "%%.1f  (%.0f%%%% of blocks)", share);
            if(ImGui::SliderFloat(effect.name.c_str(), &weight, 0.0f, 10.0f, format, ImGuiSliderFlags_AlwaysClamp))
                timeline.setClipFxWeight(sequence, fxId, clipId, effect.id, weight);
            ImGui::PopID();
            clip = timeline.getClip(sequence, fxId, clipId);
            fx = timeline.getTrack(sequence, fxId);
            if(clip == nullptr || fx == nullptr) { ImGui::End(); return; }
        }
        if(fx->fxEffects.empty()) ImGui::TextDisabled("No effects yet.");
        ImGui::Separator();
        static int everyBars = 2;
        static float lastBeats = 2.0f;
        ImGui::TextUnformatted("Blocks: the last");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(60.0f);
        ImGui::DragFloat("##lastBeats", &lastBeats, 0.05f, 0.125f, 16.0f, "%.3g");
        ImGui::SameLine();
        ImGui::TextUnformatted("beats of every");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(50.0f);
        ImGui::DragInt("##everyBars", &everyBars, 0.05f, 1, 16);
        ImGui::SameLine();
        ImGui::TextUnformatted("bars");
        ImGui::SameLine();
        if(ImGui::Button("Fill")) timeline.fillFxPattern(sequence, fxId, clipId, everyBars, lastBeats);
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Replaces the clip's blocks with that pattern (draw or edit them in its lane as any Toggle lane).");
    }
    ImGui::End();
}

}
