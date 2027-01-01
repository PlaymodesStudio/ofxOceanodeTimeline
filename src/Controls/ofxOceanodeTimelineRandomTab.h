//
//  ofxOceanodeTimelineRandomTab.h
//  ofxOceanodeTimeline
//
//  The piano roll's "Random" tab: the lane's notes drawn at random
//  (Timeline/ofxOceanodeTimelineRandomNotes.h holds what it does; this draws
//  it).
//

#pragma once

#include "ofxOceanodeTimelineRandomNotes.h"
#include "imgui.h"
#include <random>

namespace ofxOceanodeTimelineRandomNotes {

inline void draw(ofxOceanodeTimelinePianoToolContext& context) {
    auto& lane = context.lane;
    State st = load(lane);
    auto& roll = st.roll;
    namespace theory = ofxOceanodeTimelineHarmonyTheory;

    if(!st.on) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("The roll's notes are drawn at random, one event after another: each its own length, keys, velocity and "
                            "note handle values, with rests. The controls change it live, while it plays.");
        ImGui::PopTextWrapPos();
        const auto other = support::otherToolOn(lane, kKey);
        ImGui::BeginDisabled(!other.empty());
        if(ImGui::Button("Draw this roll at random", ImVec2(-FLT_MIN, 0.0f))) {
            st.on = true;
            render(st, context);
            store(lane, st);
        }
        ImGui::EndDisabled();
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip(other.empty() ? "Replaces the roll's notes with random ones (one undo step).\nFreeze keeps the notes as ordinary notes."
                                            : "The %s writes this roll's notes: switch it off first.", other.c_str());
        return;
    }
    syncHandles(roll, lane);

    bool changed = false;
    if(ImGui::Button("Freeze to notes")) { forget(lane); return; }
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Keeps the notes as ordinary notes and lets go of the settings");
    ImGui::SameLine();
    if(support::hashNotes(lane.pianoNotes) != st.rendered) ImGui::TextColored(ImVec4(0.95f, 0.7f, 0.3f, 1.0f), "Notes changed by hand: a control draws over them");
    else ImGui::TextDisabled("%d notes", static_cast<int>(lane.pianoNotes.size()));

    const float labelWidth = ImGui::CalcTextSize("Velocity").x + ImGui::GetStyle().ItemSpacing.x;
    auto row = [&](const char* label) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label);
        ImGui::SameLine(labelWidth);
        ImGui::SetNextItemWidth(-FLT_MIN);
    };
    auto tip = [](const char* text) { if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s", text); };
    auto sliderF = [&](const char* label, const char* id, float& v, float lo, float hi, const char* help) {
        row(label);
        if(ImGui::SliderFloat(id, &v, lo, hi, "%.2f")) { v = std::clamp(v, lo, hi); changed = true; }
        tip(help);
    };
    auto sliderI = [&](const char* label, const char* id, int& v, int lo, int hi, const char* help) {
        row(label);
        if(ImGui::SliderInt(id, &v, lo, hi)) { v = std::clamp(v, lo, hi); changed = true; }
        tip(help);
    };
    // A range: its low and high ends on one row.
    auto range = [&](const char* label, const char* id, float& lo, float& hi, float min, float max, float speed, const char* format, const char* help) {
        row(label);
        if(ImGui::DragFloatRange2(id, &lo, &hi, speed, min, max, format, format, ImGuiSliderFlags_AlwaysClamp)) changed = true;
        tip(help);
    };
    auto combo = [&](const char* label, const char* id, int& value, const std::vector<std::string>& names, const char* help) {
        row(label);
        value = std::clamp(value, 0, static_cast<int>(names.size()) - 1);
        if(ImGui::BeginCombo(id, names[static_cast<size_t>(value)].c_str())) {
            for(int i = 0; i < static_cast<int>(names.size()); ++i)
                if(ImGui::Selectable(names[static_cast<size_t>(i)].c_str(), i == value)) { value = i; changed = true; }
            ImGui::EndCombo();
        }
        tip(help);
    };
    static const char* const noteNames[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    auto pitchSlider = [&](const char* label, const char* id, int& v, const char* help) {
        row(label);
        char format[24];
        std::snprintf(format, sizeof(format), "%s%d (%%d)", noteNames[((v % 12) + 12) % 12], v / 12 - 1);
        if(ImGui::SliderInt(id, &v, 0, 127, format)) { v = std::clamp(v, 0, 127); changed = true; }
        tip(help);
    };

    ImGui::SeparatorText("Keys");
    pitchSlider("Lowest", "##randomMin", roll.minPitch, "The lowest key it draws");
    pitchSlider("Highest", "##randomMax", roll.maxPitch, "The highest key it draws");
    {
        std::vector<std::string> scales = {"Every key", "Harmony track"};
        for(const auto& type : theory::scaleTypes()) scales.push_back(type.name);
        int index = roll.scaleMode == ScaleChromatic ? 0 : 1;
        if(roll.scaleMode == ScaleNamed) {
            index = 2;
            for(size_t i = 0; i < theory::scaleTypes().size(); ++i) if(roll.scaleName == theory::scaleTypes()[i].name) index = 2 + static_cast<int>(i);
        }
        const int before = index;
        combo("Scale", "##randomScale", index, scales,
              "Every key: any semitone in the range.\nHarmony track: the scale sounding there under each event.\nOr a named scale from Root.");
        if(index != before) {
            roll.scaleMode = index == 0 ? ScaleChromatic : index == 1 ? ScaleHarmony : ScaleNamed;
            if(index >= 2) roll.scaleName = theory::scaleTypes()[static_cast<size_t>(index - 2)].name;
        }
        if(roll.scaleMode == ScaleHarmony) {
            bool chordTones = roll.chordTones != 0;
            if(ImGui::Checkbox("Chord tones only##randomChordTones", &chordTones)) roll.chordTones = chordTones ? 1 : 0;
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Only the notes of the chord sounding under each event, instead of its whole scale.");
        }
        if(roll.scaleMode == ScaleNamed || (roll.scaleMode == ScaleHarmony && !support::hasHarmony(context.harmony))) {
            if(roll.scaleMode == ScaleHarmony) ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f), "The Harmony track is empty: %s from Root plays.", roll.scaleName.c_str());
            std::vector<std::string> roots(noteNames, noteNames + 12);
            combo("Root", "##randomRoot", roll.root, roots, "The named scale's root");
        }
    }
    sliderI("Voices", "##randomVoices", roll.voices, 1, 32, "How many notes an event plays at once, each on a key of its own");
    if(roll.voices > 1) {
        if(roll.lines == 0) sliderI("Fewest", "##randomVoicesMin", roll.voicesMin, 0, roll.voices,
                                    "Above 0, each event draws how many notes it plays, from this to Voices: chords of different sizes.\n0: always Voices");
        row("Each on its own");
        bool lines = roll.lines != 0;
        if(ImGui::Checkbox("##randomLines", &lines)) { roll.lines = lines ? 1 : 0; changed = true; }
        tip("Every voice is a line of its own, with its own lengths, rests and keys:\nvoices that come and go one by one, instead of chords that start together");
    }

    ImGui::SeparatorText("Rhythm");
    range("Length", "##randomLength", roll.lengthMin, roll.lengthMax, 1.0f / 32.0f, 64.0f, 0.02f, "%.3f",
          "An event's length in beats, drawn in this range (then divided by Divide)");
    range("Divide", "##randomDivide", roll.divideMin, roll.divideMax, 1.0f, 64.0f, 0.02f, "%.2f",
          "The drawn length is divided by a number drawn in this range.\n1 to 1: plain lengths. Length 1..8 and Divide 1..8: what a clock gives\nwhose division and multiplier are both drawn each cycle.");
    sliderF("Hold", "##randomHold", roll.hold, 0.0f, 16.0f, "Beats the keys and Divide are kept for: 4 with Length 1 and Divide 1 to 3 is a chord\nstruck one to three times a beat, other keys and another rate every bar.\nDivide is then a whole number. 0: drawn for each event.");
    sliderF("Grid", "##randomGrid", roll.grid, 0.0f, 4.0f, "Lengths in whole steps of this many beats (0.25 = a 16th). 0: any length");
    sliderF("Gate", "##randomGate", roll.gate, 0.02f, 1.0f, "How much of an event its notes sound (1: each runs into the next)");
    sliderF("Rests", "##randomRest", roll.restChance, 0.0f, 1.0f, "The chance an event is silent");

    ImGui::SeparatorText("Level");
    range("Velocity", "##randomVel", roll.minVel, roll.maxVel, 0.0f, 1.0f, 0.005f, "%.2f", "An event's velocity, drawn in this range.\nHow the level moves over each note is the lane's Level shape (Lane tab).");

    if(!roll.handles.empty()) {
        ImGui::SeparatorText("Note handles");
        for(auto& [id, handle] : roll.handles) {
            std::string name = context.handleName ? context.handleName(id) : std::string();
            if(name.empty()) name = id;
            ImGui::PushID(id.c_str());
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(name.c_str());
            ImGui::SameLine(labelWidth);
            ImGui::SetNextItemWidth(-FLT_MIN);
            if(ImGui::DragFloatRange2("##randomHandle", &handle.lo, &handle.hi, 0.005f, 0.0f, 1.0f, "%.2f", "%.2f", ImGuiSliderFlags_AlwaysClamp)) changed = true;
            tip("The part of this handle's range each event's value is drawn in (0..1 of the parameter's range)");
            ImGui::PopID();
        }
    }

    ImGui::Separator();
    {
        const float button = ImGui::CalcTextSize("New take").x + ImGui::GetStyle().FramePadding.x * 2.0f + ImGui::GetStyle().ItemSpacing.x;
        row("Seed");
        ImGui::SetNextItemWidth(-button);
        if(ImGui::DragInt("##randomSeed", &roll.seed, 1.0f, 0, 99999, roll.seed == 0 ? "0 (draws again each repeat)" : "%d")) { roll.seed = std::clamp(roll.seed, 0, 99999); changed = true; }
        tip("Above 0: the same draws in every repeat and every render.\n0: no seed, each repeat draws again (the roll shows one take).");
        ImGui::SameLine();
        if(ImGui::Button("New take##randomTake")) {
            static std::mt19937_64 generator{std::random_device{}()};
            if(roll.seed == 0) st.take = generator() | 1ULL;
            else roll.seed = std::uniform_int_distribution<int>(1, 99999)(generator);
            changed = true;
        }
        tip("Other draws: a new seed, or with seed 0 another take for the notes shown");
    }
    if(changed) {
        render(st, context);
        store(lane, st);
    }
}

// Once, when the timeline addon sets up.
inline void registerTool() {
    auto tool = hooks();
    tool.draw = [](ofxOceanodeTimelinePianoToolContext& context) { draw(context); };
    ofxOceanodeTimelineRegisterPianoTool(std::move(tool));
}

}  // namespace ofxOceanodeTimelineRandomNotes
