//
//  ofxOceanodeTimelineWalkTab.h
//  ofxOceanodeTimeline
//
//  The piano roll's "Walk" tab: the lane's notes as a Jazz Walk
//  (Timeline/ofxOceanodeTimelineWalk.h holds what it does; this draws it).
//  The controls are the Jazz Walk node's, by the same names.
//

#pragma once

#include "ofxOceanodeTimelineWalk.h"
#include "imgui.h"
#include <random>

namespace ofxOceanodeTimelineWalk {

inline void draw(ofxOceanodeTimelinePianoToolContext& context) {
    auto& lane = context.lane;
    State st = load(lane);
    auto& roll = st.roll;
    auto& w = roll.walk;
    namespace theory = ofxOceanodeTimelineHarmonyTheory;

    if(!st.on) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("The roll's notes become a Jazz Walk: a melody that wanders over the scale, pulled towards chord tones, "
                            "with phrases, rests, repeated motifs and trills. The controls change it live, while it plays.");
        ImGui::PopTextWrapPos();
        const auto other = support::otherToolOn(lane, kKey);
        ImGui::BeginDisabled(!other.empty());
        if(ImGui::Button("Walk this roll", ImVec2(-FLT_MIN, 0.0f))) {
            st.on = true;
            render(st, context);
            store(lane, st);
        }
        ImGui::EndDisabled();
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip(other.empty() ? "Replaces the roll's notes with the walk (one undo step).\nFreeze keeps the notes as ordinary notes."
                                            : "The %s writes this roll's notes: switch it off first.", other.c_str());
        return;
    }

    bool changed = false;
    if(ImGui::Button("Freeze to notes")) { forget(lane); return; }
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Keeps the notes as ordinary notes and lets go of the walk's settings");
    ImGui::SameLine();
    if(support::hashNotes(lane.pianoNotes) != st.rendered) ImGui::TextColored(ImVec4(0.95f, 0.7f, 0.3f, 1.0f), "Notes changed by hand: a control writes the walk over them");
    else ImGui::TextDisabled("%d notes", static_cast<int>(lane.pianoNotes.size()));

    const float labelWidth = ImGui::CalcTextSize("Chord strength").x + ImGui::GetStyle().ItemSpacing.x;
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

    ImGui::SeparatorText("Harmony");
    {
        std::vector<std::string> scales = {"Harmony track"};
        for(const auto& type : theory::scaleTypes()) scales.push_back(type.name);
        int index = 0;
        if(roll.scaleMode == ScaleNamed) {
            index = 1;
            for(size_t i = 0; i < theory::scaleTypes().size(); ++i) if(roll.scaleName == theory::scaleTypes()[i].name) index = 1 + static_cast<int>(i);
        }
        const int before = index;
        combo("Scale", "##walkScale", index, scales,
              "Harmony track: the scale and the chord sounding there under each note.\nOr a named scale from Root, with its 1-3-5 as the chord.");
        if(index != before) {
            roll.scaleMode = index == 0 ? ScaleHarmony : ScaleNamed;
            if(index >= 1) roll.scaleName = theory::scaleTypes()[static_cast<size_t>(index - 1)].name;
        }
        if(roll.scaleMode == ScaleNamed || !support::hasHarmony(context.harmony)) {
            if(roll.scaleMode == ScaleHarmony) ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f), "The Harmony track is empty: %s from Root plays.", roll.scaleName.c_str());
            std::vector<std::string> roots(noteNames, noteNames + 12);
            combo("Root", "##walkRoot", roll.root, roots, "The named scale's root");
        }
    }
    sliderF("Chord strength", "##walkChordStr", w.chordStrength, 0.0f, 1.0f, "How strongly the walk is pulled to chord tones (and holds them longer)");

    ImGui::SeparatorText("Range and walk");
    pitchSlider("Lowest", "##walkMin", w.minPitch, "The lowest note of the walk");
    pitchSlider("Highest", "##walkMax", w.maxPitch, "The highest note of the walk");
    sliderF("Transpose", "##walkTranspose", w.transpose, -48.0f, 48.0f, "Semitones added to every note");
    sliderF("Chance", "##walkChance", w.chance, 0.0f, 1.0f, "The chance each note moves (else it repeats the last)");
    sliderI("Max step", "##walkMaxStep", w.maxStep, 1, 12, "The furthest it moves at once, in scale steps");

    ImGui::SeparatorText("Rhythm");
    {
        // The note lengths it draws from, in beats.
        row("Lengths");
        static std::map<std::string, std::string> texts;
        auto& text = texts[lane.id];
        if(!ImGui::IsItemActive() && text.empty()) {
            for(size_t i = 0; i < w.durations.size(); ++i) { char b[16]; std::snprintf(b, sizeof(b), "%s%g", i ? ", " : "", w.durations[i]); text += b; }
        }
        char buffer[128];
        std::snprintf(buffer, sizeof(buffer), "%s", text.c_str());
        if(ImGui::InputText("##walkDurs", buffer, sizeof(buffer), ImGuiInputTextFlags_EnterReturnsTrue)) {
            Roll parsed = roll;
            settingsFromJson({{"durations", std::string(buffer)}}, parsed);
            w.durations = parsed.walk.durations;
            text.clear();
            changed = true;
        } else text = buffer;
        tip("The note lengths the walk draws from, in beats, separated by commas (0.25 = a 16th). A length written twice is twice as likely. Enter to apply.");
    }
    sliderF("Length bias", "##walkDurBias", w.durBias, -1.0f, 1.0f, "Left: shorter notes; right: longer notes");
    sliderF("Runs", "##walkRun", w.runProb, 0.0f, 1.0f, "After a short note, the chance of going on with short ones (a run)");
    sliderF("Activity", "##walkActivity", w.activity, 0.0f, 1.0f, "After a long note (the end of a phrase), the chance it goes on playing instead of resting a few beats");
    sliderF("Silences", "##walkSilence", w.silenceChance, 0.0f, 1.0f, "Breathing silences inside a phrase");

    ImGui::SeparatorText("Dynamics");
    sliderF("Softest", "##walkMinVel", w.minVel, 0.0f, 1.0f, "The softest velocity");
    sliderF("Loudest", "##walkMaxVel", w.maxVel, 0.0f, 1.0f, "The loudest velocity");
    sliderF("Expression", "##walkExpr", w.expression, 0.0f, 1.0f, "How much the velocity swells and fades between them");

    ImGui::SeparatorText("Motifs and ornaments");
    sliderF("Repeat", "##walkRepeat", w.repeatChance, 0.0f, 1.0f, "At the end of a phrase, the chance its last notes come back as a motif");
    sliderF("Motif shift", "##walkMotifMut", w.motifMutation, 0.0f, 1.0f, "Above half: each repetition of a motif moves a step on, the way the walk was going");
    if(ImGui::Checkbox("Trills##walkTrills", &roll.trills)) changed = true;
    tip("Some notes break into a trill with a note above");
    ImGui::BeginDisabled(!roll.trills);
    sliderF("Trill chance", "##walkTrill", w.trillChance, 0.0f, 1.0f, "The chance a note trills");
    combo("Trill with", "##walkTrillInt", w.trillInterval, {"1 step up", "2 steps up", "3 steps up", "4 steps up", "5 steps up"}, "The note it alternates with, in scale steps");
    combo("Trill speed", "##walkTrillSpd", w.trillSpeed, {"1/8", "1/16", "1/32"}, "How fast it alternates");
    ImGui::EndDisabled();

    ImGui::Separator();
    {
        const float button = ImGui::CalcTextSize("New take").x + ImGui::GetStyle().FramePadding.x * 2.0f + ImGui::GetStyle().ItemSpacing.x;
        row("Seed");
        ImGui::SetNextItemWidth(-button);
        if(ImGui::DragInt("##walkSeed", &roll.seed, 1.0f, 0, 99999, roll.seed == 0 ? "0 (walks again each repeat)" : "%d")) { roll.seed = std::clamp(roll.seed, 0, 99999); changed = true; }
        tip("Above 0: the same walk in every repeat and every render.\n0: no seed, each repeat walks again (the roll shows one take).");
        ImGui::SameLine();
        if(ImGui::Button("New take##walkTake")) {
            static std::mt19937_64 generator{std::random_device{}()};
            if(roll.seed == 0) st.take = generator() | 1ULL;
            else roll.seed = std::uniform_int_distribution<int>(1, 99999)(generator);
            changed = true;
        }
        tip("Another walk: a new seed, or with seed 0 another take for the notes shown");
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

}  // namespace ofxOceanodeTimelineWalk
