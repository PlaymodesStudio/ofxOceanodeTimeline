#include "ofxOceanodeTimelinePianoRollEditor.h"
#include <functional>
#include "ofxOceanodeTimelineLaneEditorUi.h"
#include "ofxOceanodeContainer.h"
#include "ofxOceanodeParameter.h"
#include "Nodes/ofxOceanodeGlobalPitch.h"
#include "Timeline/ofxOceanodeTimelineHarmony.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

using namespace ofxOceanodeTimelineLaneEditorUi;
using namespace ofxOceanodeTimelineEditorUi;
using namespace ofxOceanodeTimelineCurve;
using namespace ofxOceanodeTimelineClipTime;

namespace {
// Mutation groups A..D: shades of violet, mid, light, deep and pink-violet.
ImU32 mutationGroupColor(int group, int alpha = 255) {
    static const int colors[kMaxMutationGroups][3] = {{185, 120, 245}, {225, 185, 255}, {130, 75, 210}, {215, 105, 225}};
    const auto& c = colors[std::clamp(group, 0, kMaxMutationGroups - 1)];
    return IM_COL32(c[0], c[1], c[2], alpha);
}
const char* mutationGroupName(int group) {
    static const char* names[] = {"A", "B", "C", "D"};
    return names[std::clamp(group, 0, kMaxMutationGroups - 1)];
}
// The pitch range scaled by factor (more keys above 1), the pitch at
// `anchor` (fractional) staying where it is on screen.
void zoomPianoPitchRange(ofxOceanodeTimelineLane& lane, float factor, float anchor) {
    const int low = ofClamp(lane.pianoLowPitch, 0, 127);
    const int high = ofClamp(lane.pianoHighPitch, low, 127);
    const int span = high - low + 1;
    int newSpan = std::clamp(static_cast<int>(std::lround(span * factor)), 1, 128);
    if(newSpan == span) newSpan = std::clamp(span + (factor > 1.0f ? 1 : -1), 1, 128);   // (always a step)
    const float at = ofClamp((anchor - low) / static_cast<float>(span), 0.0f, 1.0f);
    const int newLow = std::clamp(static_cast<int>(std::lround(anchor - at * newSpan)), 0, 128 - newSpan);
    lane.pianoLowPitch = newLow;
    lane.pianoHighPitch = newLow + newSpan - 1;
}

// The pitch range moved by `semitones` (up: positive), the same size.
void scrollPianoPitchRange(ofxOceanodeTimelineLane& lane, int semitones) {
    const int low = ofClamp(lane.pianoLowPitch, 0, 127);
    const int span = ofClamp(lane.pianoHighPitch, low, 127) - low + 1;
    const int newLow = std::clamp(low + semitones, 0, 128 - span);
    lane.pianoLowPitch = newLow;
    lane.pianoHighPitch = newLow + span - 1;
}

bool inPianoScale(const ofxOceanodeTimelineLane& lane, int pitch) {
    return !lane.pianoScaleEnabled || ((lane.pianoScaleMask >> (((pitch % 12) + 12) % 12)) & 1);
}
// With scale snap on: the nearest scale key (the lower one on a tie).
int snapToPianoScale(const ofxOceanodeTimelineLane& lane, int pitch, int low, int high) {
    if(!lane.pianoScaleEnabled || !lane.pianoScaleSnap || (lane.pianoScaleMask & 0xFFF) == 0) return pitch;
    for(int distance = 0; distance <= 11; ++distance) {
        if(pitch - distance >= low && inPianoScale(lane, pitch - distance)) return pitch - distance;
        if(pitch + distance <= high && inPianoScale(lane, pitch + distance)) return pitch + distance;
    }
    return pitch;
}
// Scale presets, rooted on C (shared by the lane scale and the mutation keys).
const std::pair<const char*, int> kScalePresets[] = {
    {"Chromatic", 0xFFF}, {"Major", 0xAB5}, {"Minor", 0x5AD}, {"Harmonic minor", 0x9AD},
    {"Dorian", 0x6AD}, {"Major pentatonic", 0x295}, {"Minor pentatonic", 0x4A9}, {"Whole tone", 0x555}};
const char* scalePresetName(int mask) {
    for(const auto& preset : kScalePresets) if(preset.second == mask) return preset.first;
    return "Custom";
}
int rotateScale(int mask, int steps) {
    mask &= 0xFFF;
    return ((mask << steps) | (mask >> (12 - steps))) & 0xFFF;
}
// One coloured chip per group; returns true when clicked.
bool mutationGroupChip(int group, bool selected) {
    const ImU32 color = mutationGroupColor(group, selected ? 255 : 110);
    ImGui::PushStyleColor(ImGuiCol_Button, color);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, mutationGroupColor(group, selected ? 255 : 190));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, mutationGroupColor(group));
    ImGui::PushStyleColor(ImGuiCol_Text, selected ? IM_COL32(20, 20, 24, 255) : IM_COL32(235, 235, 240, 255));
    const bool clicked = ImGui::SmallButton((std::string(" ") + mutationGroupName(group) + " ##mutationGroup" + ofToString(group)).c_str());
    ImGui::PopStyleColor(4);
    return clicked;
}
}

void ofxOceanodeTimelinePianoRollEditor::drawTargets(ofxOceanodeTimelineLaneEditorContext& context) {
    auto& timeline = context.timeline;
    auto& sequence = context.sequence;
    const auto& track = context.track;
    auto* clip = &context.clip;
    auto* lane = &context.lane;

    auto drawPianoRole = [&](const char* label, std::string& roleId) {
        const auto* currentBinding = roleId.empty() ? nullptr : timeline.getBinding(sequence, track.id, roleId);
        const std::string preview = currentBinding == nullptr ? "None" : compactParameterName(currentBinding->parameterPath);
        propertyLabel(label);
        if(ImGui::BeginCombo((std::string("##") + label).c_str(), preview.c_str())) {
            if(ImGui::Selectable("None", currentBinding == nullptr)) {
                const std::string previousRoleId = roleId;
                roleId.clear();
                const bool stillUsed = lane->pianoPitchBindingId == previousRoleId ||
                    lane->pianoGateBindingId == previousRoleId ||
                    lane->pianoVelocityBindingId == previousRoleId;
                if(!previousRoleId.empty() && !stillUsed)
                    timeline.removeBindingFromLane(sequence, track.id, clip->id, lane->id, previousRoleId);
            }
            ImGui::InputText("Search parameters", targetSearch, sizeof(targetSearch));
            std::vector<std::string> paths = context.targetPaths;
            if(paths.empty()) for(const auto& binding : track.bindings) paths.push_back(binding.parameterPath);
            // (A macro's timeline: a branch per canvas it reaches.)
            if(ofxOceanodeTimelineTargetList(paths, context.targetPaths.empty() ? ofxOceanodeTimelineTargetGroups{} : context.targetGroups,
                                             targetSearch, currentBinding == nullptr ? std::string() : currentBinding->parameterPath,
                                             context.requestedTargetPath))
                context.requestedTargetRole = &roleId == &lane->pianoPitchBindingId ? ofxOceanodeTimelineTargetRole::Pitch
                    : &roleId == &lane->pianoGateBindingId ? ofxOceanodeTimelineTargetRole::Gate : ofxOceanodeTimelineTargetRole::Velocity;
            ImGui::EndCombo();
        }
    };
    const ofxOceanodeTimelineNoteGroup* laneGroup = nullptr;
    for(const auto& id : lane->bindingIds)
        if(laneGroup == nullptr) laneGroup = ofxOceanodeTimelineManager::findNoteGroupForBinding(track, id);
    if(laneGroup != nullptr) {
        // Grouped piano rolls follow their group's targets.
        const std::string buttonLabel = "Routing: " + laneGroup->name + "...";
        if(ImGui::Button(buttonLabel.c_str()))
            context.noteGroupToEdit = laneGroup->id;
        {
            const char* labels[] = {"Pitch", "Gate", "Velocity"};
            const std::string* roles[] = {&laneGroup->pitchBindingId, &laneGroup->gateBindingId, &laneGroup->velocityBindingId};
            for(int role = 0; role < 3; ++role) {
                const auto* target = timeline.getBinding(sequence, track.id, *roles[role]);
                ImGui::TextWrapped("%s -> %s", labels[role], target == nullptr ? "No target" : target->parameterPath.c_str());
            }
        }
        if(ImGui::IsItemHovered()) {
            std::string tip;
            const char* roleNames[3] = {"Pitch", "Gate", "Velocity"};
            const std::string* roles[3] = {&laneGroup->pitchBindingId, &laneGroup->gateBindingId, &laneGroup->velocityBindingId};
            for(int role = 0; role < 3; ++role) {
                const auto* member = roles[role]->empty() ? nullptr : timeline.getBinding(sequence, track.id, *roles[role]);
                tip += std::string(role > 0 ? "\n" : "") + roleNames[role] + ": " +
                    (member == nullptr ? std::string("none") : member->parameterPath);
            }
            ImGui::SetTooltip("%s", tip.c_str());
        }
    } else {
        drawPianoRole("Pitch", lane->pianoPitchBindingId);
        drawPianoRole("Gate", lane->pianoGateBindingId);
        drawPianoRole("Velocity", lane->pianoVelocityBindingId);
    }
    ImGui::Separator();
    ImGui::TextUnformatted("Note handles");
    for(const auto& id:lane->expressionIds){
        const auto* b=timeline.getBinding(sequence,track.id,id);
        if(!b)continue;
        ImGui::PushID(id.c_str());
        bool remove=ImGui::SmallButton("x");
        ImGui::SameLine();
        ImGui::TextUnformatted(compactParameterName(b->parameterPath).c_str());
        if(ImGui::IsItemHovered())ImGui::SetTooltip("%s",b->parameterPath.c_str());
        ImGui::PopID();
        if(remove){
            std::string key=id;
            timeline.removeBindingFromLane(sequence,track.id,clip->id,lane->id,key);
            pianoValueExpression.clear();break;
        }
    }
    if(ImGui::BeginCombo("##expression","Add note handle...")){
        ImGui::InputText("Search parameters",targetSearch,sizeof(targetSearch));
        auto paths=context.targetPaths;
        if(paths.empty())for(const auto& b:track.bindings)paths.push_back(b.parameterPath);
        if(ofxOceanodeTimelineTargetList(paths,context.targetPaths.empty()?ofxOceanodeTimelineTargetGroups{}:context.targetGroups,
                                        targetSearch,std::string(),context.requestedTargetPath))
            context.requestedTargetRole=ofxOceanodeTimelineTargetRole::Expression;
        ImGui::EndCombo();
    }
}

void ofxOceanodeTimelinePianoRollEditor::drawProperties(ofxOceanodeTimelineLaneEditorContext& context) {
    auto* lane = &context.lane;
    {
        // First, so it stays in reach at any lane height.
        bool showStrips = pianoStripsHiddenLanes.count(lane->id) == 0;
        if(ImGui::Checkbox("Note strips##pianoStrips", &showStrips)) {
            if(showStrips) pianoStripsHiddenLanes.erase(lane->id);
            else pianoStripsHiddenLanes.insert(lane->id);
        }
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("Show the strips under the roll: the note handles, VEL, PROB and MUT.\n"
                              "Off: the roll takes the whole lane. The notes keep their values.");
    }
    drawDivision(*lane);
    // (The keys in view: the roll's scrollbar, the wheel over its keys,
    // Cmd/Ctrl + wheel to zoom, and its - / + buttons.)
    ImGui::TextDisabled("Right-click a note: slide (G)");
    if(ImGui::IsItemHovered())
        ImGui::SetTooltip("A slide note plays no note of its own: over its length, the notes sounding when it starts\n"
                          "glide to its pitch and to its note handle values, and stay there. Drawn as a ramp.\n"
                          "Right-click a note (or a selection) and tick Slide, or press G over the roll, to turn notes\n"
                          "into slides, or back. Delete removes the selected notes.");
    propertyLabel("Vel");
    ImGui::SliderFloat("##Vel", &lane->pianoDefaultVelocity, 0.0f, 1.0f, "%.2f");
    ImGui::Checkbox("Live edit sound", &lane->pianoLiveEditSound);
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Hear a note while drawing, grabbing, moving or resizing it.");
    ImGui::Checkbox("Snap", &lane->pianoSnapToGrid);
    ImGui::SameLine(); ImGui::Checkbox("Mono", &lane->pianoMonophonic);
    // Scale overlay: shades the keys outside the scale; snap keeps drawn and
    // moved notes on scale keys.
    ImGui::Checkbox("Scale##pianoScale", &lane->pianoScaleEnabled);
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Shade the keys outside the scale");
    ImGui::SameLine();
    ImGui::BeginDisabled(!lane->pianoScaleEnabled);
    ImGui::Checkbox("Snap to scale##pianoScaleSnap", &lane->pianoScaleSnap);
    propertyLabel("Keys", 2.0f * smallButtonReserve("<"));
    if(ImGui::BeginCombo("##pianoScaleMask", scalePresetName(lane->pianoScaleMask))) {
        for(const auto& preset : kScalePresets)
            if(ImGui::Selectable(preset.first, preset.second == lane->pianoScaleMask)) lane->pianoScaleMask = preset.second;
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if(ImGui::SmallButton("<##pianoScaleDown")) lane->pianoScaleMask = rotateScale(lane->pianoScaleMask, 11);
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Transpose down a semitone");
    ImGui::SameLine();
    if(ImGui::SmallButton(">##pianoScaleUp")) lane->pianoScaleMask = rotateScale(lane->pianoScaleMask, 1);
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Transpose up a semitone");
    pitchClassKeyboard("##pianoScaleKeys", lane->pianoScaleMask, IM_COL32(120, 175, 235, 255), 28.0f);
    ImGui::EndDisabled();
    // The timeline's harmony track over the roll.
    propertyLabel("Harmony");
    static const char* harmonyModes[4] = {"Off", "Show", "Snap", "Follow"};
    ImGui::SetNextItemWidth(90.0f);
    if(ImGui::BeginCombo("##pianoHarmony", harmonyModes[std::clamp(lane->pianoHarmony, 0, 3)])) {
        for(int m = 0; m < 4; ++m)
            if(ImGui::Selectable(harmonyModes[m], lane->pianoHarmony == m)) {
                // Into Follow: placed as they sound now, not from places kept
                // from an earlier Follow (the chords may have changed since).
                if(m == 3 && lane->pianoHarmony != 3) for(auto& note : lane->pianoNotes) note.harmonyRelative = false;
                lane->pianoHarmony = m;
            }
        ImGui::EndCombo();
    }
    if(lane->pianoHarmony == 3) {
        ImGui::SameLine();
        static const char* followAs[4] = {"Chord", "Scale", "Bass", "Stack"};
        ImGui::SetNextItemWidth(70.0f);
        if(ImGui::BeginCombo("##pianoFollowAs", followAs[std::clamp(lane->pianoFollowAs, 0, 3)])) {
            for(int m = 0; m < 4; ++m)
                if(ImGui::Selectable(followAs[m], lane->pianoFollowAs == m)) {
                    lane->pianoFollowAs = m;
                    for(auto& note : lane->pianoNotes) note.harmonyRelative = false;   // placed again, as they sound now
                }
            ImGui::EndCombo();
        }
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("What its notes count in: the chord's tones, the chord's scale, semitones above the root (bass lines),\n"
                              "or a stack of its own on the chord's root (a colour: 5 notes 2 scale steps apart is its ninth chord).");
        if(lane->pianoFollowAs == 3) {
            // The lane's own stack: how many notes, how many scale steps apart.
            int size = lane->pianoFollowStackSize, step = lane->pianoFollowStackStep;
            ImGui::SameLine();
            ImGui::SetNextItemWidth(60.0f);
            const bool sized = ImGui::DragInt("##pianoFollowStackSize", &size, 0.1f, 2, 7, "%d notes", ImGuiSliderFlags_AlwaysClamp);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(60.0f);
            const bool stepped = ImGui::DragInt("##pianoFollowStackStep", &step, 0.1f, 1, 6, "by %d", ImGuiSliderFlags_AlwaysClamp);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Scale steps between its notes: 2 thirds, 3 fourths");
            if((sized || stepped) && (size != lane->pianoFollowStackSize || step != lane->pianoFollowStackStep)) {
                lane->pianoFollowStackSize = size;
                lane->pianoFollowStackStep = step;
                for(auto& note : lane->pianoNotes) note.harmonyRelative = false;   // placed again, as they sound now
            }
        }
    }
    if(ImGui::IsItemHovered())
        ImGui::SetTooltip("The timeline's Harmony track (+ Track > Harmony) over the roll.\nShow: chord names, and the rows shaded per chord (its tones bright, its scale mid).\n"
                          "Snap: as Show, and drawn or moved notes land on the scale sounding there (Shift: on a chord tone).\n"
                          "Follow: as Snap, and the notes keep their place in the harmony: change a chord and they move with it.\n"
                          "Hold C and click: the chord sounding there, as a stack of notes.");
    propertyLabel("Seed", smallButtonReserve("New##pianoSeed"));
    ImGui::DragInt("##Seed", &lane->probabilitySeed, 1.0f, 0, 99999);
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Which notes a probability below 100%% lets through.\nChange it for another pattern.");
    ImGui::SameLine();
    if(ImGui::SmallButton("New##pianoSeed")) lane->probabilitySeed = static_cast<int>(ofRandom(1.0f, 100000.0f));
    // The chance curve, drawn over the PROB strip.
    bool editChance = pianoChanceCurveEditLanes.count(lane->id) > 0;
    if(ImGui::Checkbox("Edit chance curve", &editChance)) {
        if(editChance) pianoChanceCurveEditLanes.insert(lane->id);
        else pianoChanceCurveEditLanes.erase(lane->id);
    }
    if(ImGui::IsItemHovered())
        ImGui::SetTooltip("A curve over the PROB strip: each note's probability is multiplied by the curve's\n"
                          "value where the note starts, so a passage can thin out or fill in over time.\n"
                          "On: the PROB strip edits the curve (click to add a point, drag to move it,\n"
                          "right-click a point to remove it). Off: it edits the notes' own probability.");
    if(ofxOceanodeTimelineHasPianoChanceCurve(*lane)) {
        ImGui::SameLine();
        if(ImGui::SmallButton("Clear##pianoChanceCurve")) lane->pianoChanceCurve.clear();
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Remove the chance curve: every note keeps its own probability.");
    }
    // Gate delay: the gate opens after the note's pitch and handles are set.
    propertyLabel("Gate delay");
    ImGui::SliderFloat("##pianoGateDelay", &lane->pianoGateDelayMs, 0.0f, 100.0f, lane->pianoGateDelayMs <= 0.0f ? "off" : "%.0f ms", ImGuiSliderFlags_AlwaysClamp);
    if(ImGui::IsItemHovered())
        ImGui::SetTooltip("Each note's pitch and note handles are set when it starts; its gate opens this much later.\n"
                          "For an instrument whose pitch glides to a new value (a drum that would slide into every hit):\n"
                          "a little more than its glide and the pitch has settled when the note strikes.");
    // Level shape: every note's level over its length (ofxOceanodeTimelineLane::pianoShapeKind).
    {
        static const char* const kinds[] = {"None", "Swell", "Oscillator"};
        propertyLabel("Level shape");
        lane->pianoShapeKind = std::clamp(lane->pianoShapeKind, 0, 2);
        if(ImGui::BeginCombo("##pianoShapeKind", kinds[lane->pianoShapeKind])) {
            for(int kind = 0; kind < 3; ++kind) if(ImGui::Selectable(kinds[kind], kind == lane->pianoShapeKind)) lane->pianoShapeKind = kind;
            ImGui::EndCombo();
        }
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("How each note's level moves over the note (heard where the gate carries the level).\n"
                              "The notes stay plain notes: the shape is applied as they play.\n"
                              "Swell: up over Attack, then down to End. Oscillator: one cycle of the Oscillator node over the note.");
        if(lane->pianoShapeKind != 0) {
            auto slider = [&](const char* label, const char* id, float& value, float lo, float hi, const char* help) {
                propertyLabel(label);
                ImGui::SliderFloat(id, &value, lo, hi, "%.2f", ImGuiSliderFlags_AlwaysClamp);
                if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s", help);
            };
            slider("Shape chance", "##pianoShapeChance", lane->pianoShapeChance, 0.0f, 1.0f, "The chance a note is shaped (else it stays at Low). Notes starting together share it.\nThe track's Level Chance knob scales it.");
            slider("Low", "##pianoShapeLow", lane->pianoShapeLow, 0.0f, 1.0f, "The level the shape starts from, as a part of the note's velocity");
            if(lane->pianoShapeKind == 1) {
                propertyLabel("Attack");
                ImGui::DragFloatRange2("##pianoShapeAttack", &lane->pianoShapeAttackMin, &lane->pianoShapeAttackMax, 0.005f, 0.0f, 1.0f, "%.2f", "%.2f", ImGuiSliderFlags_AlwaysClamp);
                if(ImGui::IsItemHovered()) ImGui::SetTooltip("Where in the note the top comes, drawn per note in this range (0: at once)");
                slider("End", "##pianoShapeEnd", lane->pianoShapeEnd, 0.0f, 1.0f, "Where the shape is by the note's end (0: back at Low)");
                slider("Fall", "##pianoShapeFall", lane->pianoShapeFall, 0.05f, 8.0f, "The way down: 1 a straight line; above 1 it drops fast and tails off; below 1 it holds, then drops");
            } else {
                slider("Roundness", "##pianoShapeRound", lane->pianoShapeRoundness, 0.0f, 1.0f, "0 a triangle, 0.5 a sine, 1 a square");
                slider("Skew", "##pianoShapeSkew", lane->pianoShapeSkew, -1.0f, 1.0f, "Where the top comes: left it comes late (a long rise), right early (a long fall)");
                slider("Pulse width", "##pianoShapePw", lane->pianoShapePulseWidth, 0.0f, 1.0f, "How much of the note the cycle takes");
                slider("Pow", "##pianoShapePow", lane->pianoShapePow, -1.0f, 1.0f, "Right: fuller (it reaches the top sooner and stays); left: thinner");
                slider("BiPow", "##pianoShapeBiPow", lane->pianoShapeBiPow, -1.0f, 1.0f, "Pushes the level towards its ends (right) or its middle (left)");
            }
        }
    }
    // Relation: another track's level, where each note starts, scales the
    // note's chance (ofxOceanodeTimelineLane::relationTrackId).
    {
        const ofxOceanodeTimelineTrack* related = nullptr;
        for(const auto& candidate : context.sequence.tracks) if(candidate.id == lane->relationTrackId) related = &candidate;
        propertyLabel("Relation");
        if(ImGui::BeginCombo("##pianoRelationTrack", lane->relationTrackId.empty() ? "None" : related != nullptr ? related->name.c_str() : "(track gone)")) {
            if(ImGui::Selectable("None", lane->relationTrackId.empty())) lane->relationTrackId.clear();
            for(const auto& candidate : context.sequence.tracks) {
                if(candidate.id == context.track.id) continue;
                // (Tracks with a Piano Roll: their notes are what it reads.)
                const bool piano = std::any_of(candidate.clips.begin(), candidate.clips.end(), [](const auto& clip) {
                    return std::any_of(clip.lanes.begin(), clip.lanes.end(), [](const auto& l) { return l.type == ofxOceanodeTimelineLaneType::PianoRoll; });
                });
                if(!piano) continue;
                if(ImGui::Selectable((candidate.name + "##" + candidate.id).c_str(), candidate.id == lane->relationTrackId)) lane->relationTrackId = candidate.id;
            }
            ImGui::EndCombo();
        }
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("Another track whose notes decide how often these play: each note's probability is\n"
                              "scaled by how loud that track's Piano Roll sounds where the note starts\n"
                              "(its velocity, slides included, as it plays in that pass).\n"
                              "Avoid: plays less the louder the other is. Follow: plays less the quieter it is.");
        if(!lane->relationTrackId.empty()) {
            propertyLabel("Mode");
            if(ImGui::BeginCombo("##pianoRelationMode", lane->relationMode == 1 ? "Follow" : "Avoid")) {
                if(ImGui::Selectable("Avoid", lane->relationMode != 1)) lane->relationMode = 0;
                if(ImGui::Selectable("Follow", lane->relationMode == 1)) lane->relationMode = 1;
                ImGui::EndCombo();
            }
            propertyLabel("Amount");
            ImGui::SliderFloat("##pianoRelationAmount", &lane->relationAmount, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("How much of a note's chance the other track can take (1: all of it, 0: none)");
            propertyLabel("Level");
            ImGui::DragFloatRange2("##pianoRelationLevel", &lane->relationLow, &lane->relationHigh, 0.005f, 0.0f, 1.0f, "%.2f", "%.2f", ImGuiSliderFlags_AlwaysClamp);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("The other track's level that counts as silence (left) and as full (right)");
        }
    }
    // A tool's curves (the arpeggiator's, made from its controls) are edited
    // on the same strip: which one, here.
    if(!lane->pianoToolCurves.empty()) {
        auto chosen = pianoEditedCurveKeys.find(lane->id);
        const auto* current = chosen == pianoEditedCurveKeys.end() ? nullptr : ofxOceanodeTimelinePianoToolCurve(*lane, chosen->second);
        propertyLabel("Curve");
        if(ImGui::BeginCombo("##pianoEditedCurve", current != nullptr ? current->name.c_str() : "Chance")) {
            if(ImGui::Selectable("Chance", current == nullptr)) pianoEditedCurveKeys.erase(lane->id);
            for(const auto& curve : lane->pianoToolCurves)
                if(ImGui::Selectable((curve.name + "##" + curve.id).c_str(), &curve == current)) {
                    pianoEditedCurveKeys[lane->id] = ofxOceanodeTimelinePianoToolCurveKey(curve);
                    pianoChanceCurveEditLanes.insert(lane->id);
                }
            ImGui::EndCombo();
        }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Which curve the PROB strip edits while \"Edit chance curve\" is on:\n"
                                                     "the chance curve, or one a tool automates (the Arp tab's).");
    }
    // MIDI files: asked of the shell, which opens the file dialog.
    ImGui::Separator();
    if(ImGui::Button("Import MIDI...##pianoMidi"))
        context.midiFileRequest = ofxOceanodeTimelineLaneEditorContext::MidiFile::Import;
    if(ImGui::IsItemHovered())
        ImGui::SetTooltip("Replace this lane's notes with a MIDI file's (.mid): the notes of all its tracks\n"
                          "and channels, where the file has them (a beat is a quarter note).\n"
                          "A file longer than the clip's content makes the clip longer.");
    ImGui::SameLine();
    ImGui::BeginDisabled(lane->pianoNotes.empty());
    if(ImGui::Button("Export MIDI...##pianoMidi"))
        context.midiFileRequest = ofxOceanodeTimelineLaneEditorContext::MidiFile::Export;
    if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Save this lane's notes as a MIDI file (.mid): one pass of the clip's content,\n"
                          "as written. Probability, mutation and random deviation are not in the file.");
    ImGui::EndDisabled();
}

// The generators of random notes (Random notes, Walk) live in the lane's
// Random tab, above the random deviation: everything random in one place.
// Every other tool has a tab of its own.
static bool pianoToolInRandomTab(const ofxOceanodeTimelinePianoTool& tool) { return tool.inRandomTab; }

// A tab per tool, named by the tool ("Arp", "Euclid"): it draws right in
// it, on the lane the tab shows (its state is the lane's:
// ofxOceanodeTimelineLane::pianoToolState).
void ofxOceanodeTimelinePianoRollEditor::drawExtraTabs(ofxOceanodeTimelineLaneEditorContext& context) {
    for(const auto& tool : ofxOceanodeTimelinePianoTools()) {
        if(!tool.draw || pianoToolInRandomTab(tool)) continue;
        // (The label shown is the tab's short name; the id is the tool's.)
        const std::string label = (tool.tab.empty() ? tool.name : tool.tab) + "###pianoTool" + tool.name;
        const bool open = ImGui::BeginTabItem(label.c_str());
        if(ImGui::IsItemHovered() && !tool.description.empty()) ImGui::SetTooltip("%s: %s", tool.name.c_str(), tool.description.c_str());
        if(!open) continue;
        ImGui::PushID(tool.name.c_str());
        drawPianoTool(context, tool);
        ImGui::PopID();
        ImGui::EndTabItem();
    }
}

void ofxOceanodeTimelinePianoRollEditor::drawPianoTool(ofxOceanodeTimelineLaneEditorContext& context, const ofxOceanodeTimelinePianoTool& tool) {
    auto& lane = context.lane;
    // (Only the lane in focus has a selection: see drawCanvas.)
    std::set<int> none;
    const bool selecting = pianoSelectionLaneId == lane.id;
    auto& selection = selecting ? pianoSelectedNoteIndices : none;
    for(auto it = selection.begin(); it != selection.end();)
        it = *it < 0 || *it >= static_cast<int>(lane.pianoNotes.size()) ? selection.erase(it) : std::next(it);
    const auto before = lane.pianoNotes.size();
    ofxOceanodeTimelinePianoToolContext toolContext{lane, selection, sourceDuration(context.clip)};
    ofxOceanodeTimelineHarmony heardScratch;   // (the harmony as it sounds)
    toolContext.harmony = &ofxOceanodeTimelineHarmonyTheory::sounding(context.sequence.harmony, heardScratch);
    toolContext.toTimeline = [clip = &context.clip](double beat) { return ofxOceanodeTimelineClipTime::sourceToTimelineBeat(*clip, beat, 0); };
    toolContext.handleName = [&context](const std::string& id) {
        const auto* binding = context.timeline.getBinding(context.sequence, context.track.id, id);
        return binding == nullptr ? std::string() : compactParameterName(binding->parameterPath);
    };
    tool.draw(toolContext);
    // A curve it asked to show: the PROB strip edits it.
    if(!toolContext.showCurve.empty() && ofxOceanodeTimelinePianoToolCurve(lane, toolContext.showCurve) != nullptr) {
        pianoEditedCurveKeys[lane.id] = toolContext.showCurve;
        pianoChanceCurveEditLanes.insert(lane.id);
    }
    // Notes came or went: nothing may keep indices from before.
    if(lane.pianoNotes.size() != before) {
        selection.clear();
        pianoDragSnapshot.clear();
        pianoValueSnapshot.clear();
        pianoDragMode = PianoDragMode::None;
        pianoDragNoteIndex = -1;
        pianoNumericNoteIndex = -1;
    }
}

// (The tools used to open in windows of their own: they are in their tab now.)
void ofxOceanodeTimelinePianoRollEditor::drawToolWindows(ofxOceanodeTimelineLaneEditorContext&) {}

// The Random tab: the generator that draws the roll's notes, then the
// deviation that moves whatever notes the roll has (written or drawn).
void ofxOceanodeTimelinePianoRollEditor::drawRandomDeviation(ofxOceanodeTimelineLaneEditorContext& context) {
    auto* lane = &context.lane;
    bool generators = false;
    for(const auto& tool : ofxOceanodeTimelinePianoTools()) {
        if(!tool.draw || !pianoToolInRandomTab(tool)) continue;
        generators = true;
        ImGui::PushID(tool.name.c_str());
        const bool open = ImGui::CollapsingHeader(("Generate: " + tool.name).c_str(), ImGuiTreeNodeFlags_DefaultOpen);
        if(ImGui::IsItemHovered() && !tool.description.empty()) ImGui::SetTooltip("%s", tool.description.c_str());
        if(open) drawPianoTool(context, tool);
        ImGui::PopID();
    }
    if(generators) {
        const bool open = ImGui::CollapsingHeader("Vary the notes", ImGuiTreeNodeFlags_DefaultOpen);
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("Random deviation: each note of the roll, written by hand or generated above,\nmay play somewhere else in every repeat.");
        if(!open) return;
    }
    static const char* const signs[] = {"+/-", "+", "-"};
    using Names = const char* const[3];
    static Names pitchNames = {"+/-  Up or down", "+  Up only", "-  Down only"};
    static Names offsetNames = {"+/-  Earlier or later", "+  Later only", "-  Earlier only"};
    static Names lengthNames = {"+/-  Longer or shorter", "+  Longer only", "-  Shorter only"};
    static Names velocityNames = {"+/-  Louder or softer", "+  Louder only", "-  Softer only"};
    // Right-click on the widget just drawn: its own menu, so the lane's menu
    // (the rest of the pad) stays where it was.
    auto directionMenu = [&](const char* id, int& direction, Names& names) {
        if(ImGui::BeginPopupContextItem(id)) {
            for(int choice = 0; choice < 3; ++choice)
                if(ImGui::MenuItem(names[choice], nullptr, direction == choice)) direction = choice;
            ImGui::EndPopup();
        }
    };
    auto deviation = [&](const char* title, const char* id, float& amount, int& range, int& direction,
                         int maxRange, const char* unit, const char* tooltip,
                         Names& names, const char* rangeTooltip) {
        ImGui::SeparatorText(title);
        const std::string sign = signs[std::clamp(direction, 0, 2)];
        propertyLabel("Deviation");
        float percent = amount * 100.0f;
        const std::string amountFormat = sign + " %.0f%%";
        if(ImGui::SliderFloat((std::string("##") + id).c_str(), &percent, 0.0f, 100.0f,
                              percent <= 0.0f ? "Off" : amountFormat.c_str()))
            amount = ofClamp(std::round(percent) / 100.0f, 0.0f, 1.0f);
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s\nRight-click: direction", tooltip);
        directionMenu((std::string("##") + id + "Direction").c_str(), direction, names);
        // Never disabled: a disabled widget isn't hovered, so its right-click
        // would open the lane's menu instead.
        propertyLabel("Range");
        const std::string rangeFormat = sign + " %d " + unit;
        if(ImGui::SliderInt((std::string("##") + id + "Range").c_str(), &range, 1, maxRange, rangeFormat.c_str()))
            range = std::clamp(range, 1, maxRange);
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("%s\nRight-click: direction", rangeTooltip);
        directionMenu((std::string("##") + id + "RangeDirection").c_str(), direction, names);
    };
    deviation("Octave", "randomOctave", lane->randomOctave, lane->randomOctaveRange, lane->randomOctaveDirection,
              4, "oct", "The chance each note plays whole octaves away", pitchNames, "Up to how far a note moves");
    deviation("Pitch", "randomPitch", lane->randomPitch, lane->randomPitchRange, lane->randomPitchDirection,
              24, "st", "The chance each note plays semitones away\n(onto scale keys when the lane snaps to its scale)",
              pitchNames, "Up to how far a note moves");
    {
        // The register moved notes keep to (MIDI notes, C4 = 60).
        auto noteName = [](int pitch) {
            static const char* const names[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
            return std::string(names[pitch % 12]) + std::to_string(pitch / 12 - 1);
        };
        ImGui::Checkbox("Keep in range##randomInRange", &lane->randomInRange);
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("Octave and pitch moves, pitch mutations and notes following the harmony\n"
                              "stay between Low and High (MIDI notes: the instrument's register).");
        ImGui::BeginDisabled(!lane->randomInRange);
        const float field = ImGui::GetFontSize() * 4.0f;
        ImGui::SetNextItemWidth(field);
        if(ImGui::DragInt("##randomRangeLow", &lane->randomRangeLow, 0.2f, 0, 127, ("Low " + noteName(std::clamp(lane->randomRangeLow, 0, 127)) + " (%d)").c_str()))
            lane->randomRangeLow = std::clamp(lane->randomRangeLow, 0, 127);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(field);
        if(ImGui::DragInt("##randomRangeHigh", &lane->randomRangeHigh, 0.2f, 0, 127, ("High " + noteName(std::clamp(lane->randomRangeHigh, 0, 127)) + " (%d)").c_str()))
            lane->randomRangeHigh = std::clamp(lane->randomRangeHigh, 0, 127);
        ImGui::EndDisabled();
    }
    deviation("Position", "randomOffset", lane->randomOffset, lane->randomOffsetRange, lane->randomOffsetDirection,
              400, "%% step", "The chance each note starts earlier or later", offsetNames,
              "Up to how far a note's start moves, in percent of a grid step");
    deviation("Duration", "randomLength", lane->randomLength, lane->randomLengthRange, lane->randomLengthDirection,
              400, "%% step", "The chance each note plays longer or shorter", lengthNames,
              "Up to how much longer or shorter a note plays, in percent of a grid step");
    deviation("Velocity", "randomVelocity", lane->randomVelocity, lane->randomVelocityRange, lane->randomVelocityDirection,
              100, "%%", "The chance each note plays louder or softer", velocityNames,
              "Up to how much a note's velocity changes, in percent of the full range");
    ImGui::TextDisabled("Rolled again every repeat and every start.");
}

void ofxOceanodeTimelinePianoRollEditor::drawMutation(ofxOceanodeTimelineLaneEditorContext& context) {
    using Rules = ofxOceanodeTimelineMutationRules;
    auto* lane = &context.lane;
    if(mutationEditLaneId != lane->id) { mutationEditLaneId = lane->id; mutationEditGroup = 0; }
    mutationEditGroup = std::clamp(mutationEditGroup, 0, static_cast<int>(lane->mutationGroups.size()));
    mutationTabFrame = ImGui::GetFrameCount();

    // Group chips: click to edit a group, right-click B..D to delete it.
    auto notesIn = [&](int group, bool mutatingOnly) {
        return static_cast<int>(std::count_if(lane->pianoNotes.begin(), lane->pianoNotes.end(), [&](const auto& note) {
            return note.mutationGroup == group && (!mutatingOnly || note.mutation > 0.0f);
        }));
    };
    for(int group = 0; group <= static_cast<int>(lane->mutationGroups.size()); ++group) {
        if(group > 0) ImGui::SameLine(0.0f, 3.0f);
        if(mutationGroupChip(group, group == mutationEditGroup)) mutationEditGroup = group;
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("%s: %d note%s%s", mutationGroupName(group), notesIn(group, false),
                              notesIn(group, false) == 1 ? "" : "s", group > 0 ? "\nRight-click: delete" : "");
        if(group > 0 && ImGui::BeginPopupContextItem()) {
            if(ImGui::MenuItem((std::string("Delete group ") + mutationGroupName(group)).c_str())) {
                ofxOceanodeTimelineRemoveMutationGroup(*lane, group);
                if(mutationEditGroup >= group) mutationEditGroup = std::max(0, mutationEditGroup - 1);
            }
            ImGui::EndPopup();
        }
    }
    if(static_cast<int>(lane->mutationGroups.size()) + 1 < kMaxMutationGroups) {
        ImGui::SameLine(0.0f, 3.0f);
        if(ImGui::SmallButton("+##addMutationGroup")) {
            lane->mutationGroups.push_back({lane->mutation, 0});
            mutationEditGroup = static_cast<int>(lane->mutationGroups.size());
        }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("New group");
    }
    ImGui::Checkbox("Mono##mutationMono", &lane->mutationMonophonic);
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Monophonic: shifted or lengthened notes never overlap others");
    ImGui::SameLine();
    ImGui::Checkbox("No rep##mutationAvoidRepeats", &lane->mutationAvoidRepeats);
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Avoid repeats: two notes in a row written on different pitches never land on the same one\n"
                                                 "(after mutation or following the harmony); repeats written as repeats stay");
    {
        // Same row as Mono, Strength then Drift; the sliders' own text names them.
        ImGui::SameLine();
        const float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
        // Strength: scales every note's mutation chance; 0 = mutation off.
        ImGui::SetNextItemWidth(half);
        float strength = lane->mutationStrength * 100.0f;
        if(ImGui::SliderFloat("##mutationStrength", &strength, 0.0f, 100.0f, strength <= 0.0f ? "Strength off" : "Strength %.0f%%"))
            lane->mutationStrength = ofClamp(std::round(strength) / 100.0f, 0.0f, 1.0f);
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("Every note's mutation chance x this. 100%%: as set on the notes; 0%%: no note mutates.\nCtrl+click to type, right double-click: 100%%.");
        if(ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Right)) lane->mutationStrength = 1.0f;
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-FLT_MIN);
        float percent = lane->mutationDrift * 100.0f;
        if(ImGui::SliderFloat("##mutationDrift", &percent, 0.0f, 100.0f, percent <= 0.0f ? "Drift off" : "Drift %.0f%%"))
            lane->mutationDrift = ofClamp(std::round(percent) / 100.0f, 0.0f, 1.0f);
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("How much each repeat builds on the previous one. Resets on stop.");
    }

    const int group = mutationEditGroup;
    auto* entry = group == 0 ? nullptr : &lane->mutationGroups[group - 1];
    const Rules rules = ofxOceanodeTimelineMutationRulesFor(*lane, group);

    // B..D show A's value (dimmed) until changed; a changed value can be
    // set back to A's from its right-click menu.
    auto following = [&](int field) { return entry != nullptr && !(entry->overrides & field); };
    auto beginField = [&](int field) {
        if(following(field)) ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * 0.5f);
    };
    auto endField = [&](int field, bool wasFollowing) {
        if(wasFollowing) {
            ImGui::PopStyleVar();
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Same as A");
        } else if(entry != nullptr && ImGui::BeginPopupContextItem()) {
            if(ImGui::MenuItem("Same as A")) entry->overrides &= ~field;
            ImGui::EndPopup();
        }
    };
    auto commit = [&](int field, auto member, auto value) {
        if(entry == nullptr) lane->mutation.*member = value;
        else { entry->rules.*member = value; entry->overrides |= field; }
    };

    auto strength = [&](const char* title, const char* id, int field, float Rules::* member) {
        ImGui::SeparatorText(title);
        propertyLabel("Strength");
        const bool wasFollowing = following(field);
        beginField(field);
        float percent = rules.*member * 100.0f;
        if(ImGui::SliderFloat(id, &percent, 0.0f, 100.0f, percent <= 0.0f ? "Off" : "%.0f%%"))
            commit(field, member, ofClamp(std::round(percent) / 100.0f, 0.0f, 1.0f));
        endField(field, wasFollowing);
        ImGui::BeginDisabled(rules.*member <= 0.0f);
    };

    // A range whose direction is picked from its right-click menu (pitch,
    // offset, velocity). Call right after drawing its widget.
    auto directionMenu = [&](const char* id, int fields, int Rules::* direction, const char* const names[3]) {
        if(ImGui::IsItemHovered()) ImGui::SetTooltip(following(fields) ? "Same as A\nRight-click: direction" : "Right-click: direction");
        if(ImGui::BeginPopupContextItem(id)) {
            for(int choice = 0; choice < 3; ++choice)
                if(ImGui::MenuItem(names[choice], nullptr, rules.*direction == choice))
                    commit(fields & (Rules::PitchDirection | Rules::OffsetDirection | Rules::LengthDirection | Rules::VelocityDirection), direction, choice);
            if(entry != nullptr && (entry->overrides & fields)) {
                ImGui::Separator();
                if(ImGui::MenuItem("Same as A")) entry->overrides &= ~fields;
            }
            ImGui::EndPopup();
        }
    };
    static const char* const signs[] = {"+/-", "+", "-"};

    strength("Pitch", "##mutationPitchStrength", Rules::PitchStrength, &Rules::pitchStrength);
    {
        static const char* const names[] = {"+/-  Up or down", "+  Up only", "-  Down only"};
        constexpr int fields = Rules::PitchRange | Rules::PitchDirection;
        propertyLabel("Range");
        const bool wasFollowing = following(fields);
        beginField(fields);
        int value = rules.pitchRange;
        static const char* const units[] = {" %d st", " %d steps", " %d tones"};
        const std::string format = std::string(signs[std::clamp(rules.pitchDirection, 0, 2)]) + units[std::clamp(rules.pitchUnit, 0, 2)];
        if(ImGui::DragInt("##mutationPitchRange", &value, 0.2f, 1, 48, format.c_str()))
            commit(Rules::PitchRange, &Rules::pitchRange, std::clamp(value, 1, 48));
        if(wasFollowing) ImGui::PopStyleVar();
        directionMenu("##mutationPitchDirection", fields, &Rules::pitchDirection, names);
    }
    {
        // What the range counts: semitones onto the keys below, or steps of
        // the harmony at each note (its scale, or its chord tones).
        static const char* const unitNames[] = {"Semitones (keys)", "Harmony scale", "Harmony chord"};
        const bool wasFollowing = following(Rules::PitchUnit);
        propertyLabel("Steps on");
        beginField(Rules::PitchUnit);
        if(ImGui::BeginCombo("##mutationPitchUnit", unitNames[std::clamp(rules.pitchUnit, 0, 2)])) {
            for(int u = 0; u < 3; ++u)
                if(ImGui::Selectable(unitNames[u], rules.pitchUnit == u)) commit(Rules::PitchUnit, &Rules::pitchUnit, u);
            ImGui::EndCombo();
        }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Semitones: up to Range semitones onto the Keys below.\n"
                                                     "Harmony scale / chord: up to Range steps of the scale or chord\n"
                                                     "sounding at each note (the Harmony track), as Follow places notes.");
        endField(Rules::PitchUnit, wasFollowing);
    }
    ImGui::BeginDisabled(rules.pitchUnit > 0);
    {
        // Scale presets are rooted on C; the arrows transpose the selection.
        const char* current = scalePresetName(rules.scaleMask);
        const bool wasFollowing = following(Rules::ScaleMask);
        propertyLabel("Keys", 2.0f * smallButtonReserve("<"));
        beginField(Rules::ScaleMask);
        if(ImGui::BeginCombo("##mutationScale", current)) {
            for(const auto& preset : kScalePresets)
                if(ImGui::Selectable(preset.first, preset.second == rules.scaleMask))
                    commit(Rules::ScaleMask, &Rules::scaleMask, preset.second);
            ImGui::Separator();
            if(lane->pianoScaleEnabled && ImGui::Selectable("Lane scale"))
                commit(Rules::ScaleMask, &Rules::scaleMask, lane->pianoScaleMask & 0xFFF);
            if(ImGui::Selectable("Keys these notes use")) {
                int mask = 0;
                for(const auto& note : lane->pianoNotes)
                    if(note.mutationGroup == group) mask |= 1 << (note.pitch % 12);
                if(mask != 0) commit(Rules::ScaleMask, &Rules::scaleMask, mask);
            }
            ImGui::EndCombo();
        }
        endField(Rules::ScaleMask, wasFollowing);
        auto rotate = [&](int steps) { commit(Rules::ScaleMask, &Rules::scaleMask, rotateScale(rules.scaleMask, steps)); };
        ImGui::SameLine();
        if(ImGui::SmallButton("<##mutationDown")) rotate(11);
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Transpose the allowed keys down a semitone");
        ImGui::SameLine();
        if(ImGui::SmallButton(">##mutationUp")) rotate(1);
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Transpose the allowed keys up a semitone");
        int mask = rules.scaleMask;
        if(pitchClassKeyboard("##mutationKeys", mask, mutationGroupColor(group, wasFollowing ? 120 : 255)))
            commit(Rules::ScaleMask, &Rules::scaleMask, mask);
    }
    ImGui::EndDisabled();
    ImGui::EndDisabled();

    // Grid steps (right-click: direction) and the quantum q they come in.
    auto stepsRow = [&](const char* id, int stepsField, int directionField, int quantumField,
                        int Rules::* steps, int Rules::* direction, int Rules::* quantum, const char* const names[3]) {
        const int fields = stepsField | directionField;
        const float quantumWidth = 52.0f;
        propertyLabel("Steps", quantumWidth + ImGui::GetStyle().ItemSpacing.x);
        const bool wasFollowing = following(fields);
        beginField(fields);
        int value = rules.*steps;
        const std::string format = std::string(signs[std::clamp(rules.*direction, 0, 2)]) + " %d";
        if(ImGui::DragInt((std::string(id) + "Steps").c_str(), &value, 0.1f, 1, 64, format.c_str()))
            commit(stepsField, steps, std::clamp(value, 1, 64));
        if(wasFollowing) ImGui::PopStyleVar();
        directionMenu((std::string(id) + "Direction").c_str(), fields, direction, names);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(quantumWidth);
        const bool quantumFollowing = following(quantumField);
        beginField(quantumField);
        int q = rules.*quantum;
        if(ImGui::DragInt((std::string(id) + "Quantum").c_str(), &q, 0.1f, 1, 64, "q %d"))
            commit(quantumField, quantum, std::clamp(q, 1, 64));
        if(!quantumFollowing && ImGui::IsItemHovered()) ImGui::SetTooltip("In multiples of this many steps");
        endField(quantumField, quantumFollowing);
    };

    strength("Offset", "##mutationOffsetStrength", Rules::OffsetStrength, &Rules::offsetStrength);
    {
        static const char* const names[] = {"+/-  Earlier or later", "+  Later only", "-  Earlier only"};
        stepsRow("##mutationOffset", Rules::OffsetSteps, Rules::OffsetDirection, Rules::OffsetQuantum,
                 &Rules::offsetSteps, &Rules::offsetDirection, &Rules::offsetQuantum, names);
    }
    ImGui::EndDisabled();

    strength("Length", "##mutationLengthStrength", Rules::LengthStrength, &Rules::lengthStrength);
    {
        static const char* const names[] = {"+/-  Longer or shorter", "+  Longer only", "-  Shorter only"};
        stepsRow("##mutationLength", Rules::LengthSteps, Rules::LengthDirection, Rules::LengthQuantum,
                 &Rules::lengthSteps, &Rules::lengthDirection, &Rules::lengthQuantum, names);
    }
    ImGui::EndDisabled();

    strength("Velocity", "##mutationVelocityStrength", Rules::VelocityStrength, &Rules::velocityStrength);
    {
        static const char* const names[] = {"+/-  Up or down", "+  Up only", "-  Down only"};
        constexpr int fields = Rules::VelocityRange | Rules::VelocityDirection;
        propertyLabel("Range");
        const bool wasFollowing = following(fields);
        beginField(fields);
        float value = rules.velocityRange;
        const std::string format = std::string(signs[std::clamp(rules.velocityDirection, 0, 2)]) + " %.2f";
        if(ImGui::DragFloat("##mutationVelocityRange", &value, 0.005f, 0.01f, 1.0f, format.c_str()))
            commit(Rules::VelocityRange, &Rules::velocityRange, ofClamp(value, 0.01f, 1.0f));
        if(wasFollowing) ImGui::PopStyleVar();
        directionMenu("##mutationVelocityDirection", fields, &Rules::velocityDirection, names);
    }
    ImGui::EndDisabled();
}

void ofxOceanodeTimelinePianoRollEditor::drawCanvas(ofxOceanodeTimelineLaneEditorContext& context,
    const ofxOceanodeTimelineLaneCanvas& canvas) {
    auto& timeline = context.timeline;
    auto& sequence = context.sequence;
    const auto& track = context.track;
    auto* clip = &context.clip;
    auto* lane = &context.lane;
    const auto& view = context.view;
    auto& editorLaneId = context.focusedLaneId;
    // A lane shown both inline and in its floating window is drawn twice a
    // frame by this one editor, with one drag state: only the place pressed
    // in last takes input while the other is shown too (both show the notes
    // and the selection).
    const int place = canvas.floatingWindow ? 1 : 0;
    const int frame = ImGui::GetFrameCount();
    placeDrawnFrame[place] = frame;
    if((ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right)) &&
       hoverRect(canvas.min, canvas.max))
        inputPlace = place;
    const bool otherPlaceShown = placeDrawnFrame[1 - place] >= frame - 1;
    const bool laneFocused = context.focused;
    const bool isFocused = laneFocused && (!otherPlaceShown || inputPlace == place);
    if(!otherPlaceShown || inputPlace == place) updateMonitoring(timeline, sequence, context.focusedLaneId);
    // The tools keep the lane's notes in step (an arpeggio follows its chords
    // and curves), whichever tab is shown.
    for(const auto& tool : ofxOceanodeTimelinePianoTools()) {
        if(!tool.refresh) continue;
        std::set<int> none;
        const auto before = lane->pianoNotes.size();
        ofxOceanodeTimelinePianoToolContext toolContext{*lane, none, sourceDuration(*clip)};
        ofxOceanodeTimelineHarmony heardScratch;   // (the harmony as it sounds)
        toolContext.harmony = &ofxOceanodeTimelineHarmonyTheory::sounding(sequence.harmony, heardScratch);
        toolContext.toTimeline = [clip](double beat) { return ofxOceanodeTimelineClipTime::sourceToTimelineBeat(*clip, beat, 0); };
        tool.refresh(toolContext);
        if(lane->pianoNotes.size() != before) {
            if(pianoSelectionLaneId == lane->id) pianoSelectedNoteIndices.clear();
            pianoDragSnapshot.clear();
            pianoValueSnapshot.clear();
            pianoDragMode = PianoDragMode::None;
            pianoDragNoteIndex = -1;
            pianoNumericNoteIndex = -1;
        }
    }
    auto beatOffset = [&](double beat) { return view.beatToPixels(beat); };
    auto beatAtOffset = [&](float pixels) { return view.pixelsToBeat(pixels); };
    // Harmony snap: a note at `sourceBeat` onto the scale sounding there
    // (Shift: a chord tone), the nearest pitch (the lower on a tie).
    // (As it sounds: its Transpose, Shift... applied.)
    ofxOceanodeTimelineHarmony harmonyScratch;
    const auto& harmony = ofxOceanodeTimelineHarmonyTheory::sounding(sequence.harmony, harmonyScratch);
    const bool harmonyShown = lane->pianoHarmony > 0 && (!harmony.chords.empty() || !harmony.keys.empty());
    auto harmonySnap = [&](double sourceBeat, int pitch) {
        if(lane->pianoHarmony < 2 || !harmonyShown) return pitch;
        uint16_t tones = 0, scaleMask = 0;
        ofxOceanodeTimelineHarmonyTheory::masksAt(harmony, ofxOceanodeTimelineClipTime::sourceToTimelineBeat(*clip, sourceBeat, 0),
                                                  tones, scaleMask);
        const uint16_t mask = ImGui::GetIO().KeyShift && tones != 0 ? tones : scaleMask;
        if(mask == 0) return pitch;
        for(int distance = 0; distance <= 11; ++distance) {
            if(pitch - distance >= 0 && ((mask >> ((pitch - distance) % 12)) & 1)) return pitch - distance;
            if(pitch + distance <= 127 && ((mask >> ((pitch + distance) % 12)) & 1)) return pitch + distance;
        }
        return pitch;
    };
    const auto& editorMin = canvas.min;
    const auto& editorMax = canvas.max;
    const auto& timelineMin = canvas.timelineOrigin;
    const float zoneLeft = canvas.zoneLeft, left = canvas.left, right = canvas.right;
    const float canvasHeight = editorMax.y - editorMin.y;
    const bool withinLane = ImGui::GetIO().MousePos.y >= editorMin.y &&
        ImGui::GetIO().MousePos.y < editorMax.y - (canvasHeight < 90.0f ? kLaneResizeHandleHeight : 0.0f);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    // The note selection is keyed by index into this lane's pianoNotes,
    // so switching to a different lane must drop it -- otherwise stale
    // indices could highlight (or, worse, delete) unrelated notes.
    if(isFocused && pianoSelectionLaneId != lane->id) {
        pianoSelectionLaneId = lane->id;
        pianoSelectedNoteIndices.clear();
        pianoDragSnapshot.clear();
        pianoValueSnapshot.clear();
        pianoDragMode = PianoDragMode::None;
        pianoInsertionDrag = false;
        pianoDragNoteIndex = -1;
        pianoMarqueeActive = false;
    }
    // Keep the piano-roll canvas when resized below the former 90px minimum.
    // Compress its vertical spacing and strips without changing their stored sizes.
    const float geometryHeight = std::max(90.0f, canvasHeight);
    const float geometryScale = std::min(1.0f, canvasHeight / 90.0f);
    const float rollTop = editorMin.y + 8.0f * geometryScale;
    auto& strips = pianoStripHeights.try_emplace(lane->id, std::array<float, 3>{25.0f, 26.0f, 22.0f}).first->second;
    auto displayedStrips = strips;
    // Hidden strips have no height and no gaps: the roll takes the lane.
    const bool stripsHidden = pianoStripsHiddenLanes.count(lane->id) > 0;
    const float stripGap = stripsHidden ? 0.0f : 4.0f * geometryScale;
    // The note handles (a parameter each, a value per note): one strip per
    // handle, stacked between the roll and VEL in the order of the list,
    // each at the height its grip was dragged to.
    struct ExpressionStrip { std::string id, name; float top, bottom; float height = 0.0f; };
    std::vector<ExpressionStrip> expressionStrips;
    float expressionHeights = 0.0f;
    for(const auto& id : lane->expressionIds)
        if(stripsHidden) break;
        else if(const auto* binding = timeline.getBinding(sequence, track.id, id)) {
            const auto stored = pianoExpressionStripHeights.find(lane->id + "/" + id);
            const float height = stored != pianoExpressionStripHeights.end() ? stored->second : kPianoExpressionStripHeight;
            expressionStrips.push_back({id, compactParameterName(binding->parameterPath), 0.0f, 0.0f, height});
            expressionHeights += height;
        }
    {
        // Every note handle of the lane has a strip of its own above VEL
        // (counted at its default height: a short lane squeezes the handle
        // strips first, below, before these three give way).
        const float room = std::max(36.0f, geometryHeight - 19.0f - 8.0f - 40.0f
                                    - expressionStrips.size() * (kPianoExpressionStripHeight + 4.0f));
        displayedStrips[0] = ofClamp(strips[0], 12.0f, std::max(12.0f, room - 24.0f));
        displayedStrips[1] = ofClamp(strips[1], 12.0f, std::max(12.0f, room - displayedStrips[0] - 12.0f));
        displayedStrips[2] = ofClamp(strips[2], 12.0f, std::max(12.0f, room - displayedStrips[0] - displayedStrips[1]));
        if(geometryScale == 1.0f) strips = displayedStrips;
        if(stripsHidden) displayedStrips = {0.0f, 0.0f, 0.0f};
    }
    const float mutationBottom = editorMax.y - 6.0f * geometryScale;
    const float mutationTop = mutationBottom - displayedStrips[2] * geometryScale;
    const float probabilityBottom = mutationTop - stripGap;
    const float probabilityTop = probabilityBottom - displayedStrips[1] * geometryScale;
    const float velocityBottom = probabilityTop - stripGap;
    const float velocityTop = velocityBottom - displayedStrips[0] * geometryScale;
    if(!expressionStrips.empty()) {
        // The roll keeps at least 24 px: a short lane squeezes the handle
        // strips (each by the same share), and hides them when there is no
        // room for 8 px each.
        const float room = (velocityTop - rollTop) / std::max(0.01f, geometryScale) - 5.0f - 24.0f
                           - expressionStrips.size() * 4.0f;
        const float squeeze = std::min(1.0f, room / std::max(1.0f, expressionHeights));
        if(room / expressionStrips.size() < 8.0f) expressionStrips.clear();
        float bottom = velocityTop - 4.0f * geometryScale;
        for(auto strip = expressionStrips.rbegin(); strip != expressionStrips.rend(); ++strip) {
            strip->height *= squeeze;
            strip->bottom = bottom;
            strip->top = bottom - strip->height * geometryScale;
            bottom = strip->top - 4.0f * geometryScale;
        }
    }
    const float rollBottom = (expressionStrips.empty() ? velocityTop : expressionStrips.front().top)
                             - (stripsHidden ? 4.0f : 5.0f) * geometryScale;   // (hidden: down to the lane's resize grip)
    const float velocityGapTop = expressionStrips.empty() ? rollBottom : expressionStrips.back().bottom;
    const float stripsBottom = mutationBottom;
    auto expressionStrip = [&](const std::string& id) -> const ExpressionStrip* {
        for(const auto& strip : expressionStrips) if(strip.id == id) return &strip;
        return nullptr;
    };
    // A note's value in one strip: 0 VEL, 1 PROB, 2 MUT. Field 0 is the note
    // handle being edited (pianoValueExpression) when the gesture began in
    // that handle's strip.
    auto noteValue = [&](ofxOceanodeTimelinePianoNote& note, int field) -> float& {
        if(field == 0) if(const auto* strip = expressionStrip(pianoValueExpression))
            return note.expression.try_emplace(strip->id, 0.5f).first->second;
        return field == 0 ? note.velocity : field == 1 ? note.probability : note.mutation;
    };
    const float keyboardRight = zoneLeft - 1.0f;
    const float keyboardLeft = keyboardRight - kPianoKeyboardWidth;
    const float pianoScrollbarRight = keyboardLeft - 4.0f;
    const float pianoScrollbarLeft = pianoScrollbarRight - kPianoScrollbarWidth;

    // The first time a roll is shown in a session: two octaves around its
    // notes (more only when they span more), whatever range it was saved with.
    // The zoom buttons and the key scrollbar take it from there.
    if(pianoViewCentered.insert(lane->id).second && !lane->pianoNotes.empty()) {
        int lowest = 127, highest = 0;
        for(const auto& note : lane->pianoNotes) { lowest = std::min(lowest, note.pitch); highest = std::max(highest, note.pitch); }
        const int span = std::clamp(std::max(24, highest - lowest + 5), 24, 128);
        const int low = std::clamp((lowest + highest + 1) / 2 - span / 2, 0, 128 - span);
        lane->pianoLowPitch = low;
        lane->pianoHighPitch = low + span - 1;
    }
    // The keys in view with the mouse: the wheel over the keyboard (or its
    // scrollbar), or Alt + wheel over the notes, scrolls up and down;
    // with Cmd/Ctrl it zooms around the key under the mouse. The timeline
    // does not also take that wheel (pianoPitchWheelClaimed: it looks
    // before the lanes are drawn).
    {
        const auto& io = ImGui::GetIO();
        const bool overKeys = withinLane && hoverRect(ImVec2(pianoScrollbarLeft, rollTop), ImVec2(keyboardRight, rollBottom));
        const bool overNotes = withinLane && io.KeyAlt && hoverRect(ImVec2(left, rollTop), ImVec2(right, rollBottom));
        if(overKeys || overNotes) {
            ofxOceanodeTimelineLaneEditorUi::claimPianoPitchWheel();
            if(std::abs(io.MouseWheel) > 0.001f) {
                // A trackpad sends small steps: one step per notch's worth.
                if(pianoPitchWheelLaneId != lane->id) { pianoPitchWheelLaneId = lane->id; pianoPitchWheelTravel = 0.0f; }
                const bool zoom = io.KeyCtrl || io.KeySuper;
                // (Scrolling: a notch is two keys, a trackpad moves key by key.)
                pianoPitchWheelTravel += zoom ? io.MouseWheel : io.MouseWheel * 2.0f;
                while(std::abs(pianoPitchWheelTravel) >= 1.0f) {
                    const float step = pianoPitchWheelTravel > 0.0f ? 1.0f : -1.0f;
                    pianoPitchWheelTravel -= step;
                    if(!zoom) { scrollPianoPitchRange(*lane, step > 0.0f ? 1 : -1); continue; }
                    const int low = ofClamp(lane->pianoLowPitch, 0, 127);
                    const int high = ofClamp(lane->pianoHighPitch, low, 127);
                    const float span = static_cast<float>(high - low + 1);
                    const float rowHeight = (rollBottom - rollTop) / span;
                    const float anchor = low + (rollBottom - io.MousePos.y) / std::max(0.01f, rowHeight);
                    zoomPianoPitchRange(*lane, step > 0.0f ? 1.0f / 1.15f : 1.15f, anchor);
                }
            }
        }
    }
    // Moving notes past the roll's top or bottom scrolls the keys that way,
    // faster the further out the mouse is, so a note can go anywhere.
    if(isFocused && pianoSelectionLaneId == lane->id && pianoDragMode == PianoDragMode::Move &&
       pianoDragNoteIndex >= 0 && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        const auto& io = ImGui::GetIO();
        const float beyond = io.MousePos.y < rollTop ? rollTop - io.MousePos.y
                           : io.MousePos.y > rollBottom ? io.MousePos.y - rollBottom : 0.0f;
        if(beyond > 0.0f) {
            pianoEdgeScrollTravel += io.DeltaTime * (8.0f + beyond * 0.6f);   // keys a second
            const int keys = static_cast<int>(pianoEdgeScrollTravel);
            pianoEdgeScrollTravel -= keys;
            if(keys > 0) scrollPianoPitchRange(*lane, io.MousePos.y < rollTop ? keys : -keys);
        } else pianoEdgeScrollTravel = 0.0f;
    }
    const int lowPitch = ofClamp(lane->pianoLowPitch, 0, 127);
    const int highPitch = ofClamp(lane->pianoHighPitch, lowPitch, 127);
    // Global Pitch: notes are drawn where the lane's instrument will play them
    // (its scale and transpose, as that node's ticks say). Display only: the
    // clip stores and sends its notes unchanged and the instrument applies
    // Global Pitch once. A moved note leaves a ghost at its stored pitch, and
    // editing acts on the stored notes; clicking either one picks the note.
    ofxOceanodeNodeModel* soundingNode = timeline.pianoPitchNode(sequence, track.id, *lane);
    auto sounding = [soundingNode](int pitch) -> int {
        if(soundingNode == nullptr) return pitch;
        return std::clamp((int)std::round(ofxOceanodeGlobalPitch::apply(soundingNode, (float)pitch, 0, false)), 0, 127);
    };
    auto atPitch = [&sounding](const ofxOceanodeTimelinePianoNote& note, int pitch) {
        return note.pitch == pitch || sounding(note.pitch) == pitch;
    };
    dl->AddRectFilled(ImVec2(keyboardLeft, rollTop), ImVec2(keyboardRight, rollBottom),
                      IM_COL32(205, 205, 200, 255));
    const float pitchHeight = (rollBottom - rollTop) / static_cast<float>(highPitch - lowPitch + 1);
    // The -/+ buttons sit across the top of the keyboard (drawn over it, below).
    const bool zoomButtonsShown = rollBottom - rollTop >= 3.0f * (kPianoZoomButtonHeight + 2.0f);
    const float zoomButtonsBottom = rollTop + kPianoZoomButtonHeight + 1.0f;
    const float noteInset = std::min(1.0f, pitchHeight * 0.2f);
    // Black keys are drawn on the side away from the note grid (like the
    // shank of a real key, which doesn't reach all the way to the front
    // edge). Each row is clipped to its own bounds so a black key can
    // never visually bleed into the semitone above or below it.
    const float blackKeyRight = keyboardLeft + kPianoKeyboardWidth * 0.70f;
    for(int keyboardPitch = lowPitch; keyboardPitch <= highPitch; ++keyboardPitch) {
        const float keyBottom = rollBottom - (keyboardPitch - lowPitch) * pitchHeight;
        const float keyTop = keyBottom - pitchHeight;
        const int noteClass = keyboardPitch % 12;
        const bool blackKey = noteClass == 1 || noteClass == 3 || noteClass == 6 || noteClass == 8 || noteClass == 10;
        // Clicking (and, while held, dragging across) a key previews it:
        // the lane's Gate/Pitch bindings get a live override for as long
        // as the mouse is down, so the bound parameters sound the note
        // immediately -- like pressing a real keyboard -- without
        // writing anything into the clip.
        const bool keyPressedHere = pianoKeyboardPreviewActive && pianoKeyboardPreviewTrackId == track.id &&
            pianoKeyboardPreviewPitch == keyboardPitch;
        const bool keyHovered = withinLane && hoverRect(ImVec2(keyboardLeft, keyTop), ImVec2(keyboardRight, keyBottom)) &&
            !(zoomButtonsShown && ImGui::GetIO().MousePos.y < zoomButtonsBottom);
        if(keyHovered) ImGui::SetTooltip("Left-click to audition. Right-click to select all notes at this pitch.\nShift+right-click adds this pitch to the selection.");
        if(keyHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            editorLaneId = lane->id;
            if(pianoSelectionLaneId != lane->id || !ImGui::GetIO().KeyShift)
                pianoSelectedNoteIndices.clear();
            pianoSelectionLaneId = lane->id;
            for(size_t index = 0; index < lane->pianoNotes.size(); ++index)
                if(atPitch(lane->pianoNotes[index], keyboardPitch))
                    pianoSelectedNoteIndices.insert(static_cast<int>(index));
            pianoDragMode = PianoDragMode::None;
            pianoDragNoteIndex = -1;
            pianoDragSnapshot.clear();
            pianoMarqueeActive = false;
        }
        if(keyHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            // Match the canvas's own convention (see editorCanvasHovered
            // above): clicking anywhere interactive on an unfocused
            // lane focuses it, rather than silently doing nothing.
            if(!isFocused) editorLaneId = lane->id;
            pianoKeyboardPreviewActive = true;
            pianoKeyboardPreviewTrackId = track.id;
            pianoKeyboardPreviewGateBindingId = lane->pianoGateBindingId;
            pianoKeyboardPreviewPitchBindingId = lane->pianoPitchBindingId;
            pianoKeyboardPreviewPitch = keyboardPitch;
            pianoKeyboardPreviewClipId = clip->id;
            pianoKeyboardPreviewLaneId = lane->id;
            timeline.setPianoKeyPreview(context.sequence, track.id, clip->id, lane->id, keyboardPitch);
        } else if(pianoKeyboardPreviewActive && pianoKeyboardPreviewTrackId == track.id && keyHovered &&
                  ImGui::IsMouseDown(ImGuiMouseButton_Left) && pianoKeyboardPreviewPitch != keyboardPitch) {
            pianoKeyboardPreviewPitch = keyboardPitch;
            timeline.setPianoKeyPreview(context.sequence, track.id, pianoKeyboardPreviewClipId, pianoKeyboardPreviewLaneId, keyboardPitch);
        }
        dl->PushClipRect(ImVec2(keyboardLeft, keyTop), ImVec2(keyboardRight, keyBottom), true);
        if(blackKey) {
            dl->AddRectFilled(ImVec2(keyboardLeft, keyTop),
                              ImVec2(blackKeyRight, keyBottom), keyPressedHere ? IM_COL32(90, 150, 230, 255) : IM_COL32(30, 31, 34, 255));
        } else {
            if(keyPressedHere) dl->AddRectFilled(ImVec2(keyboardLeft, keyTop), ImVec2(keyboardRight, keyBottom), IM_COL32(140, 185, 240, 255));
            dl->AddLine(ImVec2(keyboardLeft, keyTop), ImVec2(keyboardRight, keyTop),
                        IM_COL32(75, 75, 75, 185));
        }
        if(lane->pianoScaleEnabled) {
            if(inPianoScale(*lane, keyboardPitch))
                dl->AddRectFilled(ImVec2(keyboardRight - 4.0f, keyTop + 1.0f), ImVec2(keyboardRight, keyBottom - 1.0f), IM_COL32(120, 175, 235, 255));
            else dl->AddRectFilled(ImVec2(keyboardLeft, keyTop), ImVec2(keyboardRight, keyBottom), IM_COL32(0, 0, 0, 60));
        }
        if(noteClass == 0 && pitchHeight >= 13.0f) {
            char noteLabel[8];
            std::snprintf(noteLabel, sizeof(noteLabel), "C%d", keyboardPitch / 12 - 1);
            const float textHeight = ImGui::GetFontSize();
            const float textY = keyTop + (pitchHeight - textHeight) * 0.5f;
            dl->AddText(ImVec2(keyboardLeft + 2.0f, textY), IM_COL32(45, 45, 45, 230), noteLabel);
        }
        dl->PopClipRect();
    }
    dl->AddRect(ImVec2(keyboardLeft, rollTop), ImVec2(keyboardRight, rollBottom),
                IM_COL32(track.color.r, track.color.g, track.color.b, 210));
    if(pianoKeyboardPreviewActive && pianoKeyboardPreviewTrackId == track.id && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        if(!pianoKeyboardPreviewGateBindingId.empty()) timeline.clearLiveOverride(context.sequence, track.id, pianoKeyboardPreviewGateBindingId);
        if(!pianoKeyboardPreviewPitchBindingId.empty()) timeline.clearLiveOverride(context.sequence, track.id, pianoKeyboardPreviewPitchBindingId);
        pianoKeyboardPreviewActive = false;
        pianoKeyboardPreviewTrackId.clear();
        pianoKeyboardPreviewGateBindingId.clear();
        pianoKeyboardPreviewPitchBindingId.clear();
        pianoKeyboardPreviewPitch = -1;
    }

    // Vertical scrollbar: a thumb sized to the fraction of the full
    // 0-127 pitch range currently visible, positioned so pitch 127 is at
    // the top and pitch 0 at the bottom (matching the keyboard above).
    // Dragging pans without changing zoom; clicking the track jumps the
    // window there -- the same conventions as the horizontal timeline
    // scrollbar drawn by hand below the whole viewport. Shown on every
    // piano lane, focused or not: it only changes which keys are visible.
    if(rollBottom - rollTop >= 2.0f * (kPianoZoomButtonHeight + 2.0f)) {
        const int scrollRangeSize = highPitch - lowPitch + 1;
        const int maxLowPitch = std::max(0, 128 - scrollRangeSize);
        const float pianoTrackTop = rollTop;
        const float pianoTrackBottom = rollBottom;
        const float scrollTrackHeight = std::max(1.0f, pianoTrackBottom - pianoTrackTop);
        const float pianoThumbHeight = std::min(scrollTrackHeight,
            std::max(16.0f, scrollTrackHeight * static_cast<float>(scrollRangeSize) / 128.0f));
        const float pianoThumbTravel = std::max(0.0f, scrollTrackHeight - pianoThumbHeight);
        const float pianoLowFraction = maxLowPitch > 0 ? static_cast<float>(lowPitch) / static_cast<float>(maxLowPitch) : 0.0f;
        const float pianoThumbTop = pianoTrackTop + pianoThumbTravel * (1.0f - pianoLowFraction);
        const ImVec2 pianoScrollThumbMin(pianoScrollbarLeft, pianoThumbTop);
        const ImVec2 pianoScrollThumbMax(pianoScrollbarRight, pianoThumbTop + pianoThumbHeight);

        dl->AddRectFilled(ImVec2(pianoScrollbarLeft, pianoTrackTop), ImVec2(pianoScrollbarRight, pianoTrackBottom),
                          IM_COL32(20, 20, 20, 255));

        ImGui::SetCursorScreenPos(ImVec2(pianoScrollbarLeft, pianoTrackTop));
        ImGui::InvisibleButton(("##pianoVScrollbar" + lane->id).c_str(),
                               ImVec2(std::max(1.0f, pianoScrollbarRight - pianoScrollbarLeft), scrollTrackHeight));
        const bool pianoThumbHovered = ImGui::IsItemHovered();
        const bool pianoThumbActive = ImGui::IsItemActive();
        if(maxLowPitch > 0) {
            if(ImGui::IsItemClicked() && !hoverRect(pianoScrollThumbMin, pianoScrollThumbMax)) {
                const float targetThumbTop = ofClamp(ImGui::GetIO().MousePos.y - pianoThumbHeight * 0.5f,
                                                     pianoTrackTop, pianoTrackTop + pianoThumbTravel);
                const float targetFraction = 1.0f - (targetThumbTop - pianoTrackTop) / std::max(1.0f, pianoThumbTravel);
                lane->pianoLowPitch = ofClamp(static_cast<int>(std::lround(targetFraction * maxLowPitch)), 0, maxLowPitch);
                lane->pianoHighPitch = lane->pianoLowPitch + scrollRangeSize - 1;
            }
            if(pianoThumbActive && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
                const float deltaFraction = -ImGui::GetIO().MouseDelta.y / std::max(1.0f, pianoThumbTravel);
                const int newLow = ofClamp(lane->pianoLowPitch + static_cast<int>(std::lround(deltaFraction * maxLowPitch)),
                                           0, maxLowPitch);
                lane->pianoLowPitch = newLow;
                lane->pianoHighPitch = newLow + scrollRangeSize - 1;
            }
        }
        dl->AddRectFilled(pianoScrollThumbMin, pianoScrollThumbMax,
                          pianoThumbActive ? IM_COL32(185, 185, 195, 255)
                                            : pianoThumbHovered ? IM_COL32(155, 155, 165, 255) : IM_COL32(120, 120, 130, 255), 3.0f);
        if(pianoThumbHovered && !pianoThumbActive)
            ImGui::SetTooltip("Drag, or the wheel over the keys: up and down.\nCmd/Ctrl + wheel: zoom.");

    }
    // "-" and "+" across the top of the keyboard zoom the pitch range (the
    // note height) around its middle, as Cmd/Ctrl + wheel over the keys does
    // around the mouse. Drawn by hand (InvisibleButton + fill and text), as
    // every other control placed on this canvas.
    if(zoomButtonsShown) {
        const float buttonWidth = (keyboardRight - keyboardLeft) * 0.5f;
        const auto zoomButton = [&](const std::string& idSuffix, float x, const char* glyph, float factor, const char* tip) {
            const ImVec2 buttonMin(x, rollTop);
            const ImVec2 buttonMax(x + buttonWidth, zoomButtonsBottom);
            ImGui::SetCursorScreenPos(buttonMin);
            ImGui::InvisibleButton(("##pianoZoom" + idSuffix + lane->id).c_str(), ImVec2(buttonWidth, buttonMax.y - buttonMin.y));
            const bool hovered = ImGui::IsItemHovered();
            const bool active = ImGui::IsItemActive();
            dl->AddRectFilled(buttonMin, buttonMax,
                              active ? IM_COL32(150, 150, 160, 255) : hovered ? IM_COL32(110, 110, 120, 255) : IM_COL32(60, 60, 66, 235));
            const ImVec2 textSize = ImGui::CalcTextSize(glyph);
            dl->AddText(ImVec2(buttonMin.x + (buttonWidth - textSize.x) * 0.5f, buttonMin.y + (buttonMax.y - buttonMin.y - textSize.y) * 0.5f),
                        IM_COL32(230, 230, 235, 255), glyph);
            if(hovered) ImGui::SetTooltip("%s", tip);
            if(ImGui::IsItemClicked()) zoomPianoPitchRange(*lane, factor, 0.5f * (lowPitch + highPitch + 1));
        };
        zoomButton("Out", keyboardLeft, "-", 1.2f, "Smaller notes: more keys in view.\nCmd/Ctrl + wheel over the keys zooms at the mouse; the wheel alone scrolls.");
        zoomButton("In", keyboardLeft + buttonWidth, "+", 1.0f / 1.2f, "Taller notes: fewer keys in view.\nCmd/Ctrl + wheel over the keys zooms at the mouse; the wheel alone scrolls.");
    }

    // The strips are lighter than the roll, to tell them from the notes above.
    dl->AddRectFilled(ImVec2(left, velocityTop), ImVec2(right, velocityBottom), IM_COL32(52, 52, 57, 255));
    dl->AddRectFilled(ImVec2(left, probabilityTop), ImVec2(right, probabilityBottom), IM_COL32(48, 48, 53, 255));
    dl->AddRectFilled(ImVec2(left, mutationTop), ImVec2(right, mutationBottom), IM_COL32(52, 47, 57, 255));
    // A thick rule in the gap under the roll: the notes end here, the strips begin.
    if(!stripsHidden)
        dl->AddRectFilled(ImVec2(left, rollBottom + 1.0f * geometryScale), ImVec2(right, rollBottom + 4.0f * geometryScale),
                          IM_COL32(125, 125, 135, 255));
    if(velocityBottom - velocityTop >= ImGui::GetTextLineHeight() + 5.0f)
        dl->AddText(ImVec2(left + 4.0f, velocityTop + 5.0f), IM_COL32(145, 145, 150, 210), "VEL");
    for(const auto& strip : expressionStrips) {
        dl->AddRectFilled(ImVec2(left, strip.top), ImVec2(right, strip.bottom), IM_COL32(46, 54, 56, 255));
        // Half way is the middle of the parameter's range: zero for a bipolar one.
        const float middle = strip.bottom - 0.5f * (strip.bottom - strip.top - 3.0f * geometryScale);
        dl->AddLine(ImVec2(left, middle), ImVec2(right, middle), IM_COL32(95, 118, 120, 150), 1.0f);
        if(strip.bottom - strip.top >= ImGui::GetTextLineHeight() + 5.0f)
            dl->AddText(ImVec2(left + 4.0f, strip.top + 5.0f), IM_COL32(140, 165, 165, 220), strip.name.c_str());
    }
    const bool chanceCurveEdit = pianoChanceCurveEditLanes.count(lane->id) > 0;
    // Which curve the strip edits then: the chance curve, or a tool's (the
    // arpeggiator's Length...), chosen in the Lane tab.
    ofxOceanodeTimelineLane* editedToolCurve = nullptr;
    if(const auto chosen = pianoEditedCurveKeys.find(lane->id); chosen != pianoEditedCurveKeys.end())
        editedToolCurve = ofxOceanodeTimelinePianoToolCurve(*lane, chosen->second);
    const std::string toolCurveLabel = editedToolCurve != nullptr ? ofToUpper(editedToolCurve->name) + " CURVE" : std::string();
    const char* probabilityLabel = chanceCurveEdit ? (editedToolCurve != nullptr ? toolCurveLabel.c_str() : "PROB CURVE") : "PROB";
    const bool probabilityLabelShown = probabilityBottom - probabilityTop >= ImGui::GetTextLineHeight() + 5.0f;
    if(probabilityLabelShown)
        dl->AddText(ImVec2(left + 4.0f, probabilityTop + 5.0f),
                    chanceCurveEdit ? IM_COL32(250, 200, 110, 235) : IM_COL32(145, 145, 150, 210), probabilityLabel);
    if(mutationBottom - mutationTop >= ImGui::GetTextLineHeight() + 4.0f)
        dl->AddText(ImVec2(left + 4.0f, mutationTop + 4.0f), IM_COL32(150, 140, 165, 210), "MUT");
    for(int pitch = lowPitch; pitch <= highPitch; ++pitch) {
        const float y = rollBottom - (pitch - lowPitch + 1) * pitchHeight;
        const int noteClass = pitch % 12;
        const bool blackKey = noteClass == 1 || noteClass == 3 || noteClass == 6 || noteClass == 8 || noteClass == 10;
        if(blackKey) dl->AddRectFilled(ImVec2(left, y), ImVec2(right, y + pitchHeight), IM_COL32(255, 255, 255, 8));
        // Scale overlay: keys outside the scale are shaded, scale keys tinted.
        if(lane->pianoScaleEnabled)
            dl->AddRectFilled(ImVec2(left, y), ImVec2(right, y + pitchHeight),
                              inPianoScale(*lane, pitch) ? IM_COL32(120, 175, 235, 14) : IM_COL32(0, 0, 0, 70));
        // `y` is the top edge of this pitch's row, i.e. the boundary with
        // the row above it. The octave separator belongs below C (the
        // B/C boundary), which is the top edge of B's own row (noteClass
        // 11) -- not the top edge of C's row (that would be the C/C#
        // boundary, one semitone too high).
        dl->AddLine(ImVec2(left, y), ImVec2(right, y), noteClass == 11 ? IM_COL32(125, 125, 125, 165) : IM_COL32(65, 65, 65, 100));
    }
    // The harmony over the roll: per chord over time, its tones bright, its
    // scale mid, the rest dark; its name along the top.
    if(harmonyShown) {
        auto span = [&](double from, double to, uint16_t tones, uint16_t scaleMask, const std::string& name) {
            const float x0 = std::max(left, timelineMin.x + beatOffset(from));
            const float x1 = std::min(right, timelineMin.x + beatOffset(to));
            if(x1 <= x0) return;
            for(int pitch = lowPitch; pitch <= highPitch; ++pitch) {
                const float y = rollBottom - (pitch - lowPitch + 1) * pitchHeight;
                const int pc = pitch % 12;
                const ImU32 shade = ((tones >> pc) & 1) ? IM_COL32(240, 200, 110, 46)
                                  : ((scaleMask >> pc) & 1) ? IM_COL32(120, 175, 235, 12) : IM_COL32(0, 0, 0, 62);
                dl->AddRectFilled(ImVec2(x0, y), ImVec2(x1, y + pitchHeight), shade);
            }
            dl->AddLine(ImVec2(x0, rollTop), ImVec2(x0, rollBottom), IM_COL32(240, 200, 110, 70));
            if(!name.empty()) {
                dl->PushClipRect(ImVec2(x0, rollTop), ImVec2(x1, rollBottom), true);
                dl->AddText(ImVec2(x0 + 3.0f, rollTop + 2.0f), IM_COL32(245, 215, 150, 230), name.c_str());
                dl->PopClipRect();
            }
        };
        const double windowFrom = beatAtOffset(std::max(0.0f, left - timelineMin.x));
        const double windowTo = beatAtOffset(std::max(0.0f, right - timelineMin.x));
        // Between chords: the key's scale.
        double cursor = windowFrom;
        for(const auto& chord : harmony.chords) {
            if(chord.beat + chord.length <= windowFrom) continue;
            if(chord.beat >= windowTo) break;
            if(chord.beat > cursor) {
                uint16_t tones = 0, scaleMask = 0;
                ofxOceanodeTimelineHarmonyTheory::masksAt(harmony, cursor, tones, scaleMask);
                span(cursor, chord.beat, 0, scaleMask, std::string());
            }
            uint16_t tones = 0, scaleMask = 0;
            ofxOceanodeTimelineHarmonyTheory::masksAt(harmony, chord.beat, tones, scaleMask);
            span(chord.beat, chord.beat + chord.length, tones, scaleMask,
                 ofxOceanodeTimelineHarmonyTheory::symbol(chord, ofxOceanodeTimelineHarmonyTheory::keyAt(harmony, chord.beat)));
            cursor = chord.beat + chord.length;
        }
        if(cursor < windowTo) {
            uint16_t tones = 0, scaleMask = 0;
            ofxOceanodeTimelineHarmonyTheory::masksAt(harmony, cursor, tones, scaleMask);
            span(cursor, windowTo, 0, scaleMask, std::string());
        }
    }
    // The lane's division in timeline beats, whatever the clip's stretch.
    const double grid = std::max(1.0 / (kPPQ * 64.0), ofxOceanodeTimelineLaneEditorUi::sourceGridBeats(*clip, std::max(1.0 / kPPQ, lane->beatsPerStep)));
    const double content = sourceDuration(*clip);
    const int cycles = clip->repeatContent ? std::max(1, static_cast<int>(std::ceil(clip->durationBeats / cycleDuration(*clip)))) : 1;
    // Absolute timeline divisions, independent of clip offset, stretch or repeats.
    const double displayGrid = view.displayGridBeats();
    const double visibleFrom = beatAtOffset(std::max(0.0f, left - timelineMin.x));
    const double visibleTo = std::min(view.endBeat, beatAtOffset(std::max(0.0f, right - timelineMin.x)) + displayGrid);
    // Only the repeats reaching the visible part of the canvas are drawn and
    // hit-tested: a short pattern repeated over a long clip has thousands.
    int firstCycle = 0, lastCycle = cycles - 1;
    if(clip->repeatContent && cycles > 1) {
        const double cycleLength = std::max(1e-6, cycleDuration(*clip));
        firstCycle = ofClamp(static_cast<int>(std::floor((visibleFrom - clip->startBeat) / cycleLength)), 0, cycles - 1);
        lastCycle = ofClamp(static_cast<int>(std::floor((visibleTo - clip->startBeat) / cycleLength)), firstCycle, cycles - 1);
    }
    const int firstLine = std::max(0, static_cast<int>(std::floor(visibleFrom / displayGrid)));
    const int lastLine = static_cast<int>(std::ceil(visibleTo / displayGrid));
    for(int i = firstLine; i <= lastLine; ++i) {
        const double beat = i * displayGrid;
        const float x = timelineMin.x + beatOffset(beat);
        if(x < left || x > right) continue;
        const bool bar = std::fmod(beat, timeline.beatsPerBarOf(context.sequence)) < 0.001;
        const bool quarter = std::fmod(beat, 1.0) < 0.001;
        if(bar || quarter || beatOffset(beat + displayGrid) - beatOffset(beat) >= 4.0f)
            dl->AddLine(ImVec2(x, rollTop), ImVec2(x, stripsBottom),
                        bar ? kBar : quarter ? IM_COL32(92, 92, 92, 145) : kGrid, bar ? 1.5f : 1.0f);
    }
    // Keep source-cycle boundaries visible without restarting the musical grid.
    for(int cycle = firstCycle; cycle <= lastCycle; ++cycle) {
        if(clip->repeatContent && cycle > 0) {
            const float x = timelineMin.x + beatOffset(sourceToTimelineBeat(*clip, 0.0, cycle));
            if(x < left || x > right) continue;
            dl->AddLine(ImVec2(x, rollTop), ImVec2(x, stripsBottom), IM_COL32(track.color.r, track.color.g, track.color.b, 225), 2.0f);
        }
    }

    // While the shown timeline plays on its own transport (the global one,
    // or a free timeline's), the roll shows what this pass plays: a
    // generator's draw of the pass in place of the written take (which
    // dims, and stays editable), mutated notes where they play (outlines),
    // and the notes that chance or a Relation leave out, dimmed. In the
    // repeat under the playhead; a clip that plays its content once shows
    // its take of this pass wherever the playhead is. A dependent timeline
    // driven by its host rolls in the host's engine, as a copy of its own:
    // no preview there.
    std::vector<ofxOceanodeTimelinePianoNote> playedNotes;
    std::vector<uint8_t> playedSounding;
    // Why a note of the pass does not sound: the colour of the track that has the floor or holds it back
    // (0: its own chance, or its phrase), and the sentence for the tooltip.
    std::vector<ImU32> playedBlame;
    std::vector<std::string> playedWhy;
    const double playhead = canvas.beatPosition;
    const bool playheadInClip = playhead >= clip->startBeat && playhead < clip->startBeat + clip->durationBeats;
    int64_t playedRepeat = -1;
    // (Stopped too: starting the transport keeps the pass, so this is what Play will play.)
    if(playheadInClip || cycles == 1) {
        const int64_t repeat = playheadInClip ? cycleIndex(*clip, playhead) : 0;
        // (the pass as laid out and kept: nothing is rolled again here each frame)
        const auto& pass = timeline.pianoPassNotes(sequence, track, *clip, *lane, repeat);
        bool rolls = pass.size() != lane->pianoNotes.size();
        playedNotes.reserve(pass.size()); playedSounding.reserve(pass.size());
        for(size_t n = 0; n < pass.size(); ++n) {
            playedNotes.push_back(pass[n].note);
            playedSounding.push_back(pass[n].sounds ? 1 : 0);
            ImU32 blame = 0;
            std::string reason;
            if(!pass[n].sounds) {
                const auto* other = pass[n].by.empty() ? nullptr : timeline.getTrack(sequence, pass[n].by);
                if(other != nullptr) blame = IM_COL32(other->color.r, other->color.g, other->color.b, 255);
                reason = pass[n].why == 3 ? (other != nullptr ? other->name + " has the floor (Turns)" : std::string("Another track has the floor (Turns)"))
                       : pass[n].why == 4 ? (other != nullptr ? "Held back by " + other->name : std::string("Held back by another track"))
                       : pass[n].why == 2 ? std::string("Its phrase does not play in this pass")
                       : pass[n].why == 5 ? std::string("Held back by Density (the Dialogue's) in this pass")
                       : pass[n].why == 6 ? std::string("Silence (the Dialogue's) in this pass")
                       : std::string("Left out by its own chance in this pass");
            }
            playedBlame.push_back(blame);
            playedWhy.push_back(std::move(reason));
            rolls = rolls || !pass[n].sounds || pass[n].note.pitch != lane->pianoNotes[n].pitch || pass[n].note.startBeat != lane->pianoNotes[n].startBeat ||
                    pass[n].note.durationBeats != lane->pianoNotes[n].durationBeats;
        }
        if(rolls) playedRepeat = repeat;
    }
    // Indexed like the written notes: each is the written one as it plays.
    // Otherwise the take is a generator's own, whole.
    const bool playedAsWritten = playedRepeat >= 0 && playedNotes.size() == lane->pianoNotes.size();
    bool playedTake = playedRepeat >= 0 && !playedAsWritten;
    if(playedAsWritten && ofxOceanodeTimelinePianoToolRerolls(*lane)) {
        size_t moved = 0;
        for(size_t n = 0; n < playedNotes.size(); ++n)
            moved += playedNotes[n].pitch != lane->pianoNotes[n].pitch || playedNotes[n].startBeat != lane->pianoNotes[n].startBeat ||
                     playedNotes[n].durationBeats != lane->pianoNotes[n].durationBeats;
        playedTake = moved * 2 > playedNotes.size();
    }

    // While the Mutate tab shows a group, its notes light up (others dim).
    const bool groupFocus = mutationEditLaneId == lane->id && mutationTabFrame >= ImGui::GetFrameCount() - 1;
    dl->PushClipRect(ImVec2(left, rollTop), ImVec2(right, stripsBottom), true);
    // Notes wholly outside the (window-intersected) clip draw nothing: skip them.
    const float drawnLeft = dl->GetClipRectMin().x, drawnRight = dl->GetClipRectMax().x;
    for(int cycle = firstCycle; cycle <= lastCycle; ++cycle) {
        for(size_t noteIndex = 0; noteIndex < lane->pianoNotes.size(); ++noteIndex) {
            const auto& note = lane->pianoNotes[noteIndex];
            const float x1 = timelineMin.x + beatOffset(sourceToTimelineBeat(*clip, note.startBeat, cycle));
            const float x2 = timelineMin.x + beatOffset(sourceToTimelineBeat(*clip, note.startBeat + note.durationBeats, cycle));
            // Handles sit at x1 + 3 (radius 3.5, 3 px lines): a few px of reach.
            const float reach = 3.0f + 6.0f * geometryScale;
            if(std::max({x1, x2, x1 + reach}) + 2.0f < drawnLeft || std::min({x1, x2, x1 + 3.0f - reach}) - 2.0f > drawnRight) continue;
            // Notes outside the shown keys are not drawn, but their VEL / PROB /
            // MUT handles always are.
            const int soundingPitch = sounding(note.pitch);
            const bool shown = soundingPitch >= lowPitch && soundingPitch <= highPitch;
            const float y2 = rollBottom - (soundingPitch - lowPitch) * pitchHeight;
            const float y1 = y2 - pitchHeight + noteInset;
            const bool selected = laneFocused && pianoSelectionLaneId == lane->id && pianoSelectedNoteIndices.count(static_cast<int>(noteIndex)) > 0;
            if(soundingPitch != note.pitch && note.pitch >= lowPitch && note.pitch <= highPitch) {
                // the ghost: where the note is stored
                const float gy2 = rollBottom - (note.pitch - lowPitch) * pitchHeight;
                const float gy1 = gy2 - pitchHeight + noteInset;
                dl->AddRect(ImVec2(x1 + 1.0f, gy1), ImVec2(x2 - 1.0f, gy2),
                            selected ? IM_COL32(250, 210, 90, 150) : IM_COL32(track.color.r, track.color.g, track.color.b, cycle == 0 ? 110 : 60), 2.0f, 0, 1.0f);
            }
            if(shown) {
                // Shaded by velocity: a soft note fades toward the roll's
                // background, a full one is the track's colour.
                const float shade = 0.3f + 0.7f * ofClamp(note.velocity, 0.0f, 1.0f);
                const ImU32 noteColor = IM_COL32(static_cast<int>(40 + (track.color.r - 40) * shade),
                                                 static_cast<int>(40 + (track.color.g - 40) * shade),
                                                 static_cast<int>(45 + (track.color.b - 45) * shade),
                                                 cycle != playedRepeat ? (cycle == 0 ? 225 : 135)
                                                 : playedTake ? 45
                                                 : noteIndex < playedSounding.size() && playedSounding[noteIndex] == 0 ? 70 : 225);
                if(note.slide) {
                    // A slide note: a ramp instead of a block (it plays no note
                    // of its own, the sounding ones glide to it over its length).
                    const ImU32 slideColor = selected ? IM_COL32(250, 210, 90, 245) : noteColor;
                    dl->AddRectFilled(ImVec2(x1 + 1.0f, y1), ImVec2(x2 - 1.0f, y2), (slideColor & 0x00FFFFFF) | 0x50000000, 2.0f);
                    dl->AddTriangleFilled(ImVec2(x1 + 1.0f, y2), ImVec2(x2 - 1.0f, y1), ImVec2(x2 - 1.0f, y2), slideColor);
                    dl->AddRect(ImVec2(x1 + 1.0f, y1), ImVec2(x2 - 1.0f, y2), slideColor, 2.0f, 0, 1.0f);
                } else
                dl->AddRectFilled(ImVec2(x1 + 1.0f, y1), ImVec2(x2 - 1.0f, y2),
                                  selected ? IM_COL32(250, 210, 90, 245) : noteColor, 2.0f);
                dl->AddLine(ImVec2(x2 - 3.0f, y1 + 1.0f), ImVec2(x2 - 3.0f, y2 - 1.0f), IM_COL32(255, 255, 255, 180), 1.0f);
                // Left out of this pass: outlined in the colour of the track that holds it back (or has the floor).
                if(cycle == playedRepeat && !playedTake && noteIndex < playedSounding.size() && playedSounding[noteIndex] == 0) {
                    if(playedBlame[noteIndex] != 0) dl->AddRect(ImVec2(x1 + 1.0f, y1), ImVec2(x2 - 1.0f, y2), playedBlame[noteIndex], 2.0f, 0, 2.0f);
                    if(ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(ImVec2(x1, y1), ImVec2(x2, y2)) && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
                        ImGui::SetTooltip("%s", playedWhy[noteIndex].c_str());
                }
            }
            const float handleX = x1 + 3.0f;
            for(const auto& strip : expressionStrips) {
                const auto stored = note.expression.find(strip.id);
                const float amount = stored == note.expression.end() ? 0.5f : stored->second;
                const float y = strip.bottom - ofClamp(amount, 0.0f, 1.0f) * (strip.bottom - strip.top - 3.0f * geometryScale);
                dl->AddLine(ImVec2(handleX, strip.bottom - 2.0f * geometryScale), ImVec2(handleX, y), IM_COL32(90, 190, 185, cycle == 0 ? 235 : 125), 3.0f);
                dl->AddCircleFilled(ImVec2(handleX, y), 3.5f * geometryScale, IM_COL32(205, 245, 240, cycle == 0 ? 245 : 135));
            }
            const int group = note.mutationGroup;
            if(!stripsHidden) {
            const float velocityY = velocityBottom - ofClamp(note.velocity, 0.0f, 1.0f) * (velocityBottom - velocityTop - 3.0f * geometryScale);
            const float probabilityY = probabilityBottom - ofClamp(note.probability, 0.0f, 1.0f) * (probabilityBottom - probabilityTop - 3.0f * geometryScale);
            dl->AddLine(ImVec2(handleX, velocityBottom - 2.0f * geometryScale), ImVec2(handleX, velocityY), IM_COL32(track.color.r, track.color.g, track.color.b, cycle == 0 ? 235 : 125), 3.0f);
            dl->AddCircleFilled(ImVec2(handleX, velocityY), 3.5f * geometryScale, IM_COL32(240, 240, 245, cycle == 0 ? 245 : 135));
            dl->AddLine(ImVec2(handleX, probabilityBottom - 2.0f * geometryScale), ImVec2(handleX, probabilityY), IM_COL32(245, 185, 80, cycle == 0 ? 235 : 125), 3.0f);
            dl->AddCircleFilled(ImVec2(handleX, probabilityY), 3.5f * geometryScale, IM_COL32(250, 225, 150, cycle == 0 ? 245 : 135));
            const float mutationY = mutationBottom - ofClamp(note.mutation, 0.0f, 1.0f) * (mutationBottom - mutationTop - 3.0f * geometryScale);
            dl->AddLine(ImVec2(handleX, mutationBottom - 2.0f * geometryScale), ImVec2(handleX, mutationY), mutationGroupColor(group, cycle == 0 ? 235 : 125), 3.0f);
            dl->AddCircleFilled(ImVec2(handleX, mutationY), 3.5f * geometryScale, mutationGroupColor(group, cycle == 0 ? 255 : 135));
            }
            // A note that may mutate wears an outline in its group's colour.
            const bool lit = groupFocus && group == mutationEditGroup;
            if(shown && (note.mutation > 0.0f || lit))
                dl->AddRect(ImVec2(x1 + 1.0f, y1), ImVec2(x2 - 1.0f, y2),
                            mutationGroupColor(group, lit ? 255 : groupFocus ? 80 : cycle == 0 ? 220 : 120), 2.0f, 0, lit ? 2.5f : 1.5f);
        }
    }
    // The pass's notes as they play (see playedNotes above).
    if(playedRepeat >= 0) {
        static const ofxOceanodeTimelinePianoNote plain;
        for(size_t n = 0; n < playedNotes.size(); ++n) {
            const auto& played = playedNotes[n];
            const auto& written = playedAsWritten ? lane->pianoNotes[n] : plain;
            if(!playedTake && played.pitch == written.pitch && played.startBeat == written.startBeat &&
               played.durationBeats == written.durationBeats) continue;
            const int playedPitch = sounding(played.pitch);
            if(playedPitch < lowPitch || playedPitch > highPitch) continue;
            const float x1 = timelineMin.x + beatOffset(sourceToTimelineBeat(*clip, played.startBeat, playedRepeat));
            const float x2 = timelineMin.x + beatOffset(sourceToTimelineBeat(*clip, played.startBeat + played.durationBeats, playedRepeat));
            const float y2 = rollBottom - (playedPitch - lowPitch) * pitchHeight;
            const float y1 = y2 - pitchHeight + noteInset;
            const bool sounds = n >= playedSounding.size() || playedSounding[n] != 0;
            if(playedTake) {
                // A generator's draw: the notes of this pass, as the written ones look (left out: an outline).
                const float shade = 0.3f + 0.7f * ofClamp(played.velocity, 0.0f, 1.0f);
                const ImU32 color = IM_COL32(static_cast<int>(40 + (track.color.r - 40) * shade), static_cast<int>(40 + (track.color.g - 40) * shade),
                                             static_cast<int>(45 + (track.color.b - 45) * shade), sounds ? 235 : 110);
                if(sounds) dl->AddRectFilled(ImVec2(x1 + 1.0f, y1), ImVec2(x2 - 1.0f, y2), color, 2.0f);
                else {
                    // (left out: an outline, in the colour of the track that holds it back or has the floor)
                    const ImU32 blame = n < playedBlame.size() ? playedBlame[n] : 0;
                    dl->AddRect(ImVec2(x1 + 1.0f, y1), ImVec2(x2 - 1.0f, y2), blame != 0 ? blame : color, 2.0f, 0, blame != 0 ? 2.0f : 1.0f);
                    if(n < playedWhy.size() && ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(ImVec2(x1, y1), ImVec2(x2, y2)) && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
                        ImGui::SetTooltip("%s", playedWhy[n].c_str());
                }
            } else {
                dl->AddRectFilled(ImVec2(x1 + 1.0f, y1), ImVec2(x2 - 1.0f, y2), mutationGroupColor(written.mutationGroup, sounds ? 70 : 25), 2.0f);
                dl->AddRect(ImVec2(x1 + 1.0f, y1), ImVec2(x2 - 1.0f, y2), mutationGroupColor(written.mutationGroup, sounds ? 235 : 110), 2.0f, 0, 1.5f);
            }
        }
    }
    // The chance curve over the PROB strip, in every repeat shown: flat from
    // the content's start to its first point and from its last to the end.
    if(ofxOceanodeTimelineHasPianoChanceCurve(*lane)) {
        const auto& points = lane->pianoChanceCurve.front().curvePoints;
        const float chanceHeight = std::max(1.0f, probabilityBottom - probabilityTop - 3.0f * geometryScale);
        const ImU32 ink = chanceCurveEdit && editedToolCurve == nullptr ? IM_COL32(250, 200, 110, 240) : IM_COL32(250, 200, 110, 130);
        auto chanceY = [&](float value) { return probabilityBottom - ofClamp(value, 0.0f, 1.0f) * chanceHeight; };
        dl->PushClipRect(ImVec2(left, probabilityTop), ImVec2(right, probabilityBottom), true);
        for(int cycle = firstCycle; cycle <= lastCycle; ++cycle) {
            auto xAt = [&](double beat) { return timelineMin.x + beatOffset(sourceToTimelineBeat(*clip, beat, cycle)); };
            ImVec2 previous(xAt(0.0), chanceY(points.front().value));
            auto lineTo = [&](const ImVec2& next) {
                if(next.x >= previous.x) dl->AddLine(previous, next, ink, 1.5f);
                previous = next;
            };
            for(const auto& point : points) lineTo(ImVec2(xAt(point.beat), chanceY(point.value)));
            lineTo(ImVec2(xAt(content), chanceY(points.back().value)));
            if(chanceCurveEdit && editedToolCurve == nullptr)
                for(const auto& point : points)
                    dl->AddCircleFilled(ImVec2(xAt(point.beat), chanceY(point.value)), 3.5f * geometryScale,
                                        cycle == 0 ? IM_COL32(255, 235, 190, 255) : IM_COL32(255, 235, 190, 140));
        }
        dl->PopClipRect();
    }
    // A tool's curve being edited, over the same strip, in its own range.
    if(chanceCurveEdit && editedToolCurve != nullptr && !editedToolCurve->curvePoints.empty()) {
        const auto& points = editedToolCurve->curvePoints;
        const float height = std::max(1.0f, probabilityBottom - probabilityTop - 3.0f * geometryScale);
        const float low = editedToolCurve->valueMin, span = std::max(1e-6f, editedToolCurve->valueMax - editedToolCurve->valueMin);
        auto curveY = [&](float value) { return probabilityBottom - ofClamp((value - low) / span, 0.0f, 1.0f) * height; };
        const ImU32 ink = IM_COL32(120, 200, 250, 240);
        dl->PushClipRect(ImVec2(left, probabilityTop), ImVec2(right, probabilityBottom), true);
        for(int cycle = firstCycle; cycle <= lastCycle; ++cycle) {
            auto xAt = [&](double beat) { return timelineMin.x + beatOffset(sourceToTimelineBeat(*clip, beat, cycle)); };
            ImVec2 previous(xAt(0.0), curveY(points.front().value));
            auto lineTo = [&](const ImVec2& next) {
                if(next.x >= previous.x) dl->AddLine(previous, next, ink, 1.5f);
                previous = next;
            };
            for(const auto& point : points) lineTo(ImVec2(xAt(point.beat), curveY(point.value)));
            lineTo(ImVec2(xAt(content), curveY(points.back().value)));
            for(const auto& point : points)
                dl->AddCircleFilled(ImVec2(xAt(point.beat), curveY(point.value)), 3.5f * geometryScale,
                                    cycle == 0 ? IM_COL32(200, 235, 255, 255) : IM_COL32(200, 235, 255, 140));
        }
        dl->PopClipRect();
    }
    dl->PopClipRect();

    if(isFocused) {
    // The grips in the gaps above every strip (a note handle's, VEL, PROB,
    // MUT): drag to resize the strip below. A grip is its gap and the 3 px
    // under it (above a full value's handle, so no handle is lost to it; a
    // zero's handle sits on the strip's last pixels, which stay the strip's),
    // and takes the press there.
    bool overStripGrip = false;
    if(geometryScale == 1.0f && !stripsHidden) {
        struct StripGrip { float top, bottom; int fixed; const ExpressionStrip* expression; };
        std::vector<StripGrip> grips;
        float above = rollBottom;
        for(const auto& strip : expressionStrips) {
            grips.push_back({above, strip.top, 0, &strip});
            above = strip.bottom;
        }
        grips.push_back({velocityGapTop, velocityTop, 1, nullptr});
        grips.push_back({velocityBottom, probabilityTop, 2, nullptr});
        grips.push_back({probabilityBottom, mutationTop, 3, nullptr});
        const float mouseY = ImGui::GetIO().MousePos.y;
        bool resizing = pianoStripResize != 0 || !pianoExpressionResize.empty();
        if(resizing && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            pianoStripResize = 0;
            pianoExpressionResize.clear();
            resizing = false;
        }
        // Not while something else is being dragged across them.
        const StripGrip* hot = nullptr;
        if(!resizing && withinLane && (!ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Left)) &&
           hoverRect(ImVec2(left, rollTop), ImVec2(right, stripsBottom))) {
            for(const auto& grip : grips)
                if(mouseY >= grip.top && mouseY < grip.bottom + 3.0f) hot = &grip;
        }
        if(hot != nullptr && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            pianoStripResizeStartY = mouseY;
            if(hot->expression != nullptr) {
                // A note handle's strip grows into the roll, down to 40 px of it.
                pianoExpressionResize = lane->id + "/" + hot->expression->id;
                pianoStripResizeStartHeight = hot->expression->height;
                pianoStripResizeMaxHeight = hot->expression->height + std::max(0.0f, rollBottom - rollTop - 40.0f);
            } else {
                pianoStripResize = hot->fixed;
                pianoStripResizeStartHeight = strips[hot->fixed - 1];
            }
            resizing = true;
        }
        if(resizing) {
            const float h = pianoStripResizeStartHeight - (mouseY - pianoStripResizeStartY);
            if(pianoStripResize != 0) strips[pianoStripResize - 1] = std::max(12.0f, h);   // clamped next frame
            else pianoExpressionStripHeights[pianoExpressionResize] =
                ofClamp(h, 12.0f, std::max(12.0f, pianoStripResizeMaxHeight));
        }
        overStripGrip = hot != nullptr || resizing;
        if(overStripGrip) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
        for(const auto& grip : grips) {
            const bool active = resizing ? (grip.expression != nullptr
                    ? pianoExpressionResize == lane->id + "/" + grip.expression->id
                    : pianoStripResize != 0 && pianoStripResize == grip.fixed)
                : &grip == hot;
            const float y = (grip.top + grip.bottom) * 0.5f;
            dl->AddLine(ImVec2(left, y), ImVec2(right, y),
                        active ? IM_COL32(205, 205, 215, 235) : IM_COL32(150, 150, 158, 70), active ? 2.0f : 1.0f);
        }
    }
    const bool hovered = !overStripGrip && withinLane && hoverRect(ImVec2(left, rollTop), ImVec2(right, rollBottom));
    const bool velocityHovered = !overStripGrip && withinLane && hoverRect(ImVec2(left, velocityTop), ImVec2(right, velocityBottom));
    const bool probabilityHovered = !overStripGrip && withinLane && hoverRect(ImVec2(left, probabilityTop), ImVec2(right, probabilityBottom));
    const bool mutationHovered = !overStripGrip && withinLane && hoverRect(ImVec2(left, mutationTop), ImVec2(right, mutationBottom));
    const ExpressionStrip* hoveredExpression = nullptr;
    for(const auto& strip : expressionStrips)
        if(!overStripGrip && withinLane && hoverRect(ImVec2(left, strip.top), ImVec2(right, strip.bottom))) hoveredExpression = &strip;
    const bool valueStripHovered = velocityHovered || probabilityHovered || mutationHovered || hoveredExpression != nullptr;
    const int hoveredField = velocityHovered || hoveredExpression != nullptr ? 0 : probabilityHovered ? 1 : 2;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const double timelineBeat = beatAtOffset(mouse.x - timelineMin.x);
    double sourceBeat = timelineToSourceBeat(*clip, timelineBeat);
    const int pitch = ofClamp(highPitch - static_cast<int>((mouse.y - rollTop) / pitchHeight), lowPitch, highPitch);
    // Notes snap when the lane's Snap and the timeline's magnet are both on (Alt: free),
    // so a docked roll, which has no Snap checkbox in view, still follows the magnet.
    const bool pianoSnap = lane->pianoSnapToGrid && view.snapping() && !ImGui::GetIO().KeyAlt;
    const double minNoteBeats = pianoSnap ? grid : 1.0 / kPPQ;
    const double snappedSource = pianoSnap ? std::round(sourceBeat / grid) * grid : sourceBeat;
    auto hitPianoValueHandle = [&]() {
        int result = -1;
        float nearestDistance = 8.0f;
        for(int cycle = firstCycle; cycle <= lastCycle; ++cycle) {
            for(int i = static_cast<int>(lane->pianoNotes.size()) - 1; i >= 0; --i) {
                const float handleX = timelineMin.x + beatOffset(
                    sourceToTimelineBeat(*clip, lane->pianoNotes[i].startBeat, cycle)) + 3.0f;
                const float distance = std::abs(mouse.x - handleX);
                if(distance <= nearestDistance) {
                    nearestDistance = distance;
                    result = i;
                }
            }
        }
        return result;
    };

    auto noteUnderMouse = [&]() {
        for(int i = static_cast<int>(lane->pianoNotes.size()) - 1; i >= 0; --i) {
            const auto& note = lane->pianoNotes[i];
            if(atPitch(note, pitch) && sourceBeat >= note.startBeat && sourceBeat <= note.startBeat + note.durationBeats)
                return i;
        }
        return -1;
    };
    // Right-click a note: its properties. One outside the selection becomes
    // the selection; one inside it keeps it, and the menu edits them all.
    // (Notes are removed with Delete, never by a click.)
    if(hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        const int hitIndex = noteUnderMouse();
        if(hitIndex >= 0) {
            if(pianoSelectedNoteIndices.count(hitIndex) == 0) pianoSelectedNoteIndices = {hitIndex};
            pianoMenuNoteIndex = hitIndex;
            ImGui::OpenPopup("Piano note menu");
        }
    }
    // Within this many beats of a note's end, a press resizes instead of moving.
    const double edgeThreshold = std::max(grid * 0.2,
        std::abs(beatAtOffset(mouse.x - timelineMin.x + 6.0f) - timelineBeat));
    auto onRightEdge = [&](const auto& note) {
        return std::abs(sourceBeat - note.startBeat - note.durationBeats) <= edgeThreshold;
    };
    // Hover cursor: what a press here would do. Cmd (ImGui's Ctrl on macOS)
    // toggles a note in the selection or marquee-selects on empty space,
    // Shift stretches, Alt (Option) duplicates, the right edge resizes, the
    // body moves. ImGui has no copy/select cursors, so those get a small
    // badge drawn beside the pointer.
    if(hovered && pianoDragMode == PianoDragMode::None && !pianoMarqueeActive && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        const auto& io = ImGui::GetIO();
        const int hoverIndex = noteUnderMouse();
        auto* fg = ImGui::GetForegroundDrawList();
        const ImVec2 badge(mouse.x + 14.0f, mouse.y + 14.0f);
        const ImU32 badgeBack = IM_COL32(40, 40, 40, 230), badgeInk = IM_COL32(255, 255, 255, 255);
        if(io.KeyCtrl) {
            fg->AddRectFilled(ImVec2(badge.x - 6.0f, badge.y - 5.0f), ImVec2(badge.x + 6.0f, badge.y + 5.0f), badgeBack, 2.0f);
            if(hoverIndex >= 0) {
                // toggle: a filled note inside the badge
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                fg->AddRectFilled(ImVec2(badge.x - 3.5f, badge.y - 2.0f), ImVec2(badge.x + 3.5f, badge.y + 2.0f), IM_COL32(250, 210, 90, 255));
            } else {
                // marquee: an outlined box
                fg->AddRect(ImVec2(badge.x - 3.5f, badge.y - 2.5f), ImVec2(badge.x + 3.5f, badge.y + 2.5f), IM_COL32(250, 210, 90, 255));
            }
        } else if(hoverIndex >= 0) {
            if(io.KeyShift || onRightEdge(lane->pianoNotes[hoverIndex])) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            } else {
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
                if(io.KeyAlt) {
                    // duplicate: a + badge
                    fg->AddCircleFilled(badge, 6.0f, badgeBack);
                    fg->AddLine(ImVec2(badge.x - 3.5f, badge.y), ImVec2(badge.x + 3.5f, badge.y), badgeInk, 1.5f);
                    fg->AddLine(ImVec2(badge.x, badge.y - 3.5f), ImVec2(badge.x, badge.y + 3.5f), badgeInk, 1.5f);
                }
            }
        }
    }
    // Alt-dragging copies: keep the + badge on the pointer until release.
    if(pianoDragMode == PianoDragMode::Move && ImGui::IsMouseDown(ImGuiMouseButton_Left) && pianoDragDuplicating) {
        auto* fg = ImGui::GetForegroundDrawList();
        const ImVec2 badge(mouse.x + 14.0f, mouse.y + 14.0f);
        fg->AddCircleFilled(badge, 6.0f, IM_COL32(40, 40, 40, 230));
        fg->AddLine(ImVec2(badge.x - 3.5f, badge.y), ImVec2(badge.x + 3.5f, badge.y), IM_COL32(255, 255, 255, 255), 1.5f);
        fg->AddLine(ImVec2(badge.x, badge.y - 3.5f), ImVec2(badge.x, badge.y + 3.5f), IM_COL32(255, 255, 255, 255), 1.5f);
    }
    // During a drag the cursor keeps showing the gesture.
    if(ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        if(pianoDragMode == PianoDragMode::Resize || pianoDragMode == PianoDragMode::Stretch)
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        else if(pianoDragMode == PianoDragMode::Move) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    }
    if(hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        // Any click on the roll also brings the playhead there.
        context.requestedSeekBeat = std::max(0.0, timelineBeat);
        pianoDragNoteIndex = -1;
        pianoInsertionDrag = false;
        pianoDragDuplicating = false;
        const int hitIndex = noteUnderMouse();
        const bool ctrlDown = ImGui::GetIO().KeyCtrl;
        if(hitIndex >= 0) {
            if(ctrlDown) {
                // Ctrl+click only toggles membership -- it never starts a
                // drag, so a whole selection can be built up click by
                // click before moving any of it.
                if(pianoSelectedNoteIndices.count(hitIndex) > 0) pianoSelectedNoteIndices.erase(hitIndex);
                else pianoSelectedNoteIndices.insert(hitIndex);
            } else {
                if(pianoSelectedNoteIndices.count(hitIndex) == 0) {
                    // Clicking a note outside the current selection
                    // replaces it, matching the old single-note behaviour.
                    pianoSelectedNoteIndices.clear();
                    pianoSelectedNoteIndices.insert(hitIndex);
                }
                // Otherwise the click landed on a note that's already
                // part of the selection -- keep the whole group selected
                // and drag it together.
                const auto& note = lane->pianoNotes[hitIndex];
                pianoDragNoteIndex = hitIndex;
                pianoDragMode = onRightEdge(note) ? PianoDragMode::Resize : PianoDragMode::Move;
                pianoDragBeatOffset = sourceBeat - note.startBeat;
                if(ImGui::GetIO().KeyShift) {
                    // Shift+drag: stretch the selection (every note when the
                    // grabbed one is not selected) from its first start
                    if(pianoSelectedNoteIndices.size() <= 1 && pianoSelectedNoteIndices.count(hitIndex) > 0
                       && !ImGui::GetIO().KeyAlt) {
                        pianoSelectedNoteIndices.clear();
                        for(size_t i = 0; i < lane->pianoNotes.size(); ++i) pianoSelectedNoteIndices.insert(static_cast<int>(i));
                    }
                    pianoDragMode = PianoDragMode::Stretch;
                    pianoDragSnapshot.clear();
                    double origin = std::numeric_limits<double>::max();
                    for(int index : pianoSelectedNoteIndices) {
                        if(index < 0 || index >= static_cast<int>(lane->pianoNotes.size())) continue;
                        const auto& n = lane->pianoNotes[index];
                        pianoDragSnapshot.push_back({index, n.startBeat, n.pitch, n.durationBeats});
                        origin = std::min(origin, n.startBeat);
                    }
                    pianoStretchOrigin = origin == std::numeric_limits<double>::max() ? 0.0 : origin;
                    pianoStretchGrab = std::max(sourceBeat, pianoStretchOrigin + grid * 0.25);
                } else if(pianoDragMode == PianoDragMode::Resize) {
                    // Right-edge drag: every selected note grows or shrinks
                    // by the same amount as the one grabbed.
                    pianoDragSnapshot.clear();
                    for(int index : pianoSelectedNoteIndices) {
                        if(index < 0 || index >= static_cast<int>(lane->pianoNotes.size())) continue;
                        const auto& n = lane->pianoNotes[index];
                        pianoDragSnapshot.push_back({index, n.startBeat, n.pitch, n.durationBeats});
                    }
                } else if(pianoDragMode == PianoDragMode::Move) {
                    pianoDragSnapshot.clear();
                    for(int index : pianoSelectedNoteIndices) {
                        if(index >= 0 && index < static_cast<int>(lane->pianoNotes.size()))
                            pianoDragSnapshot.push_back({index, lane->pianoNotes[index].startBeat, lane->pianoNotes[index].pitch});
                    }
                    pianoDragAnchorStartBeat = note.startBeat;
                    // the row clicked: the note or its Global Pitch ghost, the drag moves it from there
                    pianoDragAnchorPitch = pitch;
                    if(ImGui::GetIO().KeyAlt) {
                        // Alt+drag duplicates the whole selection in
                        // place and drags the copies instead, leaving
                        // the originals untouched where they were.
                        // "note" and hitIndex must not be dereferenced
                        // into lane->pianoNotes again after this point --
                        // push_back below can reallocate the vector.
                        pianoDragDuplicating = true;
                        std::unordered_map<int, int> originalToDuplicate;
                        for(int index : pianoSelectedNoteIndices) {
                            if(index < 0 || index >= static_cast<int>(lane->pianoNotes.size())) continue;
                            const auto copy = lane->pianoNotes[index];
                            lane->pianoNotes.push_back(copy);
                            originalToDuplicate[index] = static_cast<int>(lane->pianoNotes.size()) - 1;
                        }
                        pianoSelectedNoteIndices.clear();
                        for(const auto& [originalIndex, duplicateIndex] : originalToDuplicate)
                            pianoSelectedNoteIndices.insert(duplicateIndex);
                        const auto foundDuplicate = originalToDuplicate.find(hitIndex);
                        if(foundDuplicate != originalToDuplicate.end()) pianoDragNoteIndex = foundDuplicate->second;
                        pianoDragSnapshot.clear();
                        for(int index : pianoSelectedNoteIndices) {
                            if(index >= 0 && index < static_cast<int>(lane->pianoNotes.size()))
                                pianoDragSnapshot.push_back({index, lane->pianoNotes[index].startBeat, lane->pianoNotes[index].pitch});
                        }
                    }
                }
            }
        } else if(ctrlDown) {
            // Ctrl+drag on empty space marquee-selects instead of
            // drawing a new note. Without Shift the previous selection
            // is replaced once the drag resolves on release.
            pianoMarqueeActive = true;
            pianoMarqueeStartX = mouse.x;
            pianoMarqueeStartY = mouse.y;
            if(!ImGui::GetIO().KeyShift) pianoSelectedNoteIndices.clear();
        } else {
            pianoSelectedNoteIndices.clear();
            const double duration = grid;
            // Mono: a note sounding here from before ends here, one starting here is replaced.
            if(lane->pianoMonophonic) makeMonoRoom(*lane, std::max(0.0, snappedSource), std::max(0.0, snappedSource) + duration);
            // The chord brush (C held): the chord sounding there, as a stack.
            const auto stack = harmonyShown && ImGui::IsKeyDown(ImGuiKey_C)
                ? ofxOceanodeTimelineHarmonyTheory::chordStack(harmony, ofxOceanodeTimelineClipTime::sourceToTimelineBeat(*clip, snappedSource, 0), pitch)
                : std::vector<int>();
            for(size_t k = 1; k < stack.size(); ++k)
                lane->pianoNotes.push_back({std::max(0.0, snappedSource), duration, std::clamp(stack[k], lowPitch, highPitch),
                                            lane->pianoDefaultVelocity, 1.0f});
            lane->pianoNotes.push_back({std::max(0.0, snappedSource), duration,
                                        stack.empty() ? std::clamp(harmonySnap(snappedSource, snapToPianoScale(*lane, pitch, lowPitch, highPitch)), lowPitch, highPitch)
                                                      : std::clamp(stack.front(), lowPitch, highPitch),
                                        lane->pianoDefaultVelocity, 1.0f});
            pianoDragNoteIndex = static_cast<int>(lane->pianoNotes.size()) - 1;
            pianoSelectedNoteIndices.insert(pianoDragNoteIndex);
            pianoDragMode = PianoDragMode::Resize;
            pianoInsertionDrag = true;
        }
    }
    if(pianoMarqueeActive) {
        if(ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            const ImVec2 marqueeMin(std::min(pianoMarqueeStartX, mouse.x), std::min(pianoMarqueeStartY, mouse.y));
            const ImVec2 marqueeMax(std::max(pianoMarqueeStartX, mouse.x), std::max(pianoMarqueeStartY, mouse.y));
            dl->PushClipRect(ImVec2(left, rollTop), ImVec2(right, rollBottom), true);
            dl->AddRectFilled(marqueeMin, marqueeMax, IM_COL32(250, 210, 90, 40));
            dl->AddRect(marqueeMin, marqueeMax, IM_COL32(250, 210, 90, 200));
            dl->PopClipRect();
        } else {
            const float marqueeMinX = std::min(pianoMarqueeStartX, mouse.x);
            const float marqueeMaxX = std::max(pianoMarqueeStartX, mouse.x);
            const float marqueeMinY = std::min(pianoMarqueeStartY, mouse.y);
            const float marqueeMaxY = std::max(pianoMarqueeStartY, mouse.y);
            for(int cycle = firstCycle; cycle <= lastCycle; ++cycle) {
                for(size_t noteIndex = 0; noteIndex < lane->pianoNotes.size(); ++noteIndex) {
                    const auto& note = lane->pianoNotes[noteIndex];
                    const int soundingPitch = sounding(note.pitch);   // the marquee picks what it shows
                    if(soundingPitch < lowPitch || soundingPitch > highPitch) continue;
                    const float x1 = timelineMin.x + beatOffset(sourceToTimelineBeat(*clip, note.startBeat, cycle));
                    const float x2 = timelineMin.x + beatOffset(sourceToTimelineBeat(*clip, note.startBeat + note.durationBeats, cycle));
                    const float y2 = rollBottom - (soundingPitch - lowPitch) * pitchHeight;
                    const float y1 = y2 - pitchHeight + noteInset;
                    if(x2 >= marqueeMinX && x1 <= marqueeMaxX && y2 >= marqueeMinY && y1 <= marqueeMaxY) {
                        pianoSelectedNoteIndices.insert(static_cast<int>(noteIndex));
                    }
                }
            }
            pianoMarqueeActive = false;
        }
    }
    // Cmd+A (ImGui's logical Ctrl on macOS): every note of this lane
    if((hovered || valueStripHovered) && !ImGui::IsAnyItemActive() &&
       !ImGui::GetIO().WantTextInput && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_A, false)) {
        pianoSelectedNoteIndices.clear();
        for(size_t i = 0; i < lane->pianoNotes.size(); ++i) pianoSelectedNoteIndices.insert(static_cast<int>(i));
    }
    // Cmd+C / Cmd+X: the selected notes, to the clipboard every piano roll shares.
    const bool noteShortcuts = !ImGui::IsAnyItemActive() && !ImGui::GetIO().WantTextInput && ImGui::GetIO().KeyCtrl;
    const bool cutNotes = noteShortcuts && ImGui::IsKeyPressed(ImGuiKey_X, false);
    if(noteShortcuts && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !pianoSelectedNoteIndices.empty() &&
       (cutNotes || ImGui::IsKeyPressed(ImGuiKey_C, false))) {
        pianoNoteClipboard() = copyPianoNotes(*lane, pianoSelectedNoteIndices);
        if(cutNotes) {
            for(auto it = pianoSelectedNoteIndices.rbegin(); it != pianoSelectedNoteIndices.rend(); ++it)
                if(*it >= 0 && *it < static_cast<int>(lane->pianoNotes.size())) lane->pianoNotes.erase(lane->pianoNotes.begin() + *it);
            pianoSelectedNoteIndices.clear();
        }
    }
    // Cmd+V: they land with the first one at the mouse (on the grid), selected.
    if(noteShortcuts && hovered && !pianoNoteClipboard().empty() && pianoDragMode == PianoDragMode::None &&
       ImGui::IsKeyPressed(ImGuiKey_V, false)) {
        pianoSelectedNoteIndices = pastePianoNotes(*lane, pianoNoteClipboard(), snappedSource);
    }
    auto forSelectedNotes = [&](const std::function<void(ofxOceanodeTimelinePianoNote&)>& change) {
        for(int index : pianoSelectedNoteIndices)
            if(index >= 0 && index < static_cast<int>(lane->pianoNotes.size())) change(lane->pianoNotes[index]);
    };
    // G: the selected notes become slide notes, or notes again (as the first one turns).
    if(ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && (hovered || valueStripHovered) &&
       !pianoSelectedNoteIndices.empty() && !ImGui::IsAnyItemActive() && !ImGui::GetIO().WantTextInput &&
       !ImGui::GetIO().KeyCtrl && !ImGui::GetIO().KeySuper && !ImGui::GetIO().KeyAlt && !ImGui::GetIO().KeyShift &&
       ImGui::IsKeyPressed(ImGuiKey_G, false)) {
        bool slide = true;
        for(int index : pianoSelectedNoteIndices)
            if(index >= 0 && index < static_cast<int>(lane->pianoNotes.size())) { slide = !lane->pianoNotes[index].slide; break; }
        forSelectedNotes([&](ofxOceanodeTimelinePianoNote& note) { note.slide = slide; });
    }
    if(ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
       !pianoSelectedNoteIndices.empty() && !ImGui::IsAnyItemActive() &&
       !ImGui::GetIO().WantTextInput &&
       (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false))) {
        std::vector<int> sortedSelection(pianoSelectedNoteIndices.begin(), pianoSelectedNoteIndices.end());
        std::sort(sortedSelection.rbegin(), sortedSelection.rend());
        for(int index : sortedSelection) {
            if(index >= 0 && index < static_cast<int>(lane->pianoNotes.size()))
                lane->pianoNotes.erase(lane->pianoNotes.begin() + index);
        }
        pianoSelectedNoteIndices.clear();
    }
    // The chance curve over the PROB strip, while the Lane tab's "Edit chance
    // curve" is on (the strip's label says which is edited). The label is not
    // a button: a note at the clip's start has its handles under it.
    const bool chanceCurveInput = chanceCurveEdit;
    if(chanceCurveInput) {
        // The curve edited (the chance curve, 0..1, or a tool's, in its range).
        const bool tool = editedToolCurve != nullptr;
        const float low = tool ? editedToolCurve->valueMin : 0.0f;
        const float span = tool ? std::max(1e-6f, editedToolCurve->valueMax - editedToolCurve->valueMin) : 1.0f;
        auto editedPoints = [&]() -> std::vector<ofxOceanodeTimelineCurvePoint>* {
            if(tool) return &editedToolCurve->curvePoints;
            return ofxOceanodeTimelineHasPianoChanceCurve(*lane) ? &lane->pianoChanceCurve.front().curvePoints : nullptr;
        };
        const float chanceHeight = std::max(1.0f, probabilityBottom - probabilityTop - 3.0f * geometryScale);
        auto chanceValueAt = [&](float y) { return low + ofClamp((probabilityBottom - y) / chanceHeight, 0.0f, 1.0f) * span; };
        auto chanceBeat = [&](double beat) {
            return std::max(0.0, std::min(content, ofxOceanodeTimelineLaneEditorUi::snapSourceBeat(view, *clip, beat)));
        };
        const std::string what = tool ? editedToolCurve->name + " curve" : std::string("Chance curve");
        if(pianoChanceDragPoint < 0 && probabilityHovered && pianoDragMode == PianoDragMode::None) {
            // The point under the mouse, in any repeat shown.
            int hit = -1;
            if(const auto* points = editedPoints()) {
                float nearest = 7.0f;
                for(int cycle = firstCycle; cycle <= lastCycle; ++cycle)
                    for(size_t index = 0; index < points->size(); ++index) {
                        const float x = timelineMin.x + beatOffset(sourceToTimelineBeat(*clip, (*points)[index].beat, cycle));
                        const float y = probabilityBottom - ofClamp(((*points)[index].value - low) / span, 0.0f, 1.0f) * chanceHeight;
                        const float distance = std::hypot(mouse.x - x, mouse.y - y);
                        if(distance < nearest) { nearest = distance; hit = static_cast<int>(index); }
                    }
            }
            ImGui::SetTooltip("%s", (what + (hit >= 0 ? ": drag to move this point, right-click to remove it."
                                                   : tool ? ": click to add a point. Each step of the arpeggio takes its value where it plays."
                                                          : ": click to add a point. Each note's probability is multiplied by the curve where the note starts.")).c_str());
            if(ImGui::IsMouseClicked(ImGuiMouseButton_Right) && hit >= 0) {
                if(tool) {
                    auto& curve = *editedToolCurve;
                    // (A tool curve keeps one point at least: its x removes it.)
                    if(curve.curvePoints.size() > 1) {
                        curve.curvePoints.erase(curve.curvePoints.begin() + hit);
                        curve.curveTensions.resize(curve.curvePoints.size() - 1);
                    }
                } else {
                    auto& curve = lane->pianoChanceCurve.front();
                    curve.curvePoints.erase(curve.curvePoints.begin() + hit);
                    if(curve.curvePoints.empty()) lane->pianoChanceCurve.clear();
                    else curve.curveTensions.resize(curve.curvePoints.size() - 1);
                }
            } else if(ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                auto& curve = tool ? *editedToolCurve : ofxOceanodeTimelineEnsurePianoChanceCurve(*lane, content);
                if(hit < 0) {
                    const ofxOceanodeTimelineCurvePoint point{chanceBeat(sourceBeat), chanceValueAt(mouse.y)};
                    const auto at = std::upper_bound(curve.curvePoints.begin(), curve.curvePoints.end(), point.beat,
                        [](double beat, const auto& existing) { return beat < existing.beat; });
                    hit = static_cast<int>(at - curve.curvePoints.begin());
                    curve.curvePoints.insert(at, point);
                    curve.curveTensions.resize(curve.curvePoints.size() - 1);
                }
                pianoChanceDragPoint = hit;
                pianoChanceDragLaneId = lane->id;
            }
        }
        if(pianoChanceDragPoint >= 0) {
            auto* points = editedPoints();
            if(pianoChanceDragLaneId == lane->id && ImGui::IsMouseDown(ImGuiMouseButton_Left) && points != nullptr &&
               pianoChanceDragPoint < static_cast<int>(points->size())) {
                auto& list = *points;
                const double minimum = pianoChanceDragPoint > 0 ? list[pianoChanceDragPoint - 1].beat : 0.0;
                const double maximum = pianoChanceDragPoint + 1 < static_cast<int>(list.size())
                    ? list[pianoChanceDragPoint + 1].beat : content;
                list[pianoChanceDragPoint].beat = std::max(minimum, std::min(std::max(minimum, maximum), chanceBeat(sourceBeat)));
                list[pianoChanceDragPoint].value = chanceValueAt(mouse.y);
                if(tool) ImGui::SetTooltip("%s: %.2f", editedToolCurve->name.c_str(), list[pianoChanceDragPoint].value);
                else ImGui::SetTooltip("%.0f%%", list[pianoChanceDragPoint].value * 100.0f);
            } else pianoChanceDragPoint = -1;
        }
    } else if(!ImGui::IsMouseDown(ImGuiMouseButton_Left)) pianoChanceDragPoint = -1;
    if(valueStripHovered && !(chanceCurveEdit && hoveredField == 1)) {
        const char* fieldNames[] = {hoveredExpression != nullptr ? hoveredExpression->name.c_str() : "velocity", "probability", "mutation"};
        ImGui::SetTooltip("%sDrag a selected handle to scale the selection proportionally. Drag across other handles to paint %s.\nRight-click for a numeric value (on a selected note's handle: for every selected note).",
                          hoveredField == 2 ? "Mutation: chance the note plays changed by the lane's Mutate rules, rolled every repeat.\n" : "",
                          fieldNames[hoveredField]);
        // The gesture stays with the strip it began in.
        if(ImGui::IsMouseClicked(ImGuiMouseButton_Right) || ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            pianoValueExpression = hoveredExpression != nullptr ? hoveredExpression->id : std::string();
        if(ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            pianoNumericNoteIndex = hitPianoValueHandle();
            // Handles of notes starting together share a spot: with several
            // notes selected, a selected one of them is the one meant.
            if(pianoNumericNoteIndex >= 0 && pianoSelectedNoteIndices.size() > 1 &&
               pianoSelectedNoteIndices.count(pianoNumericNoteIndex) == 0) {
                const double start = lane->pianoNotes[pianoNumericNoteIndex].startBeat;
                for(int index : pianoSelectedNoteIndices)
                    if(index >= 0 && index < static_cast<int>(lane->pianoNotes.size()) &&
                       std::abs(lane->pianoNotes[index].startBeat - start) < 1e-6) { pianoNumericNoteIndex = index; break; }
            }
            if(pianoNumericNoteIndex >= 0) {
                pianoNumericField = hoveredField == 0 ? PianoNumericField::Velocity
                    : hoveredField == 1 ? PianoNumericField::Probability : PianoNumericField::Mutation;
                pianoNumericValue = noteValue(lane->pianoNotes[pianoNumericNoteIndex], hoveredField);
                ImGui::OpenPopup("Piano note value");
            }
        } else if(ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            pianoDragNoteIndex = hitPianoValueHandle();
            pianoDragMode = hoveredField == 0 ? PianoDragMode::Velocity
                : hoveredField == 1 ? PianoDragMode::Probability : PianoDragMode::Mutation;
            pianoValuePaintPreviousMouse = mouse;
            pianoValueSnapshot.clear();
            if(pianoDragNoteIndex >= 0 && pianoSelectedNoteIndices.count(pianoDragNoteIndex) &&
               pianoSelectedNoteIndices.size() > 1) {
                pianoValueAnchor = noteValue(lane->pianoNotes[pianoDragNoteIndex], hoveredField);
                pianoValueStartMouseY = mouse.y;
                for(int index : pianoSelectedNoteIndices) {
                    if(index >= 0 && index < static_cast<int>(lane->pianoNotes.size()))
                        pianoValueSnapshot.emplace_back(index, noteValue(lane->pianoNotes[index], hoveredField));
                }
            }
            if(pianoDragNoteIndex >= 0 && pianoSelectedNoteIndices.count(pianoDragNoteIndex) == 0) {
                pianoSelectedNoteIndices.clear();
                pianoSelectedNoteIndices.insert(pianoDragNoteIndex);
            }
        }
    }
    if(pianoDragNoteIndex >= 0 && pianoDragNoteIndex < static_cast<int>(lane->pianoNotes.size()) && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        auto& note = lane->pianoNotes[pianoDragNoteIndex];
        if(pianoDragMode == PianoDragMode::Resize) {
            const double end = pianoSnap ? std::round(sourceBeat / grid) * grid : sourceBeat;
            const double anchorDuration = std::max(minNoteBeats, end - note.startBeat);
            const auto anchorEntry = std::find_if(pianoDragSnapshot.begin(), pianoDragSnapshot.end(),
                [&](const auto& entry) { return entry.index == pianoDragNoteIndex; });
            if(pianoInsertionDrag || pianoDragSnapshot.size() <= 1 || anchorEntry == pianoDragSnapshot.end()) {
                note.durationBeats = anchorDuration;
            } else {
                const double delta = anchorDuration - anchorEntry->durationBeats;
                for(const auto& entry : pianoDragSnapshot) {
                    if(entry.index < 0 || entry.index >= static_cast<int>(lane->pianoNotes.size())) continue;
                    lane->pianoNotes[entry.index].durationBeats = std::max(minNoteBeats, entry.durationBeats + delta);
                }
            }
        } else if(pianoDragMode == PianoDragMode::Move) {
            // Move every selected note by the same delta from where it
            // started the drag, rather than snapping each one straight
            // to the mouse -- that's what keeps a multi-note selection's
            // shape intact while dragging it.
            const double newAnchorStart = sourceBeat - pianoDragBeatOffset;
            const double snappedAnchorStart = std::max(0.0, pianoSnap
                ? std::round(newAnchorStart / grid) * grid : newAnchorStart);
            const double deltaBeat = snappedAnchorStart - pianoDragAnchorStartBeat;
            const int deltaPitch = pitch - pianoDragAnchorPitch;
            for(const auto& entry : pianoDragSnapshot) {
                if(entry.index < 0 || entry.index >= static_cast<int>(lane->pianoNotes.size())) continue;
                auto& dragged = lane->pianoNotes[entry.index];
                dragged.startBeat = std::max(0.0, entry.startBeat + deltaBeat);
                dragged.pitch = snapToPianoScale(*lane, ofClamp(entry.pitch + deltaPitch, lowPitch, highPitch), lowPitch, highPitch);
                if(deltaPitch != 0 || deltaBeat != 0.0)
                    dragged.pitch = std::clamp(harmonySnap(dragged.startBeat, dragged.pitch), lowPitch, highPitch);
            }
        } else if(pianoDragMode == PianoDragMode::Stretch) {
            // Every start and end scaled from the origin, then on the grid
            // (always: Shift+drag quantizes), at least one grid step long.
            const double factor = std::max(0.0, (sourceBeat - pianoStretchOrigin) /
                                                std::max(1e-6, pianoStretchGrab - pianoStretchOrigin));
            auto onGrid = [&](double beat) { return std::round(beat / grid) * grid; };
            for(const auto& entry : pianoDragSnapshot) {
                if(entry.index < 0 || entry.index >= static_cast<int>(lane->pianoNotes.size())) continue;
                auto& stretched = lane->pianoNotes[entry.index];
                const double start = std::max(0.0, onGrid(pianoStretchOrigin + (entry.startBeat - pianoStretchOrigin) * factor));
                double end = onGrid(pianoStretchOrigin + (entry.startBeat + entry.durationBeats - pianoStretchOrigin) * factor);
                if(end < start + grid) end = start + grid;
                stretched.startBeat = start;
                stretched.durationBeats = end - start;
            }
            ImGui::SetTooltip("Stretch x %.2f (on the grid)", factor);
        }
    }
    // Live edit sound: the note drawn or grabbed sounds while the mouse is held.
    if(lane->pianoLiveEditSound && ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
       (pianoDragMode == PianoDragMode::Move || pianoDragMode == PianoDragMode::Resize ||
        pianoDragMode == PianoDragMode::Stretch) &&
       pianoDragNoteIndex >= 0 && pianoDragNoteIndex < static_cast<int>(lane->pianoNotes.size())) {
        // The grabbed note first, then every other note the drag carries, so
        // moving a chord sounds all of it (resizing sounds only the grabbed one).
        std::vector<int> monitorPitches{lane->pianoNotes[pianoDragNoteIndex].pitch};
        if(pianoDragMode == PianoDragMode::Move) {
            for(const auto& entry : pianoDragSnapshot) {
                if(entry.index < 0 || entry.index >= static_cast<int>(lane->pianoNotes.size())) continue;
                const int notePitch = lane->pianoNotes[entry.index].pitch;
                if(std::find(monitorPitches.begin(), monitorPitches.end(), notePitch) == monitorPitches.end())
                    monitorPitches.push_back(notePitch);
            }
        }
        if(editPreviewActive && editPreviewPitches != monitorPitches) {
            // New pitches strike again: drop the gate for a frame so the
            // instrument sees an edge, then sound them.
            timeline.clearLiveOverride(context.sequence, editPreviewTrackId, editPreviewGateId);
            editPreviewActive = false;
            editPreviewRetriggerFrame = ImGui::GetFrameCount();
        } else if(!editPreviewActive && ImGui::GetFrameCount() != editPreviewRetriggerFrame) {
            timeline.setPianoChordPreview(context.sequence, track.id, clip->id, lane->id, monitorPitches);
            editPreviewActive = true;
            editPreviewTrackId = track.id; editPreviewClipId = clip->id; editPreviewLaneId = lane->id;
            editPreviewGateId = lane->pianoGateBindingId; editPreviewPitchId = lane->pianoPitchBindingId;
            editPreviewPitches = monitorPitches;
        }
    }
    const int paintField = pianoDragMode == PianoDragMode::Velocity ? 0
        : pianoDragMode == PianoDragMode::Probability ? 1 : pianoDragMode == PianoDragMode::Mutation ? 2 : -1;
    if(paintField >= 0 &&
       (ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::IsMouseReleased(ImGuiMouseButton_Left))) {
        const auto* paintStrip = paintField == 0 ? expressionStrip(pianoValueExpression) : nullptr;
        const float top = paintStrip != nullptr ? paintStrip->top : paintField == 0 ? velocityTop : paintField == 1 ? probabilityTop : mutationTop;
        const float bottom = paintStrip != nullptr ? paintStrip->bottom : paintField == 0 ? velocityBottom : paintField == 1 ? probabilityBottom : mutationBottom;
        if(!pianoValueSnapshot.empty()) {
            const float delta = (pianoValueStartMouseY - mouse.y) / std::max(1.0f, bottom - top - 3.0f * geometryScale);
            const float anchor = ofClamp(pianoValueAnchor + delta, 0.0f, 1.0f);
            for(const auto& entry : pianoValueSnapshot) {
                if(entry.first < 0 || entry.first >= static_cast<int>(lane->pianoNotes.size())) continue;
                auto& note = lane->pianoNotes[entry.first];
                // A zero anchor has no ratio; use a shared offset to raise it from zero.
                const float value = ofClamp(pianoValueAnchor > 0.0f
                    ? entry.second * anchor / pianoValueAnchor : entry.second + anchor, 0.0f, 1.0f);
                noteValue(note, paintField) = value;
            }
        } else {
            const float dx = mouse.x - pianoValuePaintPreviousMouse.x;
            const float x1 = std::min(mouse.x, pianoValuePaintPreviousMouse.x);
            const float x2 = std::max(mouse.x, pianoValuePaintPreviousMouse.x);
            // Interpolate the entire stroke segment, including handles skipped by
            // a fast mouse movement and all notes of a chord at the same beat.
            const float radius = std::abs(dx) < 1.0f ? 8.0f : 0.0f;
            for(int cycle = firstCycle; cycle <= lastCycle; ++cycle) {
                for(auto& note : lane->pianoNotes) {
                    const float x = timelineMin.x + beatOffset(sourceToTimelineBeat(*clip, note.startBeat, cycle)) + 3.0f;
                    if(x < left || x > right || x < x1 - radius || x > x2 + radius) continue;
                    const float t = std::abs(dx) < 1.0f ? 1.0f : ofClamp((x - pianoValuePaintPreviousMouse.x) / dx, 0.0f, 1.0f);
                    const float y = pianoValuePaintPreviousMouse.y + t * (mouse.y - pianoValuePaintPreviousMouse.y);
                    const float value = ofClamp((bottom - y) / std::max(1.0f, bottom - top - 3.0f * geometryScale), 0.0f, 1.0f);
                    noteValue(note, paintField) = value;
                }
            }
        }
        pianoValuePaintPreviousMouse = mouse;
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    }
    if(ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        pianoDragMode = PianoDragMode::None;
        pianoInsertionDrag = false;
        pianoDragNoteIndex = -1;
        pianoDragSnapshot.clear();
        pianoValueSnapshot.clear();
    }
    // A note's properties (right-click on it): the whole selection's, when
    // the note is one of several selected.
    if(ImGui::BeginPopup("Piano note menu")) {
        // Its note is always selected: once it isn't (Delete, Cmd+X), the
        // index may name another note, so the menu closes.
        if(pianoMenuNoteIndex >= 0 && pianoMenuNoteIndex < static_cast<int>(lane->pianoNotes.size()) &&
           pianoSelectedNoteIndices.count(pianoMenuNoteIndex) > 0) {
            const bool several = pianoSelectedNoteIndices.size() > 1;
            auto change = [&](const std::function<void(ofxOceanodeTimelinePianoNote&)>& edit) {
                if(several) forSelectedNotes(edit);
                else edit(lane->pianoNotes[pianoMenuNoteIndex]);
            };
            const auto shown = lane->pianoNotes[pianoMenuNoteIndex];
            if(several) ImGui::Text("%d piano notes", static_cast<int>(pianoSelectedNoteIndices.size()));
            else ImGui::TextUnformatted("Piano note");
            contextMenuSection(several ? "Properties (selected notes)" : "Properties");
            bool slide = shown.slide;
            if(ImGui::Checkbox("Slide", &slide)) change([&](ofxOceanodeTimelinePianoNote& note) { note.slide = slide; });
            if(ImGui::IsItemHovered())
                ImGui::SetTooltip("A slide note plays no note of its own: over its length, the notes sounding when it starts\n"
                                  "glide to its pitch and to its note handle values, and stay there. Also key G.");
            auto amount = [&](const char* label, float ofxOceanodeTimelinePianoNote::*field) {
                float value = shown.*field;
                ImGui::SetNextItemWidth(110.0f);
                if(ImGui::SliderFloat(label, &value, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp))
                    change([&](ofxOceanodeTimelinePianoNote& note) { note.*field = value; });
            };
            amount("Velocity", &ofxOceanodeTimelinePianoNote::velocity);
            amount("Probability", &ofxOceanodeTimelinePianoNote::probability);
            amount("Mutation", &ofxOceanodeTimelinePianoNote::mutation);
            ImGui::Separator();
            // The harmony from these notes: a chord wherever what sounds changes.
            if(ImGui::MenuItem(several ? "Chords from these notes" : "Chord from this note")) {
                std::vector<ofxOceanodeTimelineHarmonyTheory::HeldNote> held;
                auto take = [&](const ofxOceanodeTimelinePianoNote& note) {
                    const double start = ofxOceanodeTimelineClipTime::sourceToTimelineBeat(*clip, note.startBeat, 0);
                    const double end = ofxOceanodeTimelineClipTime::sourceToTimelineBeat(*clip, note.startBeat + note.durationBeats, 0);
                    if(!note.slide) held.push_back({start, std::max(1.0 / 64.0, end - start), note.pitch});
                };
                if(several) { for(int index : pianoSelectedNoteIndices) if(index >= 0 && index < static_cast<int>(lane->pianoNotes.size())) take(lane->pianoNotes[index]); }
                else take(lane->pianoNotes[pianoMenuNoteIndex]);
                timeline.beginTimelineEdit(sequence);
                sequence.harmony.shown = true;
                if(sequence.harmony.keys.empty()) sequence.harmony.keys.push_back({0.0, 0, 0});
                for(const auto& chord : ofxOceanodeTimelineHarmonyTheory::chordsFromNotes(held))
                    ofxOceanodeTimelineHarmonyTheory::putChord(sequence.harmony, chord);
            }
            if(ImGui::IsItemHovered())
                ImGui::SetTooltip("Writes the Harmony track's chords from these notes: one where what sounds changes\n(passing notes shorter than a quarter join the chord before).");
            ImGui::TextDisabled(several ? "Delete key: remove them" : "Delete key: remove it");
        } else ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if(ImGui::BeginPopup("Piano note value")) {
        if(pianoNumericNoteIndex >= 0 &&
           pianoNumericNoteIndex < static_cast<int>(lane->pianoNotes.size()) &&
           pianoNumericField != PianoNumericField::None) {
            // A selected note's handle sets the whole selection's.
            const bool inSelection = pianoSelectedNoteIndices.count(pianoNumericNoteIndex) > 0 &&
                                     pianoSelectedNoteIndices.size() > 1;
            if(inSelection) ImGui::Text("%d piano notes", static_cast<int>(pianoSelectedNoteIndices.size()));
            else ImGui::TextUnformatted("Piano note");
            contextMenuSection(inSelection ? "Value (selected notes)" : "Value");
            ImGui::SetNextItemWidth(110.0f);
            const int field = pianoNumericField == PianoNumericField::Velocity ? 0
                : pianoNumericField == PianoNumericField::Probability ? 1 : 2;
            const auto* numericStrip = expressionStrip(pianoValueExpression);
            const char* labels[] = {numericStrip != nullptr ? numericStrip->name.c_str() : "Velocity", "Probability", "Mutation"};
            if(ImGui::InputFloat(labels[field], &pianoNumericValue, 0.01f, 0.1f, "%.3f")) {
                pianoNumericValue = ofClamp(pianoNumericValue, 0.0f, 1.0f);
                if(inSelection) forSelectedNotes([&](ofxOceanodeTimelinePianoNote& note) { noteValue(note, field) = pianoNumericValue; });
                else noteValue(lane->pianoNotes[pianoNumericNoteIndex], field) = pianoNumericValue;
            }
            if(field == 2) {
                // The note's mutation group; a selected note moves the whole selection.
                contextMenuSection(inSelection ? "Group (selected notes)" : "Group");
                auto assign = [&](int group) {
                    if(inSelection) {
                        for(int index : pianoSelectedNoteIndices)
                            if(index >= 0 && index < static_cast<int>(lane->pianoNotes.size()))
                                lane->pianoNotes[index].mutationGroup = group;
                    } else lane->pianoNotes[pianoNumericNoteIndex].mutationGroup = group;
                };
                const int current = lane->pianoNotes[pianoNumericNoteIndex].mutationGroup;
                for(int group = 0; group <= static_cast<int>(lane->mutationGroups.size()); ++group) {
                    if(group > 0) ImGui::SameLine(0.0f, 3.0f);
                    if(mutationGroupChip(group, group == current)) assign(group);
                }
                if(static_cast<int>(lane->mutationGroups.size()) + 1 < kMaxMutationGroups) {
                    ImGui::SameLine(0.0f, 3.0f);
                    if(ImGui::SmallButton("+##newMutationGroup")) {
                        lane->mutationGroups.push_back({lane->mutation, 0});
                        assign(static_cast<int>(lane->mutationGroups.size()));
                    }
                    if(ImGui::IsItemHovered()) ImGui::SetTooltip("New group (follows A until changed in the Mutate tab)");
                }
            }
        }
        ImGui::EndPopup();
    }
    } // isFocused (piano roll interaction)

}

void ofxOceanodeTimelinePianoRollEditor::updateMonitoring(ofxOceanodeTimelineManager& timeline, ofxOceanodeTimelineSequence& sequence,
                                                         const std::string& activeLaneId) {
    if(!editPreviewActive) return;
    const auto* lane = timeline.getLane(sequence, editPreviewTrackId, editPreviewClipId, editPreviewLaneId);
    if(ImGui::IsMouseDown(ImGuiMouseButton_Left) && lane != nullptr && lane->pianoLiveEditSound &&
       activeLaneId == editPreviewLaneId && pianoDragMode != PianoDragMode::None) return;
    timeline.clearLiveOverride(sequence, editPreviewTrackId, editPreviewGateId);
    timeline.clearLiveOverride(sequence, editPreviewTrackId, editPreviewPitchId);
    editPreviewActive = false;
    editPreviewPitches.clear();
}

void ofxOceanodeTimelinePianoRollEditor::clearSelection() {
    pianoSelectedNoteIndices.clear();
    pianoDragSnapshot.clear();
    pianoValueSnapshot.clear();
    pianoDragMode = PianoDragMode::None;
    pianoInsertionDrag = false;
    pianoDragNoteIndex = -1;
    pianoMarqueeActive = false;
}

void ofxOceanodeTimelinePianoRollEditor::forgetTrack(const std::string& trackId) {
    if(pianoKeyboardPreviewTrackId != trackId) return;
    pianoKeyboardPreviewActive = false;
    pianoKeyboardPreviewTrackId.clear();
    pianoKeyboardPreviewGateBindingId.clear();
    pianoKeyboardPreviewPitchBindingId.clear();
    pianoKeyboardPreviewPitch = -1;
}

void ofxOceanodeTimelinePianoRollEditor::drawPreview(const ofxOceanodeTimelineClipPreview& preview) const {
    const auto& clip = preview.clip;
    const auto* lane = preview.lane;
    const auto& min = preview.min;
    const auto& max = preview.max;
    const float left = preview.left, right = preview.right;
    const int firstVisibleCycle = preview.firstVisibleCycle, lastVisibleCycle = preview.lastVisibleCycle;
    auto beatOffset = [&](double beat) { return preview.view.beatToPixels(beat); };
    ImDrawList* dl = ImGui::GetWindowDrawList();

    const int cycles = clip.repeatContent ? static_cast<int>(std::ceil(clip.durationBeats / cycleDuration(clip))) : 1;
    // The space it has: a lane of a clip with several lanes gets a band of the row, which may be a few pixels.
    // The margins and the notes' thickness shrink with it, so the notes show in a short band too.
    const float bandHeight = max.y - min.y;
    const float inset = bandHeight < 18.0f ? 1.0f : 3.0f;
    const float noteHeight = std::clamp(bandHeight / 5.0f, 2.0f, 5.0f);
    auto noteY = [&](int pitch) { return max.y - inset - noteHeight - (pitch % 12) / 12.0f * std::max(0.0f, bandHeight - 2.0f * inset - noteHeight); };
    dl->PushClipRect(ImVec2(left + 1.0f, min.y + inset), ImVec2(right - 1.0f, max.y - inset), true);
    const float drawnLeft = dl->GetClipRectMin().x, drawnRight = dl->GetClipRectMax().x;
    // The notes of the pass the timeline is in, exactly as they play (a
    // generator's draw of this pass, mutations): the ones that sound are
    // bright, the ones that a chance, a phrase or another track leaves out
    // are faint, and a note whose swell stays down is hollow. Laid out again
    // when the pass changes (the loop wraps, a seek, a chance control, an edit).
    // A phrase of the track's own that does not play is darkened.
    for(const auto& phrase : preview.timeline.trackPhrasesInPass(preview.sequence, preview.track, clip)) {
        const float px1 = min.x + beatOffset(std::max(phrase.start, clip.startBeat));
        const float px2 = min.x + beatOffset(std::min(phrase.end, clip.startBeat + clip.durationBeats));
        if(px2 < drawnLeft || px1 > drawnRight) continue;
        if(!phrase.plays) dl->AddRectFilled(ImVec2(px1, min.y + 3.0f), ImVec2(px2, max.y - 3.0f), IM_COL32(0, 0, 0, 120));
        if(phrase.start > clip.startBeat + 1e-6) dl->AddLine(ImVec2(px1, min.y + 3.0f), ImVec2(px1, max.y - 3.0f), previewInk(preview, 70), 1.0f);
    }
    for(int cycle = firstVisibleCycle; cycle < cycles && cycle <= lastVisibleCycle; ++cycle) {
        for(const auto& played : preview.timeline.pianoPassNotes(preview.sequence, preview.track, clip, *lane, cycle)) {
            const auto& note = played.note;
            if(note.slide) continue;
            const float nx1 = min.x + beatOffset(sourceToTimelineBeat(clip, note.startBeat, cycle));
            const float nx2 = min.x + beatOffset(sourceToTimelineBeat(clip, note.startBeat + note.durationBeats, cycle));
            if(std::max(nx1, nx2) + 2.0f < drawnLeft || std::min(nx1, nx2) - 2.0f > drawnRight) continue;   // fully clipped
            const float ny = noteY(note.pitch) + 3.0f;   // (the rectangles below run from ny - 3)
            if(!played.sounds) {
                // Why not: in the colour of the track that holds it back (filled) or has the floor (hollow);
                // its own chance, its phrase or the timeline's Density: faint.
                const auto* other = played.by.empty() ? nullptr : preview.timeline.getTrack(preview.sequence, played.by);
                if(other == nullptr) dl->AddRectFilled(ImVec2(nx1, ny - 3.0f), ImVec2(nx2, ny - 3.0f + noteHeight), previewInk(preview, played.why == 2 || played.why == 5 || played.why == 6 ? 24 : 40), 1.0f);
                else if(played.why == 3) dl->AddRect(ImVec2(nx1, ny - 3.0f), ImVec2(std::max(nx2, nx1 + 2.0f), ny - 3.0f + noteHeight), IM_COL32(other->color.r, other->color.g, other->color.b, 170), 1.0f);
                else dl->AddRectFilled(ImVec2(nx1, ny - 3.0f), ImVec2(nx2, ny - 3.0f + noteHeight), IM_COL32(other->color.r, other->color.g, other->color.b, 120), 1.0f);
            }
            else if(!played.swells) dl->AddRect(ImVec2(nx1, ny - 3.0f), ImVec2(std::max(nx2, nx1 + 2.0f), ny - 3.0f + noteHeight), previewInk(preview, 150), 1.0f);
            else dl->AddRectFilled(ImVec2(nx1, ny - 3.0f), ImVec2(nx2, ny - 3.0f + noteHeight), previewInk(preview, 215), 1.0f);
        }
    }
    dl->PopClipRect();
    return;

}
