// Persistence: timeline.json, clip files and presets.

#include "Timeline/ofxOceanodeTimeline.h"

#include "Managers/ofxOceanodeContainer.h"
#include "Managers/PresetSaveCleanup.h"
#include "ofxOceanodeParameter.h"
#include "Nodes/ofxOceanodeNodeModel.h"
#include "Nodes/Default_Nodes/Base/baseOscillator.h"

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <cctype>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <locale.h>
#include <cstring>
#if defined(__APPLE__)
#include <xlocale.h>
#endif
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <set>
#include <type_traits>
#include "Timeline/ofxOceanodeTimelineInternal.h"
#include "Timeline/ofxOceanodeTimelineSampleEmbedding.h"
#include "Timeline/ofxOceanodeTimelineTempoWander.h"
#include "Timeline/ofxOceanodeTimelineTempoLfo.h"

using namespace ofxOceanodeTimelineDetail;

namespace {

// Bumped when the shape of the document changes in a way a reader has to
// know about. Every field is parsed with its own default, so an older file
// loads without any version test; this exists to notice a file written by a
// NEWER build, where a silent partial load would be the wrong answer.
// 6 clip groups, 7 wave tracks, 8 self-contained LFO clips,
// 9 preset-backed editor zoom and horizontal position,
// 10 state-capture curve clips, 11 persisted timeline timebase, 12 Number lanes,
// 13 several timelines per canvas, 14 a clock source per timeline,
// 15 equal timelines per canvas: no default one, every timeline in
// "timelines" with its id (a document before 15 is upgraded on load, its
// top-level timeline becoming "tl_1": see upgradeTimelineDocument).
constexpr float kDefaultTimelinePixelsPerSecond = 140.0f;
constexpr float kMinTimelinePixelsPerSecond = 0.25f;
constexpr float kMaxTimelinePixelsPerSecond = 600.0f;

// A view (zoom, scroll, column width, row height) as the preset keeps it.
ofJson viewToJson(const ofxOceanodeTimelineViewState& view) {
    return {
        {"pixelsPerSecond", view.pixelsPerSecond},
        {"labelWidth", view.labelWidth},
        {"trackHeight", view.trackHeight},
        {"scrollX", view.scrollX},
        {"harmonyUnfolded", view.harmonyUnfolded}
    };
}
void viewFromJson(const ofJson& json, ofxOceanodeTimelineViewState& view) {
    if(!json.is_object()) return;
    view.pixelsPerSecond = ofClamp(json.value("pixelsPerSecond", kDefaultTimelinePixelsPerSecond),
                                   kMinTimelinePixelsPerSecond, kMaxTimelinePixelsPerSecond);
    view.scrollX = std::max(0.0f, json.value("scrollX", 0.0f));
    view.labelWidth = ofClamp(json.value("labelWidth", 280.0f), 200.0f, 520.0f);
    view.trackHeight = ofClamp(json.value("trackHeight", kMinTrackHeight), kMinTrackHeight, kMaxTrackHeight);
    view.harmonyUnfolded = json.value("harmonyUnfolded", false);
}

// A window's Edge tool, by name (a file without one keeps the default, Trim).
const char* endEditToString(ofxOceanodeTimelineEndEdit tool) {
    switch(tool) {
        case ofxOceanodeTimelineEndEdit::Trim: return "Trim";
        case ofxOceanodeTimelineEndEdit::Stretch: return "Stretch";
        default: return "Repeat";
    }
}
ofxOceanodeTimelineEndEdit endEditFromString(const std::string& tool) {
    if(tool == "Trim") return ofxOceanodeTimelineEndEdit::Trim;
    if(tool == "Stretch") return ofxOceanodeTimelineEndEdit::Stretch;
    return ofxOceanodeTimelineEndEdit::Repeat;
}

// Drum Grid lane data. Format 2: hits at beat positions. Files without a
// format hold the first, index-based shape (steps x beatsPerStep), converted
// on load so they play exactly as before.
// An LFO lane's control sublanes: only what a control uses (its Curve data,
// its playback switches and the lfo* settings).
ofJson lfoControlsToJson(const ofxOceanodeTimelineLane& lane) {
    ofJson controls = ofJson::array();
    for(const auto& control : lane.lfoControls) {
        ofJson json;
        json["parameter"] = control.lfoParameter;
        json["name"] = control.name;
        json["muted"] = control.muted;
        json["solo"] = control.solo;
        json["chance"] = control.chance;
        json["valueMin"] = control.valueMin;
        json["valueMax"] = control.valueMax;
        json["interpolation"] = control.curveInterpolation;
        json["value"] = control.lfoValue;
        json["snap"] = control.lfoSnap;
        json["snapMode"] = control.lfoSnapMode;
        json["valueQuantizeSteps"] = control.valueQuantizeSteps;
        json["valueSnap"] = control.valueSnap;
        json["points"] = ofJson::array();
        for(const auto& point : control.curvePoints) json["points"].push_back({{"beat", point.beat}, {"value", point.value}});
        json["tensions"] = ofJson::array();
        for(const auto& tension : control.curveTensions)
            json["tensions"].push_back({{"inflection", tension.inflection}, {"steepness", tension.steepness}});
        controls.push_back(std::move(json));
    }
    return controls;
}

void lfoControlsFromJson(const ofJson& json, ofxOceanodeTimelineLane& lane) {
    lane.lfoControls.clear();
    if(!json.is_array()) return;
    for(const auto& controlJson : json) {
        if(!controlJson.is_object()) continue;
        const auto* definition = lfoParameterDefinition(controlJson.value("parameter", std::string()));
        if(definition == nullptr) continue;
        if(std::any_of(lane.lfoControls.begin(), lane.lfoControls.end(),
                       [&](const auto& c) { return c.lfoParameter == definition->id; })) continue;
        ofxOceanodeTimelineLane control;
        control.type = ofxOceanodeTimelineLaneType::Curve;
        control.lfoParameter = definition->id;
        control.name = controlJson.value("name", std::string(definition->name));
        control.muted = controlJson.value("muted", false);
        control.solo = controlJson.value("solo", false);
        control.chance = ofClamp(controlJson.value("chance", 1.0f), 0.0f, 1.0f);
        control.valueMin = controlJson.value("valueMin", definition->minimum);
        control.valueMax = controlJson.value("valueMax", definition->maximum);
        control.curveInterpolation = controlJson.value("interpolation", std::string("Linear"));
        if(control.curveInterpolation != "Value" && control.curveInterpolation != "Step" &&
           control.curveInterpolation != "Linear" && control.curveInterpolation != "Log / Exp" &&
           control.curveInterpolation != "Sigmoid") control.curveInterpolation = "Linear";
        control.lfoValue = ofClamp(controlJson.value("value", 0.5f), 0.0f, 1.0f);
        control.lfoSnap = controlJson.value("snap", false);
        control.lfoSnapMode = std::max(0, std::min(2, controlJson.value("snapMode", 0)));
        control.valueQuantizeSteps = std::max(0, controlJson.value("valueQuantizeSteps", 0));
        control.valueSnap = controlJson.value("valueSnap", false);
        if(controlJson.contains("points") && controlJson["points"].is_array())
            for(const auto& pointJson : controlJson["points"])
                if(pointJson.is_object())
                    control.curvePoints.push_back({pointJson.value("beat", 0.0), pointJson.value("value", 0.0f)});
        std::stable_sort(control.curvePoints.begin(), control.curvePoints.end(),
                  [](const auto& a, const auto& b) { return a.beat < b.beat; });
        if(controlJson.contains("tensions") && controlJson["tensions"].is_array())
            for(const auto& tensionJson : controlJson["tensions"])
                if(tensionJson.is_object())
                    control.curveTensions.push_back({ofClamp(tensionJson.value("inflection", 0.5f), 0.01f, 0.99f),
                                                     ofClamp(tensionJson.value("steepness", 1.0f), 0.1f, 10.0f)});
        control.curveTensions.resize(control.curvePoints.empty() ? 0 : control.curvePoints.size() - 1);
        lane.lfoControls.push_back(std::move(control));
    }
}

ofJson drumGridToJson(const ofxOceanodeTimelineLane& lane) {
    ofJson json;
    json["format"] = 2;
    json["stepFollow"] = lane.drumStepFollow;
    json["swing"] = lane.drumSwing;
    json["swingBeats"] = lane.drumSwingBeats;
    json["rows"] = ofJson::array();
    for(const auto& row : lane.drumRows) {
        ofJson rowJson = {{"slot", row.slot}, {"name", row.name}, {"length", row.length}, {"gate", row.gate},
                          {"mute", row.mute}, {"solo", row.solo}};
        rowJson["hits"] = ofJson::array();
        for(const auto& step : row.steps) {
            rowJson["hits"].push_back({{"beat", step.beat}, {"length", step.length}, {"gate", step.gate},
                                       {"velocity", step.velocity}, {"pitch", step.pitch},
                                       {"probability", step.probability}, {"ratchet", step.ratchet},
                                       {"duration", step.duration}, {"filter", step.filter},
                                       {"stutter", step.stutter}});
            if(step.chanceGroup > 0) rowJson["hits"].back()["chanceGroup"] = step.chanceGroup;
        }
        json["rows"].push_back(std::move(rowJson));
    }
    return json;
}

// Missing or malformed fields take their defaults.
void drumGridFromJson(const ofJson& json, ofxOceanodeTimelineLane& lane) {
    auto number = [](const ofJson& object, const char* key, double fallback) {
        const auto it = object.find(key);
        return it != object.end() && it->is_number() ? it->get<double>() : fallback;
    };
    auto flag = [](const ofJson& object, const char* key, bool fallback) {
        const auto it = object.find(key);
        return it != object.end() && it->is_boolean() ? it->get<bool>() : fallback;
    };
    const bool indexed = number(json, "format", 1.0) < 2.0;
    const double cell = std::max(1.0 / 24.0, lane.beatsPerStep);
    lane.drumSwing = ofClamp(static_cast<float>(number(json, "swing", 0.0)), 0.0f, 0.75f);
    // The first shape swung odd steps of its own step length: swing keeps it.
    // Editing follows the master grid (it never changes what plays).
    lane.drumSwingBeats = indexed ? cell : ofClamp(number(json, "swingBeats", 0.25), 1.0 / 96.0, 4.0);
    lane.drumStepFollow = indexed ? true : flag(json, "stepFollow", true);
    lane.drumRows.clear();
    const auto rowsIt = json.find("rows");
    if(rowsIt == json.end() || !rowsIt->is_array()) return;
    for(const auto& rowJson : *rowsIt) {
        if(!rowJson.is_object() || lane.drumRows.size() >= static_cast<size_t>(ofxOceanodeTimelineDrumGrid::kMaxRows)) continue;
        ofxOceanodeTimelineDrumRow row;
        row.slot = static_cast<int>(number(rowJson, "slot", static_cast<double>(lane.drumRows.size())));
        const auto nameIt = rowJson.find("name");
        row.name = nameIt != rowJson.end() && nameIt->is_string() ? nameIt->get<std::string>() : std::string();
        row.gate = static_cast<float>(number(rowJson, "gate", 0.5));
        row.mute = flag(rowJson, "mute", false);
        row.solo = flag(rowJson, "solo", false);
        auto readCommon = [&](const ofJson& stepJson, ofxOceanodeTimelineDrumStep& step) {
            step.velocity = static_cast<float>(number(stepJson, "velocity", 0.8));
            step.pitch = static_cast<int>(std::lround(number(stepJson, "pitch", 0.0)));
            step.probability = static_cast<float>(number(stepJson, "probability", 1.0));
            step.ratchet = static_cast<int>(number(stepJson, "ratchet", 1));
            step.duration = static_cast<float>(number(stepJson, "duration", 1.0));
            step.filter = static_cast<float>(number(stepJson, "filter", 0.0));
            step.stutter = static_cast<float>(number(stepJson, "stutter", 0.0));
            step.chanceGroup = std::clamp(static_cast<int>(number(stepJson, "chanceGroup", 0.0)), 0, 16);
        };
        if(indexed) {
            // Steps x beatsPerStep: an on step i plays at i steps (its swing
            // still applied by the lane's swing grid); a nudged step keeps the
            // exact place it played at. Steps past the row's length (which never
            // played) are kept as hidden hits, unnudged so they stay hidden.
            const int length = std::max(1, std::min(64, static_cast<int>(number(rowJson, "length", 16))));
            row.length = length * cell;
            const float rowGate = ofClamp(row.gate, 0.05f, 1.0f);
            const auto stepsIt = rowJson.find("steps");
            if(stepsIt != rowJson.end() && stepsIt->is_array()) {
                int index = 0;
                for(const auto& stepJson : *stepsIt) {
                    const int i = index++;
                    if(!stepJson.is_object() || !flag(stepJson, "on", false)) continue;
                    ofxOceanodeTimelineDrumStep step;
                    readCommon(stepJson, step);
                    const double nudge = ofClamp(number(stepJson, "nudge", 0.0), -0.5, 0.5);
                    if(std::abs(nudge) > 1e-9 && i < length) {
                        const double swing = (i & 1) ? lane.drumSwing : 0.0;
                        step.beat = (i + ofClamp(swing + nudge, -0.5, 0.95)) * cell;
                    } else step.beat = i * cell;
                    step.length = cell;
                    step.gate = rowGate;
                    row.steps.push_back(step);
                }
            }
        } else {
            row.length = number(rowJson, "length", 4.0);
            const auto hitsIt = rowJson.find("hits");
            if(hitsIt != rowJson.end() && hitsIt->is_array()) {
                for(const auto& stepJson : *hitsIt) {
                    if(!stepJson.is_object()) continue;
                    ofxOceanodeTimelineDrumStep step;
                    readCommon(stepJson, step);
                    step.beat = number(stepJson, "beat", 0.0);
                    step.length = number(stepJson, "length", 0.25);
                    step.gate = static_cast<float>(number(stepJson, "gate", row.gate));
                    row.steps.push_back(step);
                }
            }
        }
        ofxOceanodeTimelineDrumGrid::normalizeRow(row);
        lane.drumRows.push_back(std::move(row));
    }
}

ofJson mutationRulesToJson(const ofxOceanodeTimelineMutationRules& rules) {
    return {{"pitch", rules.pitchStrength}, {"pitchRange", rules.pitchRange}, {"pitchDirection", rules.pitchDirection},
            {"scaleMask", rules.scaleMask}, {"pitchUnit", rules.pitchUnit}, {"offset", rules.offsetStrength},
            {"offsetSteps", rules.offsetSteps}, {"offsetQuantum", rules.offsetQuantum},
            {"offsetDirection", rules.offsetDirection}, {"velocityDirection", rules.velocityDirection},
            {"length", rules.lengthStrength},
            {"lengthSteps", rules.lengthSteps}, {"lengthQuantum", rules.lengthQuantum},
            {"lengthDirection", rules.lengthDirection}, {"velocity", rules.velocityStrength},
            {"velocityRange", rules.velocityRange}};
}

ofxOceanodeTimelineMutationRules mutationRulesFromJson(const ofJson& json) {
    ofxOceanodeTimelineMutationRules rules;
    rules.pitchStrength = ofClamp(json.value("pitch", 1.0f), 0.0f, 1.0f);
    rules.pitchRange = ofClamp(json.value("pitchRange", 7), 0, 48);
    rules.pitchDirection = std::clamp(json.value("pitchDirection", 0), 0, 2);
    rules.scaleMask = json.value("scaleMask", 0xFFF) & 0xFFF;
    rules.pitchUnit = std::clamp(json.value("pitchUnit", 0), 0, 2);
    rules.offsetStrength = ofClamp(json.value("offset", 0.0f), 0.0f, 1.0f);
    rules.offsetSteps = ofClamp(json.value("offsetSteps", 1), 0, 64);
    rules.offsetQuantum = std::clamp(json.value("offsetQuantum", 1), 1, 64);
    rules.offsetDirection = std::clamp(json.value("offsetDirection", 0), 0, 2);
    rules.velocityDirection = std::clamp(json.value("velocityDirection", 0), 0, 2);
    rules.lengthStrength = ofClamp(json.value("length", 0.0f), 0.0f, 1.0f);
    rules.lengthSteps = std::clamp(json.value("lengthSteps", 2), 0, 64);
    rules.lengthQuantum = std::clamp(json.value("lengthQuantum", 1), 1, 64);
    rules.lengthDirection = std::clamp(json.value("lengthDirection", 0), 0, 2);
    rules.velocityStrength = ofClamp(json.value("velocity", 0.0f), 0.0f, 1.0f);
    rules.velocityRange = ofClamp(json.value("velocityRange", 0.25f), 0.0f, 1.0f);
    return rules;
}
} // namespace

ofJson ofxOceanodeTimelineStepLane::toJson() const {
    ofJson json;
    json["steps"] = ofJson::array();
    for(const auto& step : steps) {
        json["steps"].push_back({
            {"startBeat", step.startBeat},
            {"durationBeats", step.durationBeats},
            {"value", step.value},
            {"probability", step.probability},
            {"velocity", step.velocity}
        });
    }
    return json;
}

void ofxOceanodeTimelineStepLane::fromJson(const ofJson& json) {
    steps.clear();
    if(json.contains("steps") && json["steps"].is_array()) {
        for(const auto& stepJson : json["steps"]) {
            if(!stepJson.is_object() || !stepJson.contains("startBeat") || !stepJson.contains("value")) continue;
            ofxOceanodeTimelineStep step;
            step.startBeat = std::max(0.0, stepJson.value("startBeat", 0.0));
            step.durationBeats = std::max(0.0, stepJson.value("durationBeats", 0.0));
            step.value = stepJson.value("value", std::string());
            step.probability = ofClamp(stepJson.value("probability", 1.0f), 0.0f, 1.0f);
            step.velocity = ofClamp(stepJson.value("velocity", 1.0f), 0.0f, 1.0f);
            steps.push_back(std::move(step));
        }
    }
    sortSteps();
}

std::string ofxOceanodeTimelineManager::modeToString(ofxOceanodeTimelineAutomationMode mode) {
    switch(mode) {
        case ofxOceanodeTimelineAutomationMode::Add: return "Add";
        case ofxOceanodeTimelineAutomationMode::Multiply: return "Multiply";
        case ofxOceanodeTimelineAutomationMode::Min: return "Min";
        case ofxOceanodeTimelineAutomationMode::Max: return "Max";
        case ofxOceanodeTimelineAutomationMode::Replace:
        default: return "Replace";
    }
}

ofxOceanodeTimelineAutomationMode ofxOceanodeTimelineManager::modeFromString(const std::string& mode) {
    if(mode == "Add") return ofxOceanodeTimelineAutomationMode::Add;
    if(mode == "Multiply") return ofxOceanodeTimelineAutomationMode::Multiply;
    if(mode == "Min") return ofxOceanodeTimelineAutomationMode::Min;
    if(mode == "Max") return ofxOceanodeTimelineAutomationMode::Max;
    return ofxOceanodeTimelineAutomationMode::Replace;
}

std::string ofxOceanodeTimelineManager::laneTypeToString(ofxOceanodeTimelineLaneType laneType) {
    switch(laneType) {
        case ofxOceanodeTimelineLaneType::PianoRoll: return "PianoRoll";
        case ofxOceanodeTimelineLaneType::DrumGrid: return "DrumGrid";
        case ofxOceanodeTimelineLaneType::Lfo: return "Lfo";
        case ofxOceanodeTimelineLaneType::Number: return "Number";
        case ofxOceanodeTimelineLaneType::Dropdown: return "Dropdown";
        case ofxOceanodeTimelineLaneType::Color: return "Color";
        case ofxOceanodeTimelineLaneType::Curve: return "Curve";
        case ofxOceanodeTimelineLaneType::MultiCurve: return "MultiCurve";
        case ofxOceanodeTimelineLaneType::MultiValue: return "MultiValue";
        case ofxOceanodeTimelineLaneType::MultiSlider: return "MultiSlider";
        case ofxOceanodeTimelineLaneType::MultiGate: return "MultiGate";
        case ofxOceanodeTimelineLaneType::Wave: return "Wave";
        case ofxOceanodeTimelineLaneType::Step:
        default: return "Step";
    }
}

ofxOceanodeTimelineLaneType ofxOceanodeTimelineManager::laneTypeFromString(const std::string& laneType) {
    if(laneType == "PianoRoll") return ofxOceanodeTimelineLaneType::PianoRoll;
    if(laneType == "DrumGrid") return ofxOceanodeTimelineLaneType::DrumGrid;
    if(laneType == "Lfo") return ofxOceanodeTimelineLaneType::Lfo;
    if(laneType == "Number") return ofxOceanodeTimelineLaneType::Number;
    if(laneType == "Dropdown") return ofxOceanodeTimelineLaneType::Dropdown;
    if(laneType == "Color") return ofxOceanodeTimelineLaneType::Color;
    if(laneType == "Curve") return ofxOceanodeTimelineLaneType::Curve;
    if(laneType == "MultiCurve") return ofxOceanodeTimelineLaneType::MultiCurve;
    if(laneType == "MultiValue") return ofxOceanodeTimelineLaneType::MultiValue;
    if(laneType == "MultiSlider") return ofxOceanodeTimelineLaneType::MultiSlider;
    if(laneType == "MultiGate") return ofxOceanodeTimelineLaneType::MultiGate;
    if(laneType == "Wave") return ofxOceanodeTimelineLaneType::Wave;
    return ofxOceanodeTimelineLaneType::Step;
}

namespace {
// A timeline's play settings, whole: its name and clock source, tempo (the
// fixed BPM, the clock ratio, the BPM lane), loop, meter, quantize, play on
// load, colour and the macro's nodes-follow-clips choice.
ofJson playSettingsToJson(const ofxOceanodeTimelinePlaySettings& play) {
    ofJson json = {{"name", play.name}, {"bpm", play.bpm}, {"followClockTempo", play.followClockTempo},
                   {"tempoRatio", play.tempoRatio}, {"quantize", play.quantize}};
    if(play.free) json["free"] = true;
    if(play.playOnLoad) json["playOnLoad"] = true; // older files stay as they were
    if(play.customColor) json["color"] = {{"r", play.color.r}, {"g", play.color.g}, {"b", play.color.b}};
    if(play.nodesFollowClips) json["nodesFollowClips"] = true;
    json["tempo"] = {{"enabled", play.bpmAutomationEnabled}, {"minimum", play.bpmMinimum}, {"maximum", play.bpmMaximum},
                     {"interpolation", play.bpmInterpolation}, {"visible", play.bpmLaneVisible},
                     {"collapsed", play.bpmLaneCollapsed}, {"points", ofJson::array()}, {"tensions", ofJson::array()}};
    for(const auto& point : play.bpmPoints) json["tempo"]["points"].push_back({{"beat", point.beat}, {"bpm", point.value}});
    if(play.bpmWander.drawn) json["tempo"]["wander"] = ofxOceanodeTimelineTempoWanderTools::toJson(play.bpmWander);
    if(!play.bpmLive.lfos.empty()) json["tempo"]["live"] = ofxOceanodeTimelineTempoLfoTools::toJson(play.bpmLive);
    for(const auto& tension : play.bpmTensions)
        json["tempo"]["tensions"].push_back({{"inflection", tension.inflection}, {"steepness", tension.steepness}});
    json["loop"] = {{"enabled", play.loopEnabled}, {"startBeat", play.loopStartBeat}, {"endBeat", play.loopEndBeat}};
    json["timeSignature"] = {{"numerator", play.timeSignatureNumerator}, {"denominator", play.timeSignatureDenominator}};
    return json;
}

// A timeline's tempo lane, loop and meter in the shape timeline.json keeps
// the global transport's: a sequence file carries its own beside "play" for
// older readers.
ofJson playTransportToJson(const ofxOceanodeTimelinePlaySettings& play) {
    ofJson json;
    json["tempo"] = {{"enabled", play.bpmAutomationEnabled}, {"collapsed", play.bpmLaneCollapsed},
                     {"visible", play.bpmLaneVisible}, {"minimum", play.bpmMinimum}, {"maximum", play.bpmMaximum},
                     {"interpolation", play.bpmInterpolation}, {"points", ofJson::array()}, {"tensions", ofJson::array()}};
    for(const auto& point : play.bpmPoints) json["tempo"]["points"].push_back({{"beat", point.beat}, {"bpm", point.value}});
    if(play.bpmWander.drawn) json["tempo"]["wander"] = ofxOceanodeTimelineTempoWanderTools::toJson(play.bpmWander);
    if(!play.bpmLive.lfos.empty()) json["tempo"]["live"] = ofxOceanodeTimelineTempoLfoTools::toJson(play.bpmLive);
    for(const auto& tension : play.bpmTensions)
        json["tempo"]["tensions"].push_back({{"inflection", tension.inflection}, {"steepness", tension.steepness}});
    json["loop"] = {{"enabled", play.loopEnabled}, {"startBeat", play.loopStartBeat}, {"endBeat", play.loopEndBeat}};
    json["timeSignature"] = {{"numerator", play.timeSignatureNumerator}, {"denominator", play.timeSignatureDenominator}};
    return json;
}

// Back: the "tempo", "loop" and "timeSignature" objects of `json` (a play
// settings object, or an older sequence file keeping them at its top level).
void playTransportFromJson(const ofJson& json, ofxOceanodeTimelinePlaySettings& play) {
    if(!json.is_object()) return;
    if(json.contains("tempo") && json["tempo"].is_object()) {
        const auto& tempo = json["tempo"];
        play.bpmAutomationEnabled = tempo.value("enabled", false);
        play.bpmMinimum = ofClamp(tempo.value("minimum", 20.0f), 1.0f, 998.0f);
        play.bpmMaximum = ofClamp(tempo.value("maximum", 300.0f), play.bpmMinimum + 1.0f, 999.0f);
        play.bpmInterpolation = tempo.value("interpolation", std::string("Linear"));
        play.bpmLaneVisible = tempo.value("visible", false);
        play.bpmLaneCollapsed = tempo.value("collapsed", true);
        play.bpmWander = ofxOceanodeTimelineTempoWanderTools::fromJson(tempo);
        play.bpmLive = ofxOceanodeTimelineTempoLfoTools::fromJson(tempo);
        play.bpmPoints.clear();
        if(tempo.contains("points") && tempo["points"].is_array())
            for(const auto& point : tempo["points"])
                if(point.is_object())
                    play.bpmPoints.push_back({point.value("beat", 0.0), ofClamp(point.value("bpm", 120.0f), play.bpmMinimum, play.bpmMaximum)});
        std::sort(play.bpmPoints.begin(), play.bpmPoints.end(), [](const auto& a, const auto& b) { return a.beat < b.beat; });
        play.bpmTensions.assign(play.bpmPoints.empty() ? 0 : play.bpmPoints.size() - 1, {});
        if(tempo.contains("tensions") && tempo["tensions"].is_array()) {
            size_t index = 0;
            for(const auto& tension : tempo["tensions"]) {
                if(index >= play.bpmTensions.size()) break;
                if(tension.is_object())
                    play.bpmTensions[index] = {ofClamp(tension.value("inflection", 0.5f), 0.01f, 0.99f),
                                               ofClamp(tension.value("steepness", 1.0f), 0.1f, 10.0f)};
                ++index;
            }
        }
    }
    if(json.contains("loop") && json["loop"].is_object()) {
        const auto& loop = json["loop"];
        play.loopEnabled = loop.value("enabled", false);
        play.loopStartBeat = std::max(0.0, loop.value("startBeat", 0.0));
        play.loopEndBeat = std::max(play.loopStartBeat + 1.0 / 24.0, loop.value("endBeat", 4.0));
    }
    if(json.contains("timeSignature") && json["timeSignature"].is_object()) {
        play.timeSignatureNumerator = ofClamp(json["timeSignature"].value("numerator", 4), 1, 64);
        play.timeSignatureDenominator = std::max(1, json["timeSignature"].value("denominator", 4));
    }
}

// Back; the keys an older file lacks keep what `play` had (its tempo, loop
// and meter then come from the file's own "tempo", "loop" and "timeSignature").
void playSettingsFromJson(const ofJson& json, ofxOceanodeTimelinePlaySettings& play) {
    if(!json.is_object()) return;
    play.name = json.value("name", std::string());
    play.free = json.value("free", false);
    play.bpm = ofClamp(json.value("bpm", 120.0f), 1.0f, 999.0f);
    play.followClockTempo = json.value("followClockTempo", false);
    play.tempoRatio = ofClamp(json.value("tempoRatio", 1.0f), 0.01f, 64.0f);
    play.quantize = ofClamp(json.value("quantize", 2), 0, 2);
    play.playOnLoad = json.value("playOnLoad", false);
    play.nodesFollowClips = json.value("nodesFollowClips", false);
    play.customColor = json.contains("color") && json["color"].is_object();
    if(play.customColor) {
        const auto& colorJson = json["color"];
        play.color = ofColor(static_cast<unsigned char>(ofClamp(colorJson.value("r", 160), 0, 255)),
                             static_cast<unsigned char>(ofClamp(colorJson.value("g", 100), 0, 255)),
                             static_cast<unsigned char>(ofClamp(colorJson.value("b", 210), 0, 255)));
    }
    playTransportFromJson(json, play);
}
} // namespace

ofJson ofxOceanodeTimelineManager::toJson() const {
    ofJson json = globalSettingsToJson();
    json["view"] = viewToJson(viewState);
    // The root canvas's timelines.
    {
        const auto canvas = canvasToJson(rootTimelines);
        json["timelines"] = canvas["timelines"];
        json["nextTimelineNumber"] = canvas["nextTimelineNumber"];
    }
    // What the timelines of the macros in this patch drive out here (never
    // saved with those macros).
    if(const auto outside = outsideTargetsJson(std::string(), rootTimelines); !outside.empty())
        json["outsideTargets"] = outside;
    // A host's windows (a MacroMixer's) are its own, opened again by it.
    if(std::any_of(timelineWindows.begin(), timelineWindows.end(), [](const auto& window) { return window.hostLabel.empty(); })) {
        json["windows"] = ofJson::array();
        for(const auto& window : timelineWindows)
            if(window.hostLabel.empty())
                json["windows"].push_back({{"id", window.id}, {"canvas", window.ref.canvas}, {"timeline", window.ref.timeline},
                                           {"view", viewToJson(window.view)},
                                           {"rightEdgeTool", endEditToString(window.rightEdgeTool)}});
    }
    return json;
}

ofJson ofxOceanodeTimelineManager::globalSettingsToJson() const {
    ofJson json;
    json["version"] = kPresetVersion;
    json["timebase"] = timebase == ofxOceanodeTimelineTimebase::Time ? "Time" : "Beats";
    json["tempo"] = {
        {"enabled", bpmAutomationEnabled},
        {"collapsed", bpmLaneCollapsed},
        {"visible", bpmLaneVisible},
        {"minimum", bpmMinimum},
        {"maximum", bpmMaximum},
        {"interpolation", bpmInterpolation},
        {"points", ofJson::array()},
        {"tensions", ofJson::array()}
    };
    for(const auto& point : bpmAutomationPoints)
        json["tempo"]["points"].push_back({{"beat", point.beat}, {"bpm", point.value}});
    if(bpmWander.drawn) json["tempo"]["wander"] = ofxOceanodeTimelineTempoWanderTools::toJson(bpmWander);
    if(!bpmLive.lfos.empty()) json["tempo"]["live"] = ofxOceanodeTimelineTempoLfoTools::toJson(bpmLive);
    for(const auto& tension : bpmCurveTensions)
        json["tempo"]["tensions"].push_back({{"inflection", tension.inflection}, {"steepness", tension.steepness}});
    json["playOnPresetLoad"] = playOnPresetLoad;
    json["projectChannels"] = projectChannels;
    // (The loop is each timeline's own, saved in its "play".)
    json["markers"] = ofJson::array();
    for(const auto& marker : markers)
        json["markers"].push_back({{"id", marker.id}, {"name", marker.name}, {"beat", marker.beat}});
    json["timeSignature"] = {
        {"numerator", timeSignatureNumerator},
        {"denominator", timeSignatureDenominator}
    };
    json["masterGridBeats"] = masterGridBeats;
    json["scheduling"] = {
        {"enabled", schedulingEnabled},
        {"lookaheadMs", schedulingLookaheadMs},
        {"adaptive", schedulingLookaheadAdaptive}
    };
    return json;
}

ofJson ofxOceanodeTimelineManager::presetEditState() const {
    auto state = toJson();
    state.erase("view");
    state.erase("windows");
    state.erase("nextTimelineNumber");
    // Sequence content carries authored play settings, never the playhead.
    state["macros"] = ofJson::object();
    for(const auto& entry : sequenceEntries()) {
        auto owner = entry.container.lock();
        if(!owner || !entry.timelines || entry.timelines->timelines.empty()) continue;
        // (A Macro Morphing Track's source lives on a canvas made anew each
        // time it plays, and its timelines are its folder's, not the project's.)
        if(isMorphDocument(entry.timelines.get())) continue;
        auto data = canvasToJson(*entry.timelines);
        data.erase("nextTimelineNumber");
        state["macros"][owner->getCanvasID()] = std::move(data);
    }
    return state;
}

// One track as timeline.json keeps it.
ofJson ofxOceanodeTimelineManager::bindingToJson(const ofxOceanodeTimelineParameterBinding& binding) {
    return {
        {"id", binding.id},
        {"parameterPath", binding.parameterPath},
        {"valueType", binding.valueType},
        {"defaultValue", binding.defaultValue},
        {"mode", modeToString(binding.mode)},
        {"laneType", laneTypeToString(binding.laneType)},
        {"bypass", binding.bypass},
        {"clampToRange", binding.clampToParameterRange},
        {"rowHeight", binding.rowHeight},
        {"valueScale", binding.valueScale}
    };
}

// Everything but the id and the path, which the caller checks first.
void ofxOceanodeTimelineManager::bindingFromJson(const ofJson& bindingJson, ofxOceanodeTimelineParameterBinding& binding) {
    binding.valueType = bindingJson.value("valueType", std::string());
    binding.defaultValue = bindingJson.value("defaultValue", std::string());
    binding.mode = modeFromString(bindingJson.value("mode", std::string("Replace")));
    binding.laneType = laneTypeFromString(bindingJson.value("laneType", std::string("Step")));
    binding.valueScale = bindingJson.value("valueScale", std::string());
    binding.bypass = bindingJson.value("bypass", false);
    binding.clampToParameterRange = bindingJson.value("clampToRange", true);
    binding.rowHeight = ofClamp(bindingJson.value("rowHeight", 28.0f), 20.0f, 300.0f);
}

ofJson ofxOceanodeTimelineManager::trackToJson(const ofxOceanodeTimelineTrack& track, int currentPattern) const {
    ofJson trackJson;
    trackJson["id"] = track.id;
    trackJson["name"] = track.name;
    trackJson["collapsed"] = track.collapsed;
    if(track.unfoldedRowHeight > 0.0f) trackJson["unfoldedRowHeight"] = track.unfoldedRowHeight;
    if(track.trackHeight > 0.0f) trackJson["trackHeight"] = track.trackHeight;
    trackJson["muted"] = track.muted;
    // (Only when set: a track without Relations saves as before.)
    if(track.phraseMax > 0.0 || track.phraseChance < 1.0f || track.phraseSeed != 0)
        trackJson["phrases"] = {{"min", track.phraseMin}, {"max", track.phraseMax}, {"chance", track.phraseChance}, {"seed", track.phraseSeed}};
    if(!track.relations.empty()) {
        trackJson["relations"] = ofJson::array();
        for(const auto& relation : track.relations)
        {
            ofJson json = {{"track", relation.trackId}, {"mode", relation.mode == 1 ? "Follow" : relation.mode == 2 ? "Answer" : "Avoid"},
                           {"amount", relation.amount}, {"low", relation.low}, {"high", relation.high}};
            if(relation.reads != 0) json["reads"] = relation.reads == 1 ? "Clips" : "Held";
            if(relation.acts != 0) json["acts"] = relation.acts == 1 ? "Clip" : "Swell";
            if(relation.mode == 2) json["after"] = relation.after;
            trackJson["relations"].push_back(std::move(json));
        }
    }
    trackJson["solo"] = track.solo;
    trackJson["isWaveTrack"] = track.isWaveTrack;
    if(track.isGlobalTrack) trackJson["isGlobalTrack"] = true;
    if(track.isWaveTrack) trackJson["waveTrackHeight"] = track.waveTrackHeight;
    trackJson["waveVolume"] = track.waveVolume;
    trackJson["waveVolumeAutomationEnabled"] = track.waveVolumeAutomationEnabled;
    // The filter, when the track has one or keeps curves for one.
    if(track.waveFilterType != 0 || track.waveFilterCutoff != 1.0f || track.waveFilterResonance != 0.0f ||
       !track.waveFilterCutoffPoints.empty() || !track.waveFilterResonancePoints.empty()) {
        auto curveJson = [](const std::vector<ofxOceanodeTimelineCurvePoint>& points,
                            const std::vector<ofxOceanodeTimelineCurveTension>& tensions, bool enabled) {
            ofJson json = {{"enabled", enabled}, {"points", ofJson::array()}, {"tensions", ofJson::array()}};
            for(const auto& point : points) json["points"].push_back({{"beat", point.beat}, {"value", point.value}});
            for(const auto& tension : tensions)
                json["tensions"].push_back({{"inflection", tension.inflection}, {"steepness", tension.steepness}});
            return json;
        };
        trackJson["waveFilter"] = {
            {"type", track.waveFilterType}, {"cutoff", track.waveFilterCutoff}, {"resonance", track.waveFilterResonance},
            {"cutoffCurve", curveJson(track.waveFilterCutoffPoints, track.waveFilterCutoffTensions, track.waveFilterCutoffAutomation)},
            {"resonanceCurve", curveJson(track.waveFilterResonancePoints, track.waveFilterResonanceTensions, track.waveFilterResonanceAutomation)}};
    }
    if(track.waveVolumeShapesWaveform) trackJson["waveVolumeShapesWaveform"] = true;
    if(track.latencyOffsetMs != 0.0f) trackJson["latencyOffsetMs"] = track.latencyOffsetMs;
    if(track.isFolder) trackJson["isFolder"] = true;
    if(!track.parentId.empty()) trackJson["parentId"] = track.parentId;
    if(track.isMacroTrack()) {
        trackJson["macroCanvas"] = track.macroCanvas;
        trackJson["macroGate"] = track.macroGate;
            trackJson["macroTimeline"] = track.macroTimeline;
        if(track.macroUnfolded) trackJson["macroUnfolded"] = true;
        if(!track.macroFoldedTimelines.empty()) trackJson["macroFoldedTimelines"] = track.macroFoldedTimelines;
        trackJson["macroPreRollMs"] = track.macroPreRollMs;
        trackJson["macroTailMs"] = track.macroTailMs;
    }
    if(track.isMorphTrack) {
        trackJson["isMorphTrack"] = true;
        // (Its engine's state, as the engine wrote it.)
        // As text: loading drops null values from a file's JSON (withoutNulls),
        // and the engine's state has keys that are null.
        if(!track.morphState.is_null()) trackJson["morphState"] = track.morphState.dump();
        if(track.morphPreloadSeconds > 0.0f) trackJson["morphPreloadSeconds"] = track.morphPreloadSeconds;
        if(track.morphOthersFolded) trackJson["morphOthersFolded"] = true;
        if(track.macroUnfolded) trackJson["macroUnfolded"] = true;
        if(!track.macroFoldedTimelines.empty()) trackJson["macroFoldedTimelines"] = track.macroFoldedTimelines;
    }
    // Only when set: older builds ignore the keys and load an instrument track.
    if(!track.foldedPads.empty()) trackJson["foldedPads"] = track.foldedPads;
    if(!track.padControls.empty()) trackJson["padControls"] = track.padControls;
    if(track.isMixerTrack()) {
        trackJson["mixerRole"] = track.mixerRole;
        trackJson["mixerIndex"] = track.mixerIndex;
        trackJson["mixerCanvas"] = track.mixerCanvas;
        trackJson["mixerNode"] = track.mixerNode;
    }
    if(track.isChannelTrack()) {
        trackJson["channelSource"] = track.channelSource;
        trackJson["channelCanvas"] = track.channelCanvas;
    }
    if(track.isFxTrack) {
        // Its rule, its return and its effects; no bindings (ofxOceanodeTimelineFxTracks.inl).
        trackJson["isFxTrack"] = true;
        trackJson["fxAll"] = track.fxAll;
        trackJson["fxTracks"] = track.fxTracks;
        trackJson["fxGlideMs"] = track.fxGlideMs;
        trackJson["fxSeed"] = track.fxSeed;
        trackJson["fxSlot"] = track.fxSlot;
        trackJson["fxCanvas"] = track.fxCanvas;
        trackJson["fxReturn"] = track.fxReturn;
        trackJson["fxEffects"] = ofJson::array();
        for(const auto& effect : track.fxEffects) {
            ofJson effectJson;
            effectJson["id"] = effect.id;
            effectJson["name"] = effect.name;
            effectJson["model"] = effect.model;
            effectJson["node"] = effect.node;
            effectJson["color"] = {effect.color.r, effect.color.g, effect.color.b};
            effectJson["values"] = ofJson::array();
            for(const auto& value : effect.values) {
                ofJson valueJson = {{"node", value.node}, {"parameter", value.parameter}, {"block", value.block},
                                    {"end", value.end}, {"ramp", value.ramp}, {"rest", value.rest}};
                if(!value.choices.empty()) valueJson["choices"] = value.choices;
                effectJson["values"].push_back(std::move(valueJson));
            }
            trackJson["fxEffects"].push_back(std::move(effectJson));
        }
    }
    if(track.isMuteTrack) {
        trackJson["isMuteTrack"] = true;
        trackJson["muteAll"] = track.muteAll;
        trackJson["muteTracks"] = track.muteTracks;
        trackJson["muteGlideMs"] = track.muteGlideMs;
    }
    if(track.isMarkerTrack) {
        trackJson["isMarkerTrack"] = true;
        trackJson["markers"] = ofJson::array();
        for(const auto& marker : track.trackMarkers)
            trackJson["markers"].push_back({
                {"uid", marker.uid}, {"beat", marker.beat}, {"title", marker.title}, {"description", marker.description},
                {"color", {{"r", marker.color.r}, {"g", marker.color.g}, {"b", marker.color.b}, {"a", marker.color.a}}}});
    }
    trackJson["waveVolumeInterpolation"] = track.waveVolumeInterpolation;
    trackJson["waveVolumePoints"] = ofJson::array();
    for(const auto& point : track.waveVolumePoints)
        trackJson["waveVolumePoints"].push_back({{"beat", point.beat}, {"value", point.value}});
    trackJson["waveVolumeTensions"] = ofJson::array();
    for(const auto& tension : track.waveVolumeTensions)
        trackJson["waveVolumeTensions"].push_back({{"inflection", tension.inflection}, {"steepness", tension.steepness}});
    trackJson["color"] = {
        {"r", track.color.r}, {"g", track.color.g},
        {"b", track.color.b}, {"a", track.color.a}
    };
    trackJson["bindings"] = ofJson::array();
    for(const auto& binding : track.bindings) trackJson["bindings"].push_back(bindingToJson(binding));
    trackJson["noteGroups"] = ofJson::array();
    for(const auto& group : track.noteGroups) {
        trackJson["noteGroups"].push_back({
            {"id", group.id},
            {"name", group.name},
            {"pitch", group.pitchBindingId},
            {"gate", group.gateBindingId},
            {"velocity", group.velocityBindingId},
            {"duration", group.durationBindingId},
            {"durationDecided", group.durationDecided},
            {"filter", group.filterBindingId},
            {"filterDecided", group.filterDecided},
            {"stutter", group.stutterBindingId},
            {"stutterDecided", group.stutterDecided},
            {"expanded", group.expanded},
            {"rowHeight", group.rowHeight},
            {"voices", group.voices}
        });
    }
    trackJson["clips"] = ofJson::array();
    auto clipToJson = [&](const ofxOceanodeTimelineClip& clip) {
        ofJson clipJson;
        clipJson["id"] = clip.id;
        clipJson["name"] = clip.name;
        clipJson["startBeat"] = clip.startBeat;
        clipJson["durationBeats"] = clip.durationBeats;
        clipJson["contentDurationBeats"] = clip.contentDurationBeats;
        clipJson["contentStretch"] = clip.contentStretch;
        clipJson["repeatContent"] = clip.repeatContent;
        if(clip.contentOffsetBeats != 0.0) clipJson["contentOffsetBeats"] = clip.contentOffsetBeats;
        // A looping Wave clip says so under its own key: files from before
        // Wave clips could loop may carry a stray repeatContent.
        if(track.isWaveTrack && clip.repeatContent) clipJson["waveLoop"] = true;
        // What a Trim of the start hides, through the preset codec itself (a
        // track holding just that clip), so every lane type stays in sync.
        if(clip.hiddenStart != nullptr && !track.isWaveTrack) {
            ofxOceanodeTimelineTrack hidden;
            hidden.id = "hidden_start";
            hidden.name = "hidden_start";
            hidden.isGlobalTrack = track.isGlobalTrack;
            hidden.clips.push_back(*clip.hiddenStart);
            hidden.clips.front().hiddenStart.reset();
            clipJson["hiddenStart"] = trackToJson(hidden);
            clipJson["hiddenStartBeats"] = clip.hiddenStart->contentDurationBeats;
        }
        if(clip.macroSnapshot >= 0) clipJson["macroSnapshot"] = clip.macroSnapshot;
        if(clip.reversed) clipJson["reversed"] = true;
        if(clip.placedPattern >= 0) clipJson["placedPattern"] = clip.placedPattern;
        if(track.isMorphTrack) {
            if(!clip.morphSource.empty()) clipJson["morphSource"] = clip.morphSource;
            // The transition into the clip: only what is not the default.
            if(!clip.morphIn.isDefault()) {
                ofJson transition = ofJson::object();
                if(clip.morphIn.morph) transition["morph"] = true;
                if(clip.morphIn.inPlace) transition["inPlace"] = true;
                if(clip.morphIn.biPow != 0.0f) transition["biPow"] = clip.morphIn.biPow;
                if(clip.morphIn.logBlend != 1.0f) transition["logBlend"] = clip.morphIn.logBlend;
                if(!clip.morphIn.morphPolicies.is_null()) transition["morphPolicies"] = clip.morphIn.morphPolicies;
                if(!clip.morphIn.routerOverrides.is_null()) transition["routerOverrides"] = clip.morphIn.routerOverrides;
                clipJson["morphIn"] = std::move(transition);
            }
        }
        clipJson["muted"] = clip.muted;
        clipJson["chance"] = clip.chance;
        if(!clip.chanceLink.empty()) clipJson["chanceLink"] = clip.chanceLink;
        // (An FX Track's block choices: ofxOceanodeTimelineFxTracks.inl.)
        if(clip.fxChance != 1.0f) clipJson["fxChance"] = clip.fxChance;
        if(!clip.fxWeights.empty()) {
            clipJson["fxWeights"] = ofJson::object();
            for(const auto& [id, weight] : clip.fxWeights) clipJson["fxWeights"][id] = weight;
        }
        clipJson["isStateCapture"] = clip.isStateCapture;
        clipJson["waveFilePath"] = clip.waveFilePath;
        clipJson["waveGain"] = clip.waveGain;
        if(clip.waveNormalizeGain != 1.0f) clipJson["waveNormalizeGain"] = clip.waveNormalizeGain;
        clipJson["wavePlaybackRate"] = clip.wavePlaybackRate;
        clipJson["waveSourceStartBeat"] = clip.waveSourceStartBeat;
        clipJson["waveFileDurationBeats"] = clip.waveFileDurationBeats;
        clipJson["waveReverse"] = clip.waveReverse;
        if(clip.waveTimestretch) clipJson["waveTimestretch"] = true;
        if(clip.waveFadeInBeats > 0.0) clipJson["waveFadeInBeats"] = clip.waveFadeInBeats;
        if(clip.waveFadeOutBeats > 0.0) clipJson["waveFadeOutBeats"] = clip.waveFadeOutBeats;
        if(track.isWaveTrack) {
            clipJson["waveFadeInTension"] = {{"inflection", clip.waveFadeInTension.inflection}, {"steepness", clip.waveFadeInTension.steepness}};
            clipJson["waveFadeOutTension"] = {{"inflection", clip.waveFadeOutTension.inflection}, {"steepness", clip.waveFadeOutTension.steepness}};
            clipJson["waveCrossfadeCurve"] = clip.waveCrossfadeCurve;
        }
        if(!clip.globalKeyframes.empty()) {
            clipJson["globalKeyframes"] = ofJson::array();
            for(const auto& keyframe : clip.globalKeyframes) {
                ofJson values = ofJson::object();
                if(keyframe.values) for(const auto& [path, value] : *keyframe.values) values[path] = value;
                ofJson keyframeJson = {{"beat", keyframe.beat}, {"values", std::move(values)}};
                if(keyframe.ease.inflection != 0.5f || keyframe.ease.steepness != 1.0f)
                    keyframeJson["ease"] = {{"inflection", keyframe.ease.inflection}, {"steepness", keyframe.ease.steepness}};
                clipJson["globalKeyframes"].push_back(std::move(keyframeJson));
            }
        }
        clipJson["lanes"] = ofJson::array();
        for(const auto& lane : clip.lanes) {
            ofJson laneJson;
            laneJson["id"] = lane.id;
            laneJson["name"] = lane.name;
            laneJson["muted"] = lane.muted;
            if(ofxOceanodeTimelineLaneHasWindow(lane)) {
                laneJson["windowIn"] = lane.windowInBeats;
                laneJson["windowOut"] = lane.windowOutBeats;
            }
            laneJson["solo"] = lane.solo;
            laneJson["chance"] = lane.chance;
            if(lane.drivesTrackSolo) laneJson["drivesTrackSolo"] = true;
            if(!lane.targetProbability.empty()) {
                laneJson["targetProbability"] = ofJson::object();
                for(const auto& [path, probability] : lane.targetProbability)
                    laneJson["targetProbability"][path] = probability;
            }
            laneJson["laneType"] = laneTypeToString(lane.type);
            laneJson["bindingIds"] = lane.bindingIds;
            // (Targets of the track taken off this lane's list.)
            if(!lane.hiddenBindingIds.empty()) laneJson["hiddenTargets"] = lane.hiddenBindingIds;
            laneJson["stepCount"] = lane.stepCount;
            laneJson["beatsPerStep"] = lane.beatsPerStep;
            laneJson["valueMin"] = lane.valueMin;
            laneJson["valueMax"] = lane.valueMax;
            laneJson["probabilityEnabled"] = lane.probabilityEnabled;
            laneJson["probabilitySeed"] = lane.probabilitySeed;
            laneJson["behavior"] = lane.behavior;
            laneJson["pianoLowPitch"] = lane.pianoLowPitch;
            laneJson["pianoHighPitch"] = lane.pianoHighPitch;
            laneJson["pianoSnapToGrid"] = lane.pianoSnapToGrid;
            laneJson["pianoEditSound"] = lane.pianoLiveEditSound;
            laneJson["pianoPitchBindingId"] = lane.pianoPitchBindingId;
            laneJson["pianoGateBindingId"] = lane.pianoGateBindingId;
            laneJson["pianoVelocityBindingId"] = lane.pianoVelocityBindingId;
            laneJson["pianoDefaultVelocity"] = lane.pianoDefaultVelocity;
            if(!lane.drumDurationBindingId.empty()) laneJson["drumDurationBindingId"] = lane.drumDurationBindingId;
            if(!lane.drumFilterBindingId.empty()) laneJson["drumFilterBindingId"] = lane.drumFilterBindingId;
            if(!lane.drumStutterBindingId.empty()) laneJson["drumStutterBindingId"] = lane.drumStutterBindingId;
            laneJson["pianoMonophonic"] = lane.pianoMonophonic;
            if(lane.pianoToolState.is_object() && !lane.pianoToolState.empty()) laneJson["pianoToolState"] = lane.pianoToolState;
            laneJson["mutation"] = mutationRulesToJson(lane.mutation);
            laneJson["mutationMonophonic"] = lane.mutationMonophonic;
            if(lane.mutationAvoidRepeats) laneJson["mutationAvoidRepeats"] = true;
            laneJson["mutationDrift"] = lane.mutationDrift;
            if(lane.mutationStrength < 1.0f) laneJson["mutationStrength"] = lane.mutationStrength;
            laneJson["pianoScale"] = {{"enabled", lane.pianoScaleEnabled}, {"mask", lane.pianoScaleMask},
                                      {"snap", lane.pianoScaleSnap}};
            if(lane.pianoHarmony != 0) laneJson["pianoHarmony"] = lane.pianoHarmony;
            laneJson["randomDeviation"] = {{"octave", lane.randomOctave}, {"octaveRange", lane.randomOctaveRange},
                                           {"octaveDirection", lane.randomOctaveDirection}, {"inRange", lane.randomInRange}, {"rangeLow", lane.randomRangeLow}, {"rangeHigh", lane.randomRangeHigh},
                                           {"pitch", lane.randomPitch}, {"pitchRange", lane.randomPitchRange},
                                           {"pitchDirection", lane.randomPitchDirection},
                                           {"offset", lane.randomOffset}, {"offsetRange", lane.randomOffsetRange},
                                           {"offsetDirection", lane.randomOffsetDirection},
                                           {"length", lane.randomLength}, {"lengthRange", lane.randomLengthRange},
                                           {"lengthDirection", lane.randomLengthDirection},
                                           {"velocity", lane.randomVelocity}, {"velocityRange", lane.randomVelocityRange},
                                           {"velocityDirection", lane.randomVelocityDirection}};
            laneJson["mutationGroups"] = ofJson::array();
            for(const auto& group : lane.mutationGroups) {
                auto groupJson = mutationRulesToJson(group.rules);
                groupJson["overrides"] = group.overrides;
                laneJson["mutationGroups"].push_back(groupJson);
            }
            laneJson["curveClamp"] = lane.curveClamp;
            laneJson["curveInterpolation"] = lane.curveInterpolation;
            laneJson["curveScale"] = lane.curveScale;
            laneJson["step"] = lane.step.toJson();
            laneJson["curvePoints"] = ofJson::array();
            for(const auto& point : lane.curvePoints) laneJson["curvePoints"].push_back({{"beat", point.beat}, {"value", point.value}});
            laneJson["curveTensions"] = ofJson::array();
            for(const auto& tension : lane.curveTensions) laneJson["curveTensions"].push_back({
                {"inflection", tension.inflection}, {"steepness", tension.steepness}
            });
            if(lane.type == ofxOceanodeTimelineLaneType::MultiCurve) {
                laneJson["multiCurveStacked"] = lane.multiCurveStacked;
                laneJson["multiCurves"] = ofJson::array();
                for(const auto& curve : lane.multiCurves) {
                    ofJson curveJson = {{"name", curve.name}, {"points", ofJson::array()}, {"tensions", ofJson::array()}};
                    for(const auto& point : curve.curvePoints)
                        curveJson["points"].push_back({{"beat", point.beat}, {"value", point.value}});
                    for(const auto& tension : curve.curveTensions)
                        curveJson["tensions"].push_back({{"inflection", tension.inflection}, {"steepness", tension.steepness}});
                    laneJson["multiCurves"].push_back(curveJson);
                }
            }
            if(lane.type == ofxOceanodeTimelineLaneType::Color) {
                laneJson["colors"] = ofJson::array();
                for(const auto& color : lane.colors) laneJson["colors"].push_back({color.r, color.g, color.b, color.a});
            }
            if(lane.pianoGateDelayMs > 0.0f) laneJson["pianoGateDelayMs"] = lane.pianoGateDelayMs;
            // (Only when set: a lane without a level shape saves as before.)
            if(lane.pianoShapeKind != 0)
                laneJson["pianoShape"] = {{"kind", lane.pianoShapeKind == 2 ? "Oscillator" : "Swell"}, {"chance", lane.pianoShapeChance}, {"low", lane.pianoShapeLow},
                                          {"attackMin", lane.pianoShapeAttackMin}, {"attackMax", lane.pianoShapeAttackMax}, {"end", lane.pianoShapeEnd}, {"fall", lane.pianoShapeFall},
                                          {"roundness", lane.pianoShapeRoundness}, {"skew", lane.pianoShapeSkew}, {"pulseWidth", lane.pianoShapePulseWidth},
                                          {"pow", lane.pianoShapePow}, {"biPow", lane.pianoShapeBiPow}};
            // (Only when set: a lane without a Relation saves as before.)
            if(!lane.relationTrackId.empty())
                laneJson["relation"] = {{"track", lane.relationTrackId}, {"mode", lane.relationMode == 1 ? "Follow" : "Avoid"},
                                        {"amount", lane.relationAmount}, {"low", lane.relationLow}, {"high", lane.relationHigh}};
            if(ofxOceanodeTimelineHasPianoChanceCurve(lane)) {
                const auto& curve = lane.pianoChanceCurve.front();
                ofJson curveJson = {{"interpolation", curve.curveInterpolation}, {"points", ofJson::array()}, {"tensions", ofJson::array()}};
                for(const auto& point : curve.curvePoints)
                    curveJson["points"].push_back({{"beat", point.beat}, {"value", point.value}});
                for(const auto& tension : curve.curveTensions)
                    curveJson["tensions"].push_back({{"inflection", tension.inflection}, {"steepness", tension.steepness}});
                laneJson["pianoChanceCurve"] = curveJson;
            }
            // (Only when a tool keeps any: older builds ignore the keys.)
            if(!lane.pianoToolCurves.empty()) {
                laneJson["pianoToolCurves"] = ofJson::array();
                for(const auto& curve : lane.pianoToolCurves) {
                    ofJson curveJson = {{"key", ofxOceanodeTimelinePianoToolCurveKey(curve)}, {"name", curve.name},
                                        {"min", curve.valueMin}, {"max", curve.valueMax},
                                        {"interpolation", curve.curveInterpolation}, {"points", ofJson::array()}, {"tensions", ofJson::array()}};
                    for(const auto& point : curve.curvePoints)
                        curveJson["points"].push_back({{"beat", point.beat}, {"value", point.value}});
                    for(const auto& tension : curve.curveTensions)
                        curveJson["tensions"].push_back({{"inflection", tension.inflection}, {"steepness", tension.steepness}});
                    laneJson["pianoToolCurves"].push_back(curveJson);
                }
            }
            if(!lane.pianoSourceNotes.empty()) {
                laneJson["pianoSourceNotes"] = ofJson::array();
                for(const auto& note : lane.pianoSourceNotes)
                    laneJson["pianoSourceNotes"].push_back({{"startBeat", note.startBeat}, {"durationBeats", note.durationBeats},
                                                            {"pitch", note.pitch}, {"velocity", note.velocity}});
            }
            laneJson["expressionIds"] = lane.expressionIds;
            laneJson["pianoNotes"] = ofJson::array();
            for(const auto& note : lane.pianoNotes) {
                laneJson["pianoNotes"].push_back({
                    {"startBeat", note.startBeat}, {"durationBeats", note.durationBeats},
                    {"pitch", note.pitch}, {"velocity", note.velocity},
                    {"probability", note.probability}, {"mutation", note.mutation},
                    {"mutationGroup", note.mutationGroup}, {"expression",note.expression},
                    {"slide", note.slide}
                });
                if(note.harmonyRelative)
                    laneJson["pianoNotes"].back()["harmony"] = {note.harmonyDegree, note.harmonyOctave, note.harmonyOffset, note.harmonyPitch,
                                                                     note.harmonyAnchor >= 0 ? note.harmonyAnchor : note.harmonyPitch};
            }
            if(lane.pianoFollowAs != 0) laneJson["pianoFollowAs"] = lane.pianoFollowAs;
            if(lane.pianoFollowAs == 3) laneJson["pianoFollowStack"] = {lane.pianoFollowStackSize, lane.pianoFollowStackStep};
            // What the notes' places count (theory::placeSteps): 2 since
            // 2026-12-26, chord tones as root/third/fifth/seventh and a bass
            // line along the chord's scale from its bass.
            if(lane.pianoHarmony != 0) laneJson["followPlaces"] = 2;
            laneJson["multiRowCount"] = lane.multiRowCount;
            laneJson["multiValueRows"] = ofJson::array();
            for(const auto& row : lane.multiValueRows) {
                ofJson rowJson = ofJson::array();
                for(const auto& region : row) rowJson.push_back({
                    {"startBeat", region.startBeat}, {"durationBeats", region.durationBeats},
                    {"value", region.value}
                });
                laneJson["multiValueRows"].push_back(std::move(rowJson));
            }
            laneJson["multiGateRows"] = ofJson::array();
            for(const auto& row : lane.multiGateRows) {
                ofJson rowJson = ofJson::array();
                for(const auto& region : row) rowJson.push_back({
                    {"startBeat", region.startBeat}, {"durationBeats", region.durationBeats},
                    {"velocity", region.velocity}
                });
                laneJson["multiGateRows"].push_back(std::move(rowJson));
            }
            laneJson["multiValueInteger"] = lane.multiValueInteger;
            laneJson["multiSliderValues"] = lane.multiSliderValues;
            laneJson["valueQuantizeSteps"] = lane.valueQuantizeSteps;
            laneJson["valueSnap"] = lane.valueSnap;
            if(ofxOceanodeTimelineIsLfoLane(lane.type)) laneJson["lfoControls"] = lfoControlsToJson(lane);
            // Only Drum Grid lanes carry it, so other lanes save as before.
            if(lane.type == ofxOceanodeTimelineLaneType::DrumGrid || !lane.drumRows.empty())
                laneJson["drumGrid"] = drumGridToJson(lane);
            // The Wave lane and the per-clip volume lane are load-only
            // (see ofxOceanodeTimelineLane): audio and its envelope are
            // written at clip and track level instead.
            clipJson["lanes"].push_back(std::move(laneJson));
        }
        return clipJson;
    };
    // Every pattern's clips, in pattern order whichever is current (so the
    // content reads the same after a switch: undo history compares it), each
    // saying its pattern (0-based) unless it is the first's. track.clips are
    // those of currentPattern.
    std::map<int, const std::vector<ofxOceanodeTimelineClip>*> byPattern;
    for(const auto& [pattern, clips] : track.patternClips) byPattern[pattern] = &clips;
    byPattern[currentPattern] = &track.clips;
    for(const auto& [pattern, clips] : byPattern)
        for(const auto& clip : *clips) {
            auto clipJson = clipToJson(clip);
            if(pattern != 0) clipJson["pattern"] = pattern;
            trackJson["clips"].push_back(std::move(clipJson));
        }
    return trackJson;
}

// A sequence's content: its tracks, clip groups and play settings. Not where
// it is kept: its id, canvas and further timelines are the caller's.
ofJson ofxOceanodeTimelineManager::sequenceContentToJson(const ofxOceanodeTimelineSequence& sequence) const {
    ofJson json;
    json["tracks"] = ofJson::array();
    for(const auto& track : sequence.tracks) json["tracks"].push_back(trackToJson(track, sequence.pattern));
    json["clipGroups"] = ofJson::array();
    auto groupToJson = [&](const ofxOceanodeTimelineClipGroup& group) {
        ofJson groupJson;
        groupJson["id"] = group.id;
        groupJson["members"] = ofJson::array();
        for(const auto& member : group.members)
            groupJson["members"].push_back({{"trackId", member.first}, {"clipId", member.second}});
        json["clipGroups"].push_back(std::move(groupJson));
    };
    // (Every pattern's groups, in pattern order: their clips are saved with
    // the tracks. Which pattern is current is not content: sequenceToJson.)
    std::map<int, const std::vector<ofxOceanodeTimelineClipGroup>*> groupsByPattern;
    for(const auto& [pattern, groups] : sequence.patternClipGroups) groupsByPattern[pattern] = &groups;
    groupsByPattern[sequence.pattern] = &sequence.clipGroups;
    for(const auto& entry : groupsByPattern) for(const auto& group : *entry.second) groupToJson(group);
    json["play"] = playSettingsToJson(sequence.play);
    // Its harmony track, only when it has one (older files stay as they were).
    if(!sequence.harmony.empty()) {
        const auto& h = sequence.harmony;
        ofJson harmony = {{"shown", h.shown}, {"follow", h.follow}, {"followers", h.followers},
                          {"keys", ofJson::array()}, {"chords", ofJson::array()}};
        if(!h.auditionTrack.empty()) harmony["audition"] = h.auditionTrack;
        // (Its live knobs and fold, only when set.)
        if(h.transpose != 0) harmony["transpose"] = h.transpose;
        if(h.degreeShift != 0) harmony["shift"] = h.degreeShift;
        if(h.inversion != 0) harmony["inversion"] = h.inversion;
        if(h.negative) harmony["negative"] = true;
        if(h.glide >= 0.0f) harmony["glide"] = h.glide;
        for(const auto& key : h.keys) {
            harmony["keys"].push_back({{"beat", key.beat}, {"tonic", key.tonic}, {"mode", key.mode}});
            if(!key.scale.empty()) harmony["keys"].back()["scale"] = key.scale;
        }
        for(const auto& chord : h.chords)
        {
            harmony["chords"].push_back({{"beat", chord.beat}, {"length", chord.length}, {"root", chord.root},
                                         {"bass", chord.bass}, {"iv", chord.intervals}, {"quality", chord.quality}});
            if(chord.scale) harmony["chords"].back()["scale"] = true;
            if(chord.isStack()) harmony["chords"].back()["stack"] = {chord.stackSize, chord.stackStep};
            if(chord.isMarkov()) {
                const auto& m = chord.markov.front();
                ofJson states = ofJson::array();
                for(const auto& st : m.states) {
                    ofJson state = {{"text", st.text}, {"weights", st.weights}};
                    if(st.typed) state["typed"] = true;
                    if(st.weight != 1.0f) state["weight"] = st.weight;
                    for(const auto& alt : st.alternatives) {
                        ofJson a = {{"text", alt.text}, {"weight", alt.weight}};
                        if(alt.typed) a["typed"] = true;
                        state["alternatives"].push_back(std::move(a));
                    }
                    states.push_back(std::move(state));
                }
                harmony["chords"].back()["markov"] = {{"step", m.step}, {"states", std::move(states)}};
                if(m.drift < 1.0f) harmony["chords"].back()["markov"]["drift"] = m.drift;
                if(m.landing >= 0) harmony["chords"].back()["markov"]["landing"] = m.landing;
                if(m.boldness != 0.0f) harmony["chords"].back()["markov"]["boldness"] = m.boldness;
            }
        }
        if(h.seed != 0) harmony["seed"] = h.seed;
        if(!h.variation.defaults()) {
            const auto& v = h.variation;
            harmony["variation"] = {{"transposeChance", v.transposeChance}, {"transposeRange", v.transposeRange},
                                    {"transposeQuantize", v.transposeQuantize}, {"transposeDiatonic", v.transposeDiatonic},
                                    {"transposeUnit", v.transposeUnit}, {"transposeEvery", v.transposeEvery},
                                    {"inversionChance", v.inversionChance}, {"inversionRange", v.inversionRange},
                                    {"inversionUnit", v.inversionUnit}, {"inversionEvery", v.inversionEvery},
                                    {"sequence", v.sequence}, {"sequenceUnit", v.sequenceUnit}, {"sequenceEvery", v.sequenceEvery},
                                    {"sequenceModulo", v.sequenceModulo}, {"sequenceDiatonic", v.sequenceDiatonic}};
            // (newer parts only when set: files from before them stay as they were)
            if(v.transposeAccumulate) harmony["variation"]["transposeAccumulate"] = true;
            if(v.transposeDirection != 0) harmony["variation"]["transposeDirection"] = v.transposeDirection;
            if(v.remodes()) harmony["variation"]["modes"] = {{"list", v.modes}, {"unit", v.modeUnit}, {"every", v.modeEvery}};
        }
        json["harmony"] = std::move(harmony);
    }
    if(sequence.turns.shown || !sequence.turns.regions.empty() || !sequence.turns.density.defaults() || !sequence.turns.silence.defaults()) {
        ofJson regions = ofJson::array();
        for(const auto& turn : sequence.turns.regions) {
            ofJson weights = ofJson::array();
            // (a row of one value is written as that value)
            for(const auto& entry : turn.weights) {
                if(entry.second.size() == 1) weights.push_back({entry.first, entry.second.front()});
                else weights.push_back({entry.first, entry.second});
            }
            regions.push_back({{"id", turn.id}, {"startBeat", turn.startBeat}, {"durationBeats", turn.durationBeats}, {"stepBeats", turn.stepBeats},
                               {"seats", turn.seats}, {"hold", turn.hold}, {"seed", turn.seed}, {"weights", weights}});
            if(turn.mixerSolo) regions.back()["mixerSolo"] = true;   // (written only when on: older files stay as they were)
        }
        json["turns"] = {{"shown", sequence.turns.shown}, {"regions", regions}};
        // The Dialogue's Silence, where it is not the default (off).
        if(const auto& silence = sequence.turns.silence; !silence.defaults())
            json["turns"]["silence"] = {{"chance", silence.chance}, {"every", silence.every}, {"offset", silence.offset},
                                        {"length", silence.length}, {"immune", silence.immune}, {"seed", silence.seed}};
        // The Dialogue's Density, where it is not the default (1, no curve, both, evenly).
        if(const auto& density = sequence.turns.density; !density.defaults()) {
            ofJson points = ofJson::array();
            for(const auto& point : density.points) points.push_back({point.first, point.second});
            json["turns"]["density"] = {{"amount", density.amount},
                                        {"acts", density.acts == 0 ? "Notes" : density.acts == 1 ? "Clips" : "Both"},
                                        {"mode", density.mode == 1 ? "OneByOne" : "Evenly"},
                                        {"relax", density.relax}, {"immune", density.immune}, {"order", density.order},
                                        {"points", points}};
        }
    }
    return json;
}
namespace {

// A non-finite number is written to JSON as null, and reading a null where a
// number is expected throws -- which skipped the whole track holding it. Drop
// null members, so every field falls back to its default, and read null array
// entries as 0.
ofJson withoutNulls(const ofJson& json) {
    if(json.is_object()) {
        ofJson result = ofJson::object();
        for(auto it = json.begin(); it != json.end(); ++it)
            if(!it.value().is_null()) result[it.key()] = withoutNulls(it.value());
        return result;
    }
    if(json.is_array()) {
        ofJson result = ofJson::array();
        for(const auto& item : json) result.push_back(item.is_null() ? ofJson(0) : withoutNulls(item));
        return result;
    }
    return json;
}
} // namespace

void ofxOceanodeTimelineManager::fromJson(const ofJson& input) {
    // Track ids repeat between files: nothing played before may carry over.
    playback = PlaybackState();
    const ofJson json = upgradeTimelineDocument(withoutNulls(input), false);
    const int fileVersion = json.value("version", kPresetVersion);
    if(fileVersion > kPresetVersion) {
        ofLogWarning("ofxOceanodeTimeline")
            << "Timeline was written by a newer version (" << fileVersion << " > " << kPresetVersion
            << "); anything this build does not know about will be dropped on the next save.";
    }
    clear();
    if(!json.is_object()) return;
    timebase = json.value("timebase", std::string("Beats")) == "Time"
        ? ofxOceanodeTimelineTimebase::Time
        : ofxOceanodeTimelineTimebase::Beats;
    if(json.contains("view")) viewFromJson(json["view"], viewState);
    playOnPresetLoad = json.value("playOnPresetLoad", false);
    projectChannels = std::clamp(json.value("projectChannels", 2), 1, 64);

    if(json.contains("tempo") && json["tempo"].is_object()) {
        const auto& tempo = json["tempo"];
        bpmAutomationEnabled = tempo.value("enabled", false);
        bpmLaneCollapsed = tempo.value("collapsed", true);
        bpmLaneVisible = tempo.value("visible", false);
        setBpmRange(tempo.value("minimum", 20.0f), tempo.value("maximum", 300.0f));
        bpmWander = ofxOceanodeTimelineTempoWanderTools::fromJson(tempo);
        bpmLive = ofxOceanodeTimelineTempoLfoTools::fromJson(tempo);
        bpmInterpolation = tempo.value("interpolation", std::string("Linear"));
        if(bpmInterpolation != "Step" && bpmInterpolation != "Linear" &&
           bpmInterpolation != "Log / Exp" && bpmInterpolation != "Sigmoid") {
            bpmInterpolation = "Linear";
        }
        if(tempo.contains("points") && tempo["points"].is_array()) {
            for(const auto& point : tempo["points"]) {
                if(!point.is_object()) continue;
                bpmAutomationPoints.push_back({
                    std::max(0.0, point.value("beat", 0.0)),
                    ofClamp(point.value("bpm", 120.0f), bpmMinimum, bpmMaximum)
                });
            }
        }
        std::sort(bpmAutomationPoints.begin(), bpmAutomationPoints.end(), [](const auto& a, const auto& b) {
            return a.beat < b.beat;
        });
        if(tempo.contains("tensions") && tempo["tensions"].is_array()) {
            for(const auto& tensionJson : tempo["tensions"]) {
                if(!tensionJson.is_object()) continue;
                bpmCurveTensions.push_back({
                    ofClamp(tensionJson.value("inflection", 0.5f), 0.01f, 0.99f),
                    ofClamp(tensionJson.value("steepness", 1.0f), 0.1f, 10.0f)
                });
            }
        }
        bpmCurveTensions.resize(bpmAutomationPoints.empty() ? 0 : bpmAutomationPoints.size() - 1);
    }
    if(json.contains("markers") && json["markers"].is_array()) {
        for(const auto& markerJson : json["markers"]) {
            if(!markerJson.is_object()) continue;
            try {
                const std::string id = addMarker(markerJson.value("beat", 0.0), markerJson.value("name", std::string()));
                const std::string savedId = markerJson.value("id", std::string());
                if(!savedId.empty() && getMarker(savedId) == nullptr)
                    for(auto& marker : markers) if(marker.id == id) marker.id = savedId;
            } catch(const std::exception& e) {
                ofLogError("ofxOceanodeTimeline") << "Skipped a marker that could not be read: " << e.what();
            }
        }
    }
    if(json.contains("timeSignature") && json["timeSignature"].is_object()) {
        const auto& signature = json["timeSignature"];
        setTimeSignature(signature.value("numerator", 4), signature.value("denominator", 4));
    }
    {
        const auto it = json.find("masterGridBeats");
        masterGridBeats = it != json.end() && it->is_number() ? ofClamp(it->get<double>(), 0.0, 16.0) : 0.25;
    }
    if(json.contains("scheduling") && json["scheduling"].is_object()) {
        const auto& scheduling = json["scheduling"];
        setSchedulingEnabled(scheduling.value("enabled", true));
        setSchedulingLookaheadMs(scheduling.value("lookaheadMs", 120.0));
        setSchedulingLookaheadAdaptive(scheduling.value("adaptive", true));
    }
    // Every clip, lane and loop below is about to be replaced.
    invalidateSchedule();

    // The root canvas's timelines.
    canvasFromJson(rootTimelines, json);
    // Macro Morphing Track sources are read from their folders again: the
    // project holds no copy of their timelines (a "morphSourceEdits" entry
    // left by an earlier version is ignored, and gone at the next save).
    if(!isEngine()) clearMorphDocuments();
    // Before version 16 the loop at the top level was the global
    // transport's, shared by every timeline linked to it: now each
    // timeline's own. The root canvas's timelines linked to the global
    // transport take the file's, where they had none of their own.
    if(fileVersion < 16 && json.contains("loop") && json["loop"].is_object()) {
        const auto& loop = json["loop"];
        for(auto& timeline : rootTimelines.timelines) {
            auto& play = timeline->play;
            if(play.free || play.loopEnabled) continue;
            play.loopEnabled = loop.value("enabled", false);
            play.loopStartBeat = std::max(0.0, loop.value("startBeat", 0.0));
            play.loopEndBeat = std::max(play.loopStartBeat + 1.0 / 24.0, loop.value("endBeat", 4.0));
        }
    }
    // Older files kept whose clips a macro's nodes followed, and which
    // timelines played free, apart from the timelines: now in their settings
    // (a macro's apply as its timelines load).
    if(json.contains("clipFollow") && json["clipFollow"].is_array())
        for(const auto& entry : json["clipFollow"])
            if(entry.is_object()) {
                const auto ref = normalizedRef({entry.value("canvas", std::string()), entry.value("timeline", std::string())});
                if(findTimeline(ref) != nullptr) setNodesFollowClips(ref, true);
                else legacyClipFollowTimelines.insert(ref);
            }
    if(json.contains("windows") && json["windows"].is_array())
        for(const auto& entry : json["windows"])
            if(entry.is_object()) {
                TimelineWindow window;
                window.id = entry.value("id", static_cast<int>(timelineWindows.size()) + 1);
                window.ref = normalizedRef({entry.value("canvas", std::string()), entry.value("timeline", std::string())});
                window.view = viewState;
                if(entry.contains("view")) viewFromJson(entry["view"], window.view);
                if(entry.contains("rightEdgeTool") && entry["rightEdgeTool"].is_string())
                    window.rightEdgeTool = endEditFromString(entry["rightEdgeTool"].get<std::string>());
                timelineWindows.push_back(window);
            }
    // Every timeline lives in a window of its own; a preset saved with none
    // (an older one, or every window closed) opens the root canvas's first
    // timeline, so it is on screen after the load (the Window menu lists the rest).
    if(timelineWindows.empty() && !rootTimelines.timelines.empty())
        openTimelineWindow({std::string(), rootTimelines.timelines.front()->timelineId});
    if(json.contains("players") && json["players"].is_array())
        for(const auto& player : json["players"])
            if(player.is_object()) {
                const auto ref = normalizedRef({player.value("canvas", std::string()), player.value("timeline", std::string())});
                if(auto* sequence = findTimeline(ref)) sequence->play.free = true;
                else legacyFreeTimelines.insert(ref);
            }
    invalidateEvaluationIndexes();
}

// A sequence's content from what sequenceContentToJson wrote: its tracks
// (ids made unique, folders and groups following any renaming), clip
// groups and play settings. The sequence keeps where it is (its id, canvas
// and further timelines); its counters continue after the highest id read.
void ofxOceanodeTimelineManager::sequenceContentFromJson(ofxOceanodeTimelineSequence& sequence, const ofJson& json) {
    sequence.tracks.clear();
    sequence.clipGroups.clear();
    sequence.patternClipGroups.clear();
    sequence.pattern = 0;
    sequence.play = {};
    sequence.harmony = {};
    sequence.turns = {};
    if(json.is_object() && json.contains("turns") && json["turns"].is_object()) {
        const auto& t = json["turns"];
        sequence.turns.shown = t.value("shown", false);
        if(t.contains("regions") && t["regions"].is_array())
            for(const auto& r : t["regions"]) {
                if(!r.is_object()) continue;
                ofxOceanodeTimelineTurn turn;
                turn.id = r.value("id", std::string());
                turn.startBeat = std::max(0.0, r.value("startBeat", 0.0));
                turn.durationBeats = std::max(0.25, r.value("durationBeats", 16.0));
                turn.stepBeats = std::clamp(r.value("stepBeats", 4.0), 0.25, 4096.0);
                turn.seats = std::clamp(r.value("seats", 1), 1, 64);
                turn.hold = r.value("hold", false);
                turn.mixerSolo = r.value("mixerSolo", false);
                turn.seed = std::clamp(r.value("seed", 0), 0, 99999);
                if(r.contains("weights") && r["weights"].is_array())
                    for(const auto& w : r["weights"]) {
                        if(!w.is_array() || w.size() < 2 || !w[0].is_string()) continue;
                        std::vector<float> row;
                        if(w[1].is_number()) row.push_back(ofClamp(w[1].get<float>(), 0.0f, 1.0f));
                        else if(w[1].is_array())
                            for(const auto& value : w[1]) if(value.is_number() && row.size() < 256) row.push_back(ofClamp(value.get<float>(), 0.0f, 1.0f));
                        if(row.empty()) row.push_back(1.0f);
                        turn.weights.emplace_back(w[0].get<std::string>(), std::move(row));
                    }
                if(!turn.id.empty()) sequence.turns.regions.push_back(std::move(turn));
            }
        // Its Silence (a missing key is the default: off).
        if(t.contains("silence") && t["silence"].is_object()) {
            const auto& q = t["silence"];
            auto& silence = sequence.turns.silence;
            if(q.contains("chance") && q["chance"].is_number()) silence.chance = ofClamp(q["chance"].get<float>(), 0.0f, 1.0f);
            if(q.contains("every") && q["every"].is_number()) silence.every = std::clamp(q["every"].get<double>(), 1.0 / 16.0, 4096.0);
            if(q.contains("offset") && q["offset"].is_number()) silence.offset = std::clamp(q["offset"].get<double>(), -4096.0, 4096.0);
            if(q.contains("length") && q["length"].is_number()) silence.length = q["length"].get<double>();
            silence.length = std::clamp(silence.length, 1.0 / 96.0, silence.every - 1.0 / 96.0);
            if(q.contains("seed") && q["seed"].is_number()) silence.seed = std::clamp(q["seed"].get<int>(), 0, 99999);
            if(q.contains("immune") && q["immune"].is_array())
                for(const auto& id : q["immune"])
                    if(id.is_string() && std::find(silence.immune.begin(), silence.immune.end(), id.get<std::string>()) == silence.immune.end())
                        silence.immune.push_back(id.get<std::string>());
        }
        // Its Density (a missing key is the default).
        if(t.contains("density") && t["density"].is_object()) {
            const auto& d = t["density"];
            auto& density = sequence.turns.density;
            if(d.contains("amount") && d["amount"].is_number()) density.amount = ofClamp(d["amount"].get<float>(), 0.0f, 2.0f);
            if(d.contains("acts") && d["acts"].is_string()) {
                const auto acts = d["acts"].get<std::string>();
                density.acts = acts == "Notes" ? 0 : acts == "Clips" ? 1 : 2;
            }
            if(d.contains("mode") && d["mode"].is_string()) density.mode = d["mode"].get<std::string>() == "OneByOne" ? 1 : 0;
            if(d.contains("relax") && d["relax"].is_boolean()) density.relax = d["relax"].get<bool>();
            auto ids = [&](const char* name, std::vector<std::string>& out) {
                if(!d.contains(name) || !d[name].is_array()) return;
                for(const auto& id : d[name])
                    if(id.is_string() && std::find(out.begin(), out.end(), id.get<std::string>()) == out.end()) out.push_back(id.get<std::string>());
            };
            ids("immune", density.immune);
            ids("order", density.order);
            if(d.contains("points") && d["points"].is_array())
                for(const auto& point : d["points"]) {
                    if(!point.is_array() || point.size() < 2 || !point[0].is_number() || !point[1].is_number() || density.points.size() >= 4096) continue;
                    density.points.emplace_back(std::max(0.0, point[0].get<double>()), ofClamp(point[1].get<float>(), 0.0f, 2.0f));
                }
            std::stable_sort(density.points.begin(), density.points.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        }
    }
    if(json.is_object() && json.contains("harmony") && json["harmony"].is_object()) {
        const auto& h = json["harmony"];
        auto& harmony = sequence.harmony;
        harmony.shown = h.value("shown", false);
        harmony.follow = std::clamp(h.value("follow", 1), 0, 2);
        harmony.auditionTrack = h.value("audition", std::string());
        harmony.transpose = std::clamp(h.value("transpose", 0), -12, 12);
        harmony.degreeShift = std::clamp(h.value("shift", 0), -7, 7);
        harmony.inversion = std::clamp(h.value("inversion", 0), 0, 3);
        harmony.negative = h.value("negative", false);
        harmony.glide = h.contains("glide") && h["glide"].is_number() ? std::clamp(h["glide"].get<float>(), 0.0f, 16.0f) : -1.0f;
        if(h.contains("followers") && h["followers"].is_array())
            for(const auto& f : h["followers"]) if(f.is_string()) harmony.followers.push_back(f.get<std::string>());
        if(h.contains("keys") && h["keys"].is_array())
            for(const auto& k : h["keys"]) {
                if(!k.is_object()) continue;
                ofxOceanodeTimelineHarmonyKey key;
                key.beat = k.value("beat", 0.0); key.tonic = k.value("tonic", 0); key.mode = k.value("mode", 0);
                if(k.contains("scale") && k["scale"].is_array()) {
                    for(const auto& v : k["scale"]) if(v.is_number()) key.scale.push_back(((static_cast<int>(std::lround(v.get<double>())) % 12) + 12) % 12);
                    std::sort(key.scale.begin(), key.scale.end());
                    key.scale.erase(std::unique(key.scale.begin(), key.scale.end()), key.scale.end());
                    if(!key.scale.empty() && key.scale.front() != 0) key.scale.insert(key.scale.begin(), 0);
                }
                harmony.keys.push_back(key);
            }
        if(h.contains("chords") && h["chords"].is_array())
            for(const auto& c : h["chords"]) {
                if(!c.is_object()) continue;
                ofxOceanodeTimelineHarmonyChord chord;
                chord.beat = c.value("beat", 0.0); chord.length = std::max(1.0 / 64.0, c.value("length", 4.0));
                chord.root = c.value("root", 0); chord.bass = c.value("bass", -1); chord.quality = c.value("quality", std::string());
                chord.scale = c.value("scale", false);
                if(c.contains("stack") && c["stack"].is_array() && c["stack"].size() == 2 && c["stack"][0].is_number_integer() && c["stack"][1].is_number_integer()) {
                    chord.stackSize = std::clamp(c["stack"][0].get<int>(), 0, 7);
                    chord.stackStep = std::clamp(c["stack"][1].get<int>(), 1, 6);
                }
                if(c.contains("iv") && c["iv"].is_array()) {
                    chord.intervals.clear();
                    for(const auto& v : c["iv"]) if(v.is_number()) chord.intervals.push_back(v.get<int>());
                }
                if(c.contains("markov") && c["markov"].is_object()) {
                    const auto& mj = c["markov"];
                    ofxOceanodeTimelineHarmonyMarkov m;
                    m.step = std::max(1.0 / 24.0, mj.value("step", 4.0));
                    m.drift = std::clamp(mj.value("drift", 1.0f), 0.0f, 1.0f);
                    m.landing = std::max(-1, mj.value("landing", -1));
                    m.boldness = std::clamp(mj.value("boldness", 0.0f), -1.0f, 1.0f);
                    if(mj.contains("states") && mj["states"].is_array())
                        for(const auto& sj : mj["states"]) {
                            if(!sj.is_object()) continue;
                            ofxOceanodeTimelineHarmonyMarkovState st;
                            st.text = sj.value("text", std::string("I"));
                            st.typed = sj.value("typed", false);
                            st.weight = std::clamp(sj.value("weight", 1.0f), 0.0f, 1.0f);
                            if(sj.contains("alternatives") && sj["alternatives"].is_array())
                                for(const auto& aj : sj["alternatives"]) {
                                    if(!aj.is_object()) continue;
                                    ofxOceanodeTimelineHarmonyMarkovChoice alt;
                                    alt.text = aj.value("text", std::string("I"));
                                    alt.typed = aj.value("typed", false);
                                    alt.weight = std::clamp(aj.value("weight", 1.0f), 0.0f, 1.0f);
                                    st.alternatives.push_back(std::move(alt));
                                }
                            if(sj.contains("weights") && sj["weights"].is_array())
                                for(const auto& w : sj["weights"]) if(w.is_number()) st.weights.push_back(std::clamp(w.get<float>(), 0.0f, 1.0f));
                            m.states.push_back(std::move(st));
                        }
                    chord.markov.push_back(std::move(m));
                }
                harmony.chords.push_back(chord);
            }
        harmony.seed = std::max(0, h.value("seed", 0));
        if(h.contains("variation") && h["variation"].is_object()) {
            const auto& vj = h["variation"];
            auto& v = harmony.variation;
            v.transposeChance = std::clamp(vj.value("transposeChance", 0.0f), 0.0f, 1.0f);
            v.transposeRange = std::clamp(vj.value("transposeRange", 0), 0, 24);
            v.transposeQuantize = std::clamp(vj.value("transposeQuantize", 1), 1, 12);
            v.transposeDiatonic = vj.value("transposeDiatonic", false);
            v.transposeUnit = std::clamp(vj.value("transposeUnit", 0), 0, 2);
            v.transposeEvery = std::max(1.0 / 24.0, vj.value("transposeEvery", 1.0));
            v.inversionChance = std::clamp(vj.value("inversionChance", 0.0f), 0.0f, 1.0f);
            v.inversionRange = std::clamp(vj.value("inversionRange", 0), 0, 6);
            v.inversionUnit = std::clamp(vj.value("inversionUnit", 0), 0, 2);
            v.inversionEvery = std::max(1.0 / 24.0, vj.value("inversionEvery", 1.0));
            if(vj.contains("sequence") && vj["sequence"].is_array())
                for(const auto& x : vj["sequence"]) if(x.is_number()) v.sequence.push_back(std::clamp(x.get<int>(), -24, 24));
            v.sequenceUnit = std::clamp(vj.value("sequenceUnit", 2), 0, 2);
            v.sequenceEvery = std::max(1.0 / 24.0, vj.value("sequenceEvery", 1.0));
            v.sequenceModulo = std::clamp(vj.value("sequenceModulo", 12), 0, 48);
            v.sequenceDiatonic = vj.value("sequenceDiatonic", false);
            v.transposeAccumulate = vj.value("transposeAccumulate", false);
            v.transposeDirection = std::clamp(vj.value("transposeDirection", 0), 0, 2);
            if(vj.contains("modes") && vj["modes"].is_object()) {
                const auto& mj = vj["modes"];
                if(mj.contains("list") && mj["list"].is_array())
                    for(const auto& x : mj["list"]) if(x.is_number_integer() && v.modes.size() < 64) v.modes.push_back(std::clamp(x.get<int>(), 0, 8));
                v.modeUnit = std::clamp(mj.value("unit", 0), 0, 2);
                v.modeEvery = std::max(1.0 / 24.0, mj.value("every", 1.0));
            }
        }
    }
    sequence.nextTrackNumber = 1;
    sequence.nextBindingNumber = 1;
    sequence.nextClipNumber = 1;
    sequence.nextLaneNumber = 1;
    sequence.nextGroupNumber = 1;
    if(!json.is_object()) return;
    std::set<std::string> loadedTrackIds;
    std::set<std::string> loadedBindingIds;
    std::set<std::string> loadedClipIds;
    std::set<std::string> loadedLaneIds;
    std::set<std::string> loadedGroupIds;
    // clipGroups (parsed after the tracks loop below) references clips by
    // the track/clip id *as saved in the file*. uniqueLoadedId can remap an
    // id that collides with one already loaded (or that was empty), so the
    // original-id -> final-id mapping is recorded here as each track/clip
    // loads, and consulted when resolving a group's members afterwards.
    std::map<std::string, std::string> loadedTrackIdRemap;
    std::map<std::string, std::string> loadedClipIdRemap;
    // The clips of a pattern other than the current one, by their id here: their pattern.
    std::map<std::string, int> loadedClipPattern;
    auto uniqueLoadedId = [&](std::string candidate, const char* prefix,
                              uint64_t& counter, std::set<std::string>& usedIds) {
        if(!candidate.empty() && usedIds.insert(candidate).second) return candidate;
        do {
            candidate = ofxOceanodeTimelineSequence::makeId(prefix, counter++);
        } while(!usedIds.insert(candidate).second);
        return candidate;
    };

    const ofJson tracks = json.contains("tracks") && json["tracks"].is_array() ? json["tracks"] : ofJson::array();
    for(const auto& trackJson : tracks) {
        if(!trackJson.is_object()) continue;
        // One unreadable track (a field of the wrong type throws) is skipped
        // instead of losing the whole timeline.
        try {
        ofxOceanodeTimelineTrack track;
        // Saved binding id -> loaded binding id (ids can be renamed on a
        // collision, and a duplicate parameter maps onto the row kept).
        std::map<std::string, std::string> bindingRemap;
        auto mapBinding = [&](const std::string& savedId) {
            const auto it = bindingRemap.find(savedId);
            return it == bindingRemap.end() ? savedId : it->second;
        };
        const std::string originalTrackId = trackJson.value("id", std::string());
        track.id = uniqueLoadedId(originalTrackId, "timeline_track", sequence.nextTrackNumber, loadedTrackIds);
        if(!originalTrackId.empty()) loadedTrackIdRemap[originalTrackId] = track.id;
        track.isWaveTrack = trackJson.value("isWaveTrack", false);
        track.isGlobalTrack = !track.isWaveTrack && trackJson.value("isGlobalTrack", false);
        track.name = sequence.makeUniqueTrackName(trackJson.value("name", std::string("Timeline Track")));
        track.collapsed = trackJson.value("collapsed", false);
        track.unfoldedRowHeight = trackJson.value("unfoldedRowHeight", 0.0f);
        track.trackHeight = trackJson.value("trackHeight", 0.0f);
        track.muted = trackJson.value("muted", false);
        track.solo = trackJson.value("solo", false);
        track.waveTrackHeight = trackJson.value("waveTrackHeight", 96.0f);
        track.waveVolume = ofClamp(trackJson.value("waveVolume", 1.0f), 0.0f, 4.0f);
        // Track automation is always present for Wave Tracks. The old flag is
        // still read for compatibility, but it must not make legacy presets
        // lose the default automation lane.
        track.waveVolumeShapesWaveform = trackJson.value("waveVolumeShapesWaveform", false);
        track.waveVolumeAutomationEnabled = track.isWaveTrack ||
            trackJson.value("waveVolumeAutomationEnabled", false);
        track.latencyOffsetMs = ofClamp(trackJson.value("latencyOffsetMs", 0.0f), -kMaxTrackLatencyOffsetMs, kMaxTrackLatencyOffsetMs);
        // Older files have no folders: every track at the top level.
        track.isFolder = trackJson.value("isFolder", false);
        track.parentId = trackJson.value("parentId", std::string());
        track.macroCanvas = trackJson.value("macroCanvas", std::string());
        track.macroGate = trackJson.value("macroGate", false);
        // (A file before version 15 left it out for the canvas's then-default timeline: "tl_1" now.)
        track.macroTimeline = track.macroCanvas.empty() ? std::string() : trackJson.value("macroTimeline", std::string());
        if(!track.macroCanvas.empty() && track.macroTimeline.empty()) track.macroTimeline = "tl_1";
        if(trackJson.contains("foldedPads") && trackJson["foldedPads"].is_array())
            for(const auto& name : trackJson["foldedPads"]) if(name.is_string()) track.foldedPads.push_back(name.get<std::string>());
        if(trackJson.contains("padControls") && trackJson["padControls"].is_object())
            for(const auto& [node, names] : trackJson["padControls"].items()) {
                if(!names.is_array()) continue;
                auto& list = track.padControls[node];
                for(const auto& name : names) if(name.is_string()) list.push_back(name.get<std::string>());
            }
        track.mixerRole = trackJson.value("mixerRole", std::string());
        track.mixerIndex = track.mixerRole.empty() ? -1 : trackJson.value("mixerIndex", -1);
        track.mixerCanvas = track.mixerRole.empty() ? std::string() : trackJson.value("mixerCanvas", std::string());
        track.mixerNode = track.mixerRole.empty() ? std::string() : trackJson.value("mixerNode", std::string());
        track.channelSource = trackJson.value("channelSource", std::string());
        {
            // (An array; one object alone, as first written, reads too.)
            auto readRelation = [&](const ofJson& json) {
                if(!json.is_object()) return;
                ofxOceanodeTimelineTrack::Relation relation;
                relation.trackId = json.value("track", std::string());
                { const std::string mode = json.value("mode", std::string("Avoid")); relation.mode = mode == "Follow" ? 1 : mode == "Answer" ? 2 : 0; }
                relation.after = std::clamp(json.value("after", 2.0), 1.0 / 24.0, 256.0);
                relation.amount = ofClamp(json.value("amount", 1.0f), 0.0f, 1.0f);
                relation.low = ofClamp(json.value("low", 0.0f), 0.0f, 1.0f);
                relation.high = ofClamp(json.value("high", 1.0f), 0.0f, 1.0f);
                const std::string reads = json.value("reads", std::string("Notes")), acts = json.value("acts", std::string("Notes"));
                relation.reads = reads == "Clips" ? 1 : reads == "Held" ? 2 : 0;
                relation.acts = acts == "Clip" ? 1 : acts == "Swell" ? 2 : 0;
                // (A track may read another more than once: up to three readings of it.)
                if(!relation.trackId.empty() && std::count_if(track.relations.begin(), track.relations.end(),
                                                               [&](const auto& other) { return other.trackId == relation.trackId; }) < 3) track.relations.push_back(relation);
            };
            if(trackJson.contains("phrases") && trackJson["phrases"].is_object()) {
                const auto& phrases = trackJson["phrases"];
                track.phraseMax = std::clamp(std::floor(phrases.value("max", 0.0) + 0.5), 0.0, 4096.0);
                track.phraseMin = track.phraseMax <= 0.0 ? 0.0 : std::clamp(std::floor(phrases.value("min", 1.0) + 0.5), 1.0, track.phraseMax);
                track.phraseChance = ofClamp(phrases.value("chance", 1.0f), 0.0f, 1.0f);
                track.phraseSeed = std::clamp(phrases.value("seed", 0), 0, 99999);
            }
            if(trackJson.contains("relations") && trackJson["relations"].is_array()) for(const auto& json : trackJson["relations"]) readRelation(json);
            else if(trackJson.contains("relation")) readRelation(trackJson["relation"]);
        }
        track.channelCanvas = track.channelSource.empty() ? std::string() : trackJson.value("channelCanvas", std::string());
        // A Macro Morphing Track: a timeline has one. A file with more keeps
        // its first; the others load as ordinary tracks, without their
        // sources (their clips stay where they were).
        track.isMorphTrack = !track.isWaveTrack && !track.isGlobalTrack && !track.isFolder && track.macroCanvas.empty() &&
                             trackJson.value("isMorphTrack", false);
        if(track.isMorphTrack && std::any_of(sequence.tracks.begin(), sequence.tracks.end(),
                                             [](const auto& loaded) { return loaded.isMorphTrack; })) {
            track.isMorphTrack = false;
            ofLogWarning("ofxOceanodeTimeline")
                << "A timeline has one Macro Morphing Track: \"" << track.name << "\" was loaded as an ordinary track.";
        }
        // A Marker Track: a timeline has one. A file with more keeps its
        // first; the others load as ordinary (empty) tracks.
        track.isMarkerTrack = !track.isWaveTrack && !track.isGlobalTrack && !track.isFolder && track.macroCanvas.empty() &&
                              !track.isMorphTrack && trackJson.value("isMarkerTrack", false);
        if(track.isMarkerTrack && std::any_of(sequence.tracks.begin(), sequence.tracks.end(),
                                              [](const auto& loaded) { return loaded.isMarkerTrack; })) {
            track.isMarkerTrack = false;
            ofLogWarning("ofxOceanodeTimeline")
                << "A timeline has one Marker Track: \"" << track.name << "\" was loaded as an ordinary track.";
        }
        track.trackMarkers.clear();
        // (It plays nothing: a mute or solo it was saved with would only silence the others.)
        if(track.isMarkerTrack) track.muted = track.solo = false;
        if(track.isMarkerTrack && trackJson.contains("markers") && trackJson["markers"].is_array()) {
            std::set<int> uids;
            for(const auto& markerJson : trackJson["markers"]) {
                if(!markerJson.is_object()) continue;
                ofxOceanodeTimelineTrackMarker marker;
                marker.uid = markerJson.value("uid", 0);
                marker.beat = std::max(0.0, markerJson.value("beat", 0.0));
                if(!std::isfinite(marker.beat)) marker.beat = 0.0;
                marker.title = markerJson.value("title", std::string());
                marker.description = markerJson.value("description", std::string());
                if(markerJson.contains("color") && markerJson["color"].is_object()) {
                    const auto& colorJson = markerJson["color"];
                    marker.color = ofColor(static_cast<unsigned char>(ofClamp(colorJson.value("r", 210), 0, 255)),
                                           static_cast<unsigned char>(ofClamp(colorJson.value("g", 80), 0, 255)),
                                           static_cast<unsigned char>(ofClamp(colorJson.value("b", 80), 0, 255)),
                                           static_cast<unsigned char>(ofClamp(colorJson.value("a", 255), 0, 255)));
                }
                // (A repeated uid, from a hand-edited file, gets a free one.)
                while(uids.count(marker.uid)) ++marker.uid;
                uids.insert(marker.uid);
                track.trackMarkers.push_back(marker);
            }
            std::stable_sort(track.trackMarkers.begin(), track.trackMarkers.end(),
                             [](const auto& a, const auto& b) { return a.beat < b.beat; });
        }
        if(track.isMorphTrack && trackJson.contains("morphState")) {
            // (Text; an object in the first files written with the track.)
            const auto& stored = trackJson["morphState"];
            track.morphState = stored.is_string() ? ofJson::parse(stored.get<std::string>(), nullptr, false) : stored;
            if(track.morphState.is_discarded()) track.morphState = ofJson();
            track.morphStateStamp = ofxOceanodeTimelineMorphTransition::nextStamp();
        }
        if(track.isMorphTrack && trackJson.contains("morphPreloadSeconds") && trackJson["morphPreloadSeconds"].is_number()) {
            track.morphPreloadSeconds = ofClamp(trackJson["morphPreloadSeconds"].get<float>(), 0.0f, 30.0f);
        }
        track.morphOthersFolded = track.isMorphTrack && trackJson.value("morphOthersFolded", false);
        const bool unfolds = !track.macroCanvas.empty() || track.isMorphTrack;
        track.macroUnfolded = unfolds && trackJson.value("macroUnfolded", false);
        track.macroFoldedTimelines.clear();
        if(unfolds && trackJson.contains("macroFoldedTimelines") && trackJson["macroFoldedTimelines"].is_array())
            for(const auto& folded : trackJson["macroFoldedTimelines"])
                if(folded.is_string()) track.macroFoldedTimelines.push_back(folded.get<std::string>());
        track.macroPreRollMs = ofClamp(trackJson.value("macroPreRollMs", 100.0f), 0.0f, kMaxMacroGateMs);
        track.macroTailMs = ofClamp(trackJson.value("macroTailMs", 500.0f), 0.0f, kMaxMacroGateMs);
        // A file without it was written with straight segments (see below).
        track.waveVolumeInterpolation = trackJson.value("waveVolumeInterpolation", std::string("Linear"));
        // (Absent: no filter.)
        if(trackJson.contains("waveFilter") && trackJson["waveFilter"].is_object()) {
            const auto& filterJson = trackJson["waveFilter"];
            track.waveFilterType = std::clamp(filterJson.value("type", 0), 0, 3);
            track.waveFilterCutoff = ofClamp(filterJson.value("cutoff", 1.0f), 0.0f, 1.0f);
            track.waveFilterResonance = ofClamp(filterJson.value("resonance", 0.0f), 0.0f, 1.0f);
            auto readCurve = [&](const char* key, std::vector<ofxOceanodeTimelineCurvePoint>& points,
                                 std::vector<ofxOceanodeTimelineCurveTension>& tensions, bool& enabled) {
                if(!filterJson.contains(key) || !filterJson[key].is_object()) return;
                const auto& json = filterJson[key];
                enabled = json.value("enabled", false);
                if(json.contains("points") && json["points"].is_array())
                    for(const auto& pointJson : json["points"])
                        if(pointJson.is_object())
                            points.push_back({std::max(0.0, pointJson.value("beat", 0.0)),
                                              ofClamp(pointJson.value("value", 0.0f), 0.0f, 1.0f)});
                std::stable_sort(points.begin(), points.end(), [](const auto& a, const auto& b) { return a.beat < b.beat; });
                if(json.contains("tensions") && json["tensions"].is_array())
                    for(const auto& tensionJson : json["tensions"])
                        if(tensionJson.is_object())
                            tensions.push_back({ofClamp(tensionJson.value("inflection", 0.5f), 0.01f, 0.99f),
                                                ofClamp(tensionJson.value("steepness", 1.0f), 0.1f, 10.0f)});
                tensions.resize(points.size() > 1 ? points.size() - 1 : 0);
            };
            readCurve("cutoffCurve", track.waveFilterCutoffPoints, track.waveFilterCutoffTensions, track.waveFilterCutoffAutomation);
            readCurve("resonanceCurve", track.waveFilterResonancePoints, track.waveFilterResonanceTensions, track.waveFilterResonanceAutomation);
        }
        if(trackJson.contains("waveVolumePoints") && trackJson["waveVolumePoints"].is_array()) {
            for(const auto& pointJson : trackJson["waveVolumePoints"]) {
                if(!pointJson.is_object()) continue;
                track.waveVolumePoints.push_back({
                    std::max(0.0, pointJson.value("beat", 0.0)),
                    ofClamp(pointJson.value("value", 1.0f), 0.0f, 4.0f)
                });
            }
        }
        std::sort(track.waveVolumePoints.begin(), track.waveVolumePoints.end(),
                  [](const auto& a, const auto& b) { return a.beat < b.beat; });
        if(trackJson.contains("waveVolumeTensions") && trackJson["waveVolumeTensions"].is_array()) {
            for(const auto& tensionJson : trackJson["waveVolumeTensions"]) {
                if(!tensionJson.is_object()) continue;
                track.waveVolumeTensions.push_back({
                    ofClamp(tensionJson.value("inflection", 0.5f), 0.01f, 0.99f),
                    ofClamp(tensionJson.value("steepness", 1.0f), 0.1f, 10.0f)
                });
            }
        }
        track.waveVolumeTensions.resize(track.waveVolumePoints.size() > 1 ? track.waveVolumePoints.size() - 1 : 0);
        // Straight segments are sigmoid ones left neutral: the same sound, and they can then be bent.
        if(track.waveVolumeInterpolation == "Linear") {
            track.waveVolumeInterpolation = "Sigmoid";
            for(auto& tension : track.waveVolumeTensions) tension = ofxOceanodeTimelineCurveTension{};
        }
        if(trackJson.contains("color") && trackJson["color"].is_object()) {
            const auto& colorJson = trackJson["color"];
            track.color = ofColor(
                static_cast<unsigned char>(ofClamp(colorJson.value("r", 65), 0, 255)),
                static_cast<unsigned char>(ofClamp(colorJson.value("g", 165), 0, 255)),
                static_cast<unsigned char>(ofClamp(colorJson.value("b", 245), 0, 255)),
                static_cast<unsigned char>(ofClamp(colorJson.value("a", 255), 0, 255))
            );
        }

        if(trackJson.contains("bindings") && trackJson["bindings"].is_array()) {
            for(const auto& bindingJson : trackJson["bindings"]) {
                if(!bindingJson.is_object()) continue;
                ofxOceanodeTimelineParameterBinding binding;
                const std::string savedBindingId = bindingJson.value("id", std::string());
                binding.parameterPath = bindingJson.value("parameterPath", std::string());
                if(binding.parameterPath.empty()) continue;
                const auto duplicate = std::find_if(track.bindings.begin(), track.bindings.end(), [&](const auto& existing) {
                    return existing.parameterPath == binding.parameterPath;
                });
                if(duplicate != track.bindings.end()) {
                    if(!savedBindingId.empty()) bindingRemap[savedBindingId] = duplicate->id;
                    continue;
                }
                binding.id = uniqueLoadedId(savedBindingId, "timeline_binding", sequence.nextBindingNumber, loadedBindingIds);
                if(!savedBindingId.empty()) bindingRemap[savedBindingId] = binding.id;
                bindingFromJson(bindingJson, binding);
                track.bindings.push_back(std::move(binding));
            }
        }

        if(trackJson.contains("clips") && trackJson["clips"].is_array()) {
            for(const auto& clipJson : trackJson["clips"]) {
                if(!clipJson.is_object()) continue;
                ofxOceanodeTimelineClip clip;
                const std::string originalClipId = clipJson.value("id", std::string());
                clip.id = uniqueLoadedId(originalClipId, "timeline_clip", sequence.nextClipNumber, loadedClipIds);
                if(!originalClipId.empty()) loadedClipIdRemap[originalClipId] = clip.id;
                clip.name = ofxOceanodeTimelineSequence::makeUniqueClipName(track, clipJson.value("name", std::string("Clip")));
                clip.startBeat = std::max(0.0, clipJson.value("startBeat", 0.0));
                clip.durationBeats = std::max(1.0 / 24.0, clipJson.value("durationBeats", 4.0));
                clip.contentDurationBeats = std::max(1.0 / 24.0, clipJson.value("contentDurationBeats", clip.durationBeats));
                clip.repeatContent = clipJson.value("repeatContent", true);
                // (A Wave clip loops only when the file says so itself.)
                if(track.isWaveTrack) clip.repeatContent = clipJson.value("waveLoop", false);
                clip.muted = clipJson.value("muted", false);
                clip.chance = ofClamp(clipJson.value("chance", 1.0f), 0.0f, 1.0f);
                clip.chanceLink = clipJson.value("chanceLink", std::string());
                clip.fxChance = ofClamp(clipJson.value("fxChance", 1.0f), 0.0f, 1.0f);
                clip.fxWeights.clear();
                if(clipJson.contains("fxWeights") && clipJson["fxWeights"].is_object())
                    for(auto it = clipJson["fxWeights"].begin(); it != clipJson["fxWeights"].end(); ++it)
                        if(it.value().is_number()) clip.fxWeights[it.key()] = std::max(0.0f, it.value().get<float>());
                clip.contentStretch = std::max(1.0 / 1024.0,
                    clipJson.value("contentStretch", clip.repeatContent
                        ? 1.0 : clip.durationBeats / clip.contentDurationBeats));
                // Older files have no offset: their content starts at its start.
                clip.contentOffsetBeats = track.isWaveTrack && !clip.repeatContent ? 0.0 : clipJson.value("contentOffsetBeats", 0.0);
                clip.contentOffsetBeats = ofxOceanodeTimelineClipTime::contentOffset(clip);
                // What a Trim of the start hid: decoded like a clip file's clip.
                if(!track.isWaveTrack && clipJson.contains("hiddenStart") && clipJson["hiddenStart"].is_object()) {
                    ofxOceanodeTimelineSequence decoded;
                    sequenceContentFromJson(decoded, withoutNulls({{"version", kPresetVersion},
                                                                   {"tracks", ofJson::array({clipJson["hiddenStart"]})}}));
                    if(decoded.tracks.size() == 1 && decoded.tracks.front().clips.size() == 1) {
                        auto hidden = std::make_shared<ofxOceanodeTimelineClip>(std::move(decoded.tracks.front().clips.front()));
                        // (Its exact length: a clip's own is never read shorter than 1/24.)
                        hidden->contentDurationBeats = std::max(0.0, clipJson.value("hiddenStartBeats", hidden->contentDurationBeats));
                        hidden->hiddenStart.reset();
                        if(hidden->contentDurationBeats > 1e-9) clip.hiddenStart = std::move(hidden);
                    }
                }
                clip.macroSnapshot = clipJson.value("macroSnapshot", -1);
                clip.reversed = clipJson.value("reversed", false);
                clip.placedPattern = std::clamp(clipJson.value("placedPattern", -1), -1, ofxOceanodeTimelineSequence::kMaxPatterns - 1);
                if(track.isMorphTrack) {
                    clip.morphSource = clipJson.value("morphSource", std::string());
                    clip.reversed = false; // a source's graph only runs forwards
                    clip.chance = 1.0f;    // its clips always play
                    if(clipJson.contains("morphIn") && clipJson["morphIn"].is_object()) {
                        const auto& transition = clipJson["morphIn"];
                        clip.morphIn.morph = transition.value("morph", false);
                        clip.morphIn.inPlace = transition.value("inPlace", false);
                        clip.morphIn.biPow = ofClamp(transition.value("biPow", 0.0f), -1.0f, 1.0f);
                        clip.morphIn.logBlend = transition.contains("logBlend") && transition["logBlend"].is_number()
                            ? ofClamp(transition["logBlend"].get<float>(), 0.0f, 1.0f) : 1.0f;
                        if(transition.contains("morphPolicies")) clip.morphIn.morphPolicies = transition["morphPolicies"];
                        if(transition.contains("routerOverrides")) clip.morphIn.routerOverrides = transition["routerOverrides"];
                        clip.morphIn.stamp = ofxOceanodeTimelineMorphTransition::nextStamp();
                    }
                }
                clip.isStateCapture = clipJson.value("isStateCapture", false);
                clip.waveFilePath = clipJson.value("waveFilePath", std::string());
                clip.waveGain = ofClamp(clipJson.value("waveGain", 1.0f), 0.0f, 4.0f);
                clip.waveNormalizeGain = ofClamp(clipJson.value("waveNormalizeGain", 1.0f), 0.0f, kWaveNormalizeGainMax);
                clip.wavePlaybackRate = ofClamp(clipJson.value("wavePlaybackRate", 1.0f), kWavePlaybackRateMin, kWavePlaybackRateMax);
                clip.waveSourceStartBeat = std::max(0.0, clipJson.value("waveSourceStartBeat", 0.0));
                clip.waveFileDurationBeats = std::max(0.0, clipJson.value("waveFileDurationBeats", 0.0));
                clip.waveReverse = clipJson.value("waveReverse", false);
                clip.waveTimestretch = clipJson.value("waveTimestretch", false);
                clip.waveFadeInBeats = std::max(0.0, clipJson.value("waveFadeInBeats", 0.0));
                clip.waveFadeOutBeats = std::max(0.0, clipJson.value("waveFadeOutBeats", 0.0));
                for(const auto& side : {std::make_pair("waveFadeInTension", &clip.waveFadeInTension),
                                        std::make_pair("waveFadeOutTension", &clip.waveFadeOutTension)}) {
                    if(!clipJson.contains(side.first) || !clipJson[side.first].is_object()) continue;
                    side.second->inflection = ofClamp(clipJson[side.first].value("inflection", 0.5f), 0.01f, 0.99f);
                    side.second->steepness = ofClamp(clipJson[side.first].value("steepness", 2.0f), 0.1f, 10.0f);
                }
                clip.waveCrossfadeCurve = clipJson.value("waveCrossfadeCurve", std::string("Equal power"));
                if(track.isGlobalTrack && clipJson.contains("globalKeyframes") && clipJson["globalKeyframes"].is_array()) {
                    for(const auto& keyframeJson : clipJson["globalKeyframes"]) {
                        if(!keyframeJson.is_object()) continue;
                        ofxOceanodeTimelineGlobalKeyframe keyframe;
                        keyframe.beat = std::max(0.0, keyframeJson.value("beat", 0.0));
                        auto values = std::make_shared<std::map<std::string, std::string>>();
                        if(keyframeJson.contains("values") && keyframeJson["values"].is_object())
                            for(auto it = keyframeJson["values"].begin(); it != keyframeJson["values"].end(); ++it)
                                if(it.value().is_string()) (*values)[it.key()] = it.value().get<std::string>();
                        keyframe.values = std::move(values);
                        if(keyframeJson.contains("ease") && keyframeJson["ease"].is_object()) {
                            keyframe.ease.inflection = ofClamp(keyframeJson["ease"].value("inflection", 0.5f), 0.01f, 0.99f);
                            keyframe.ease.steepness = ofClamp(keyframeJson["ease"].value("steepness", 1.0f), 0.1f, 10.0f);
                        }
                        keyframe.stamp = ofxOceanodeTimelineGlobalKeyframe::nextStamp();
                        clip.globalKeyframes.push_back(std::move(keyframe));
                    }
                    std::stable_sort(clip.globalKeyframes.begin(), clip.globalKeyframes.end(),
                                     [](const auto& a, const auto& b) { return a.beat < b.beat; });
                    if(!clip.globalKeyframes.empty()) ++ofxOceanodeTimelineGlobalKeyframe::loadCount();
                }
                if(clipJson.contains("lanes") && clipJson["lanes"].is_array()) {
                    for(const auto& laneJson : clipJson["lanes"]) {
                        if(!laneJson.is_object()) continue;
                        ofxOceanodeTimelineLane lane;
                        lane.id = uniqueLoadedId(laneJson.value("id", std::string()),
                                                 "timeline_lane", sequence.nextLaneNumber, loadedLaneIds);
                        lane.name = laneJson.value("name", std::string("Lane"));
                        lane.muted = laneJson.value("muted", false);
                        // (Absent: the lane plays the whole clip.)
                        lane.windowInBeats = std::max(0.0, laneJson.value("windowIn", 0.0));
                        lane.windowOutBeats = laneJson.value("windowOut", -1.0);
                        if(!(lane.windowOutBeats >= 0.0)) lane.windowOutBeats = -1.0;
                        lane.solo = laneJson.value("solo", false);
                        lane.chance = ofClamp(laneJson.value("chance", 1.0f), 0.0f, 1.0f);
                        lane.drivesTrackSolo = laneJson.value("drivesTrackSolo", false);
                        if(laneJson.contains("targetProbability") && laneJson["targetProbability"].is_object()) {
                            for(const auto& [path, probability] : laneJson["targetProbability"].items()) {
                                if(!probability.is_number()) continue;
                                const float chance = ofClamp(probability.get<float>(), 0.0f, 1.0f);
                                if(chance < 1.0f) lane.targetProbability[path] = chance;
                            }
                        }
                        lane.type = laneTypeFromString(laneJson.value("laneType", std::string("Step")));
                        lane.stepCount = std::max(1, laneJson.value("stepCount", 16));
                        lane.beatsPerStep = std::max(1.0 / 24.0, laneJson.value("beatsPerStep", 0.25));
                        lane.valueMin = laneJson.value("valueMin", 0.0f);
                        lane.valueMax = laneJson.value("valueMax", 1.0f);
                        lane.probabilityEnabled = laneJson.value("probabilityEnabled", true);
                        lane.probabilitySeed = laneJson.value("probabilitySeed", 0);
                        lane.behavior = laneJson.value("behavior", std::string("Probability"));
                        if(lane.behavior != "Probability" && lane.behavior != "Always" && lane.behavior != "Mute")
                            lane.behavior = "Probability";
                        lane.pianoLowPitch = ofClamp(laneJson.value("pianoLowPitch", 36), 0, 127);
                        lane.pianoHighPitch = ofClamp(laneJson.value("pianoHighPitch", 84), lane.pianoLowPitch, 127);
                        lane.pianoSnapToGrid = laneJson.value("pianoSnapToGrid", true);
                        // On unless turned off. Files from when it was off by default
                        // kept that default under "pianoLiveEditSound": not read.
                        lane.pianoLiveEditSound = laneJson.value("pianoEditSound", true);
                        lane.pianoPitchBindingId = mapBinding(laneJson.value("pianoPitchBindingId", std::string()));
                        lane.pianoGateBindingId = mapBinding(laneJson.value("pianoGateBindingId", std::string()));
                        lane.pianoVelocityBindingId = mapBinding(laneJson.value("pianoVelocityBindingId", std::string()));
                        lane.drumDurationBindingId = mapBinding(laneJson.value("drumDurationBindingId", std::string()));
                        lane.drumFilterBindingId = mapBinding(laneJson.value("drumFilterBindingId", std::string()));
                        lane.drumStutterBindingId = mapBinding(laneJson.value("drumStutterBindingId", std::string()));
                        lane.pianoDefaultVelocity = ofClamp(laneJson.value("pianoDefaultVelocity", 0.8f), 0.0f, 1.0f);
                        lane.pianoMonophonic = laneJson.value("pianoMonophonic", false);
                        lane.pianoToolState = laneJson.contains("pianoToolState") && laneJson["pianoToolState"].is_object()
                            ? laneJson["pianoToolState"] : ofJson();
                        if(laneJson.contains("mutation") && laneJson["mutation"].is_object())
                            lane.mutation = mutationRulesFromJson(laneJson["mutation"]);
                        lane.mutationMonophonic = laneJson.value("mutationMonophonic", false);
                        lane.mutationAvoidRepeats = laneJson.value("mutationAvoidRepeats", false);
                        {
                            const auto it = laneJson.find("mutationStrength");
                            lane.mutationStrength = it != laneJson.end() && it->is_number() ? ofClamp(it->get<float>(), 0.0f, 1.0f) : 1.0f;
                        }
                        // Drift was a checkbox before it was an amount.
                        if(laneJson.contains("mutationDrift")) {
                            const auto& drift = laneJson["mutationDrift"];
                            lane.mutationDrift = drift.is_boolean() ? (drift.get<bool>() ? 1.0f : 0.0f)
                                : drift.is_number() ? ofClamp(drift.get<float>(), 0.0f, 1.0f) : 0.0f;
                        }
                        if(laneJson.contains("pianoScale") && laneJson["pianoScale"].is_object()) {
                            const auto& scale = laneJson["pianoScale"];
                            lane.pianoScaleEnabled = scale.value("enabled", false);
                            lane.pianoScaleMask = scale.value("mask", 0xAB5) & 0xFFF;
                            lane.pianoScaleSnap = scale.value("snap", false);
                        }
                        lane.pianoFollowAs = std::clamp(laneJson.value("pianoFollowAs", 0), 0, 3);
                        if(laneJson.contains("pianoFollowStack") && laneJson["pianoFollowStack"].is_array() && laneJson["pianoFollowStack"].size() == 2 &&
                           laneJson["pianoFollowStack"][0].is_number_integer() && laneJson["pianoFollowStack"][1].is_number_integer()) {
                            lane.pianoFollowStackSize = std::clamp(laneJson["pianoFollowStack"][0].get<int>(), 2, 7);
                            lane.pianoFollowStackStep = std::clamp(laneJson["pianoFollowStack"][1].get<int>(), 1, 6);
                        }
                        if(laneJson.contains("pianoHarmony") && laneJson["pianoHarmony"].is_number_integer()) {
                            lane.pianoHarmony = std::clamp(laneJson["pianoHarmony"].get<int>(), 0, 3);
                        }
                        // Older presets have none: no deviation.
                        if(laneJson.contains("randomDeviation") && laneJson["randomDeviation"].is_object()) {
                            const auto& random = laneJson["randomDeviation"];
                            lane.randomOctave = ofClamp(random.value("octave", 0.0f), 0.0f, 1.0f);
                            lane.randomOctaveRange = std::clamp(random.value("octaveRange", 1), 1, 4);
                            lane.randomOctaveDirection = std::clamp(random.value("octaveDirection", 0), 0, 2);
                            lane.randomInRange = random.value("inRange", false);
                            lane.randomRangeLow = std::clamp(random.value("rangeLow", 40), 0, 127);
                            lane.randomRangeHigh = std::clamp(random.value("rangeHigh", 84), 0, 127);
                            lane.randomPitch = ofClamp(random.value("pitch", 0.0f), 0.0f, 1.0f);
                            lane.randomPitchRange = std::clamp(random.value("pitchRange", 2), 1, 24);
                            lane.randomPitchDirection = std::clamp(random.value("pitchDirection", 0), 0, 2);
                            lane.randomOffset = ofClamp(random.value("offset", 0.0f), 0.0f, 1.0f);
                            lane.randomOffsetRange = std::clamp(random.value("offsetRange", 25), 1, 400);
                            lane.randomOffsetDirection = std::clamp(random.value("offsetDirection", 0), 0, 2);
                            lane.randomLength = ofClamp(random.value("length", 0.0f), 0.0f, 1.0f);
                            lane.randomLengthRange = std::clamp(random.value("lengthRange", 25), 1, 400);
                            lane.randomLengthDirection = std::clamp(random.value("lengthDirection", 0), 0, 2);
                            lane.randomVelocity = ofClamp(random.value("velocity", 0.0f), 0.0f, 1.0f);
                            lane.randomVelocityRange = std::clamp(random.value("velocityRange", 20), 1, 100);
                            lane.randomVelocityDirection = std::clamp(random.value("velocityDirection", 0), 0, 2);
                        }
                        if(laneJson.contains("mutationGroups") && laneJson["mutationGroups"].is_array()) {
                            for(const auto& groupJson : laneJson["mutationGroups"]) {
                                if(!groupJson.is_object() || lane.mutationGroups.size() + 1 >= kMaxMutationGroups) continue;
                                lane.mutationGroups.push_back({mutationRulesFromJson(groupJson),
                                                               groupJson.value("overrides", 0) & 0x7FFF});
                            }
                        }

                        lane.curveClamp = laneJson.value("curveClamp", true);
                        lane.isWaveVolume = laneJson.value("isWaveVolume", false);
                        lane.curveInterpolation = laneJson.value("curveInterpolation", std::string("Linear"));
                        lane.curveScale = laneJson.value("curveScale", std::string());
                        if(lane.curveInterpolation != "Step" && lane.curveInterpolation != "Linear" &&
                           lane.curveInterpolation != "Log / Exp" && lane.curveInterpolation != "Sigmoid") {
                            lane.curveInterpolation = "Linear";
                        }
                        if(laneJson.contains("bindingIds") && laneJson["bindingIds"].is_array()) {
                            for(const auto& bindingId : laneJson["bindingIds"]) {
                                if(!bindingId.is_string()) continue;
                                const std::string id = mapBinding(bindingId.get<std::string>());
                                const bool belongsToTrack = std::any_of(track.bindings.begin(), track.bindings.end(),
                                    [&](const auto& binding) { return binding.id == id; });
                                if(belongsToTrack && std::find(lane.bindingIds.begin(), lane.bindingIds.end(), id) == lane.bindingIds.end())
                                    lane.bindingIds.push_back(id);
                            }
                        }
                        // Targets of the track taken off this lane's list (never one it drives).
                        if(laneJson.contains("hiddenTargets") && laneJson["hiddenTargets"].is_array()) {
                            for(const auto& bindingId : laneJson["hiddenTargets"]) {
                                if(!bindingId.is_string()) continue;
                                const std::string id = mapBinding(bindingId.get<std::string>());
                                const bool belongsToTrack = std::any_of(track.bindings.begin(), track.bindings.end(),
                                    [&](const auto& binding) { return binding.id == id; });
                                auto listed = [&](const std::vector<std::string>& ids) { return std::find(ids.begin(), ids.end(), id) != ids.end(); };
                                if(belongsToTrack && !listed(lane.bindingIds) && !listed(lane.hiddenBindingIds))
                                    lane.hiddenBindingIds.push_back(id);
                            }
                        }
                        auto validateRole = [&](std::string& roleId) {
                            const bool belongsToTrack = std::any_of(track.bindings.begin(), track.bindings.end(),
                                [&](const auto& binding) { return binding.id == roleId; });
                            if(!belongsToTrack) roleId.clear();
                            else if(std::find(lane.bindingIds.begin(), lane.bindingIds.end(), roleId) == lane.bindingIds.end())
                                lane.bindingIds.push_back(roleId);
                        };
                        validateRole(lane.pianoPitchBindingId);
                        validateRole(lane.pianoGateBindingId);
                        validateRole(lane.pianoVelocityBindingId);
                        if(laneJson.contains("expressionIds") && laneJson["expressionIds"].is_array())
                            for(const auto& key:laneJson["expressionIds"]) if(key.is_string()) {
                                auto id=mapBinding(key.get<std::string>());
                                validateRole(id);
                                if(!id.empty() && id!=lane.pianoPitchBindingId && id!=lane.pianoGateBindingId &&
                                   id!=lane.pianoVelocityBindingId && std::find(lane.expressionIds.begin(),lane.expressionIds.end(),id)==lane.expressionIds.end())
                                    lane.expressionIds.push_back(id);
                            }
                        validateRole(lane.drumDurationBindingId);
                        if(lane.drumDurationBindingId == lane.pianoPitchBindingId || lane.drumDurationBindingId == lane.pianoGateBindingId ||
                           lane.drumDurationBindingId == lane.pianoVelocityBindingId)
                            lane.drumDurationBindingId.clear();
                        validateRole(lane.drumFilterBindingId);
                        if(lane.drumFilterBindingId == lane.pianoPitchBindingId || lane.drumFilterBindingId == lane.pianoGateBindingId ||
                           lane.drumFilterBindingId == lane.pianoVelocityBindingId || lane.drumFilterBindingId == lane.drumDurationBindingId)
                            lane.drumFilterBindingId.clear();
                        validateRole(lane.drumStutterBindingId);
                        if(lane.drumStutterBindingId == lane.pianoPitchBindingId || lane.drumStutterBindingId == lane.pianoGateBindingId ||
                           lane.drumStutterBindingId == lane.pianoVelocityBindingId || lane.drumStutterBindingId == lane.drumDurationBindingId ||
                           lane.drumStutterBindingId == lane.drumFilterBindingId)
                            lane.drumStutterBindingId.clear();
                        if(lane.pianoGateBindingId == lane.pianoPitchBindingId)
                            lane.pianoGateBindingId.clear();
                        if(lane.pianoVelocityBindingId == lane.pianoPitchBindingId ||
                           lane.pianoVelocityBindingId == lane.pianoGateBindingId)
                            lane.pianoVelocityBindingId.clear();
                        if(laneJson.contains("step") && laneJson["step"].is_object()) lane.step.fromJson(laneJson["step"]);
                        if(laneJson.contains("curvePoints") && laneJson["curvePoints"].is_array()) {
                            for(const auto& pointJson : laneJson["curvePoints"]) {
                                if(!pointJson.is_object()) continue;
                                lane.curvePoints.push_back({
                                    pointJson.value("beat", 0.0),
                                    pointJson.value("value", 0.0f)
                                });
                            }
                        }
                        std::stable_sort(lane.curvePoints.begin(), lane.curvePoints.end(), [](const auto& a, const auto& b) {
                            return a.beat < b.beat;
                        });
                        if(laneJson.contains("curveTensions") && laneJson["curveTensions"].is_array()) {
                            for(const auto& tensionJson : laneJson["curveTensions"]) {
                                if(!tensionJson.is_object()) continue;
                                lane.curveTensions.push_back({
                                    ofClamp(tensionJson.value("inflection", 0.5f), 0.01f, 0.99f),
                                    ofClamp(tensionJson.value("steepness", 1.0f), 0.1f, 10.0f)
                                });
                            }
                        }
                        lane.curveTensions.resize(lane.curvePoints.empty() ? 0 : lane.curvePoints.size() - 1);
                        if(ofxOceanodeTimelineIsHeldValueLane(lane.type)) lane.curveInterpolation = "Step";
                        if(laneJson.contains("multiCurves") && laneJson["multiCurves"].is_array()) {
                            for(const auto& curveJson : laneJson["multiCurves"]) {
                                if(static_cast<int>(lane.multiCurves.size()) >= kOfxOceanodeTimelineMaxMultiCurves) break;
                                ofxOceanodeTimelineLane curve;
                                if(curveJson.is_object()) curve.name = curveJson.value("name", std::string());
                                if(curveJson.is_object() && curveJson.contains("points") && curveJson["points"].is_array())
                                    for(const auto& pointJson : curveJson["points"])
                                        if(pointJson.is_object())
                                            curve.curvePoints.push_back({pointJson.value("beat", 0.0), pointJson.value("value", 0.0f)});
                                std::stable_sort(curve.curvePoints.begin(), curve.curvePoints.end(),
                                                 [](const auto& a, const auto& b) { return a.beat < b.beat; });
                                if(curveJson.is_object() && curveJson.contains("tensions") && curveJson["tensions"].is_array())
                                    for(const auto& tensionJson : curveJson["tensions"])
                                        if(tensionJson.is_object())
                                            curve.curveTensions.push_back({
                                                ofClamp(tensionJson.value("inflection", 0.5f), 0.01f, 0.99f),
                                                ofClamp(tensionJson.value("steepness", 1.0f), 0.1f, 10.0f)});
                                lane.multiCurves.push_back(std::move(curve));
                            }
                        }
                        lane.multiCurveStacked = laneJson.value("multiCurveStacked", false);
                        lane.pianoGateDelayMs = ofClamp(laneJson.value("pianoGateDelayMs", 0.0f), 0.0f, 500.0f);
                        // (Absent: no level shape.)
                        if(laneJson.contains("pianoShape") && laneJson["pianoShape"].is_object()) {
                            const auto& shape = laneJson["pianoShape"];
                            lane.pianoShapeKind = shape.value("kind", std::string("Swell")) == "Oscillator" ? 2 : 1;
                            lane.pianoShapeChance = ofClamp(shape.value("chance", 1.0f), 0.0f, 1.0f);
                            lane.pianoShapeLow = ofClamp(shape.value("low", 0.0f), 0.0f, 1.0f);
                            lane.pianoShapeAttackMin = ofClamp(shape.value("attackMin", 0.1f), 0.0f, 1.0f);
                            lane.pianoShapeAttackMax = ofClamp(shape.value("attackMax", lane.pianoShapeAttackMin), 0.0f, 1.0f);
                            lane.pianoShapeEnd = ofClamp(shape.value("end", 0.0f), 0.0f, 1.0f);
                            lane.pianoShapeFall = ofClamp(shape.value("fall", 1.0f), 0.05f, 8.0f);
                            lane.pianoShapeRoundness = ofClamp(shape.value("roundness", 0.5f), 0.0f, 1.0f);
                            lane.pianoShapeSkew = ofClamp(shape.value("skew", 0.0f), -1.0f, 1.0f);
                            lane.pianoShapePulseWidth = ofClamp(shape.value("pulseWidth", 0.5f), 0.0f, 1.0f);
                            lane.pianoShapePow = ofClamp(shape.value("pow", 0.0f), -1.0f, 1.0f);
                            lane.pianoShapeBiPow = ofClamp(shape.value("biPow", 0.0f), -1.0f, 1.0f);
                        }
                        // (Absent: no Relation.)
                        if(laneJson.contains("relation") && laneJson["relation"].is_object()) {
                            const auto& relation = laneJson["relation"];
                            lane.relationTrackId = relation.value("track", std::string());
                            lane.relationMode = relation.value("mode", std::string("Avoid")) == "Follow" ? 1 : 0;
                            lane.relationAmount = ofClamp(relation.value("amount", 1.0f), 0.0f, 1.0f);
                            lane.relationLow = ofClamp(relation.value("low", 0.0f), 0.0f, 1.0f);
                            lane.relationHigh = ofClamp(relation.value("high", 1.0f), 0.0f, 1.0f);
                        }
                        // (Absent: no chance curve, every note at its own probability.)
                        if(laneJson.contains("pianoChanceCurve") && laneJson["pianoChanceCurve"].is_object()) {
                            const auto& curveJson = laneJson["pianoChanceCurve"];
                            ofxOceanodeTimelineLane curve;
                            curve.curveInterpolation = curveJson.value("interpolation", std::string("Linear"));
                            if(curveJson.contains("points") && curveJson["points"].is_array())
                                for(const auto& pointJson : curveJson["points"])
                                    if(pointJson.is_object())
                                        curve.curvePoints.push_back({pointJson.value("beat", 0.0),
                                                                     ofClamp(pointJson.value("value", 1.0f), 0.0f, 1.0f)});
                            std::stable_sort(curve.curvePoints.begin(), curve.curvePoints.end(),
                                             [](const auto& a, const auto& b) { return a.beat < b.beat; });
                            if(curveJson.contains("tensions") && curveJson["tensions"].is_array())
                                for(const auto& tensionJson : curveJson["tensions"])
                                    if(tensionJson.is_object())
                                        curve.curveTensions.push_back({
                                            ofClamp(tensionJson.value("inflection", 0.5f), 0.01f, 0.99f),
                                            ofClamp(tensionJson.value("steepness", 1.0f), 0.1f, 10.0f)});
                            if(!curve.curvePoints.empty()) {
                                lane.pianoChanceCurve.assign(1, std::move(curve));
                                ofxOceanodeTimelineEnsurePianoChanceCurve(lane, clip.contentDurationBeats);
                            }
                        }
                        if(laneJson.contains("pianoToolCurves") && laneJson["pianoToolCurves"].is_array())
                            for(const auto& curveJson : laneJson["pianoToolCurves"]) {
                                if(!curveJson.is_object() || curveJson.value("key", std::string()).empty()) continue;
                                const float low = curveJson.value("min", 0.0f), high = std::max(low, curveJson.value("max", 1.0f));
                                ofxOceanodeTimelineLane curve;
                                curve.id = lane.id + "/tool/" + curveJson.value("key", std::string());
                                curve.curveInterpolation = curveJson.value("interpolation", std::string("Linear"));
                                if(curveJson.contains("points") && curveJson["points"].is_array())
                                    for(const auto& pointJson : curveJson["points"])
                                        if(pointJson.is_object())
                                            curve.curvePoints.push_back({pointJson.value("beat", 0.0),
                                                                         ofClamp(pointJson.value("value", low), low, high)});
                                std::stable_sort(curve.curvePoints.begin(), curve.curvePoints.end(),
                                                 [](const auto& a, const auto& b) { return a.beat < b.beat; });
                                if(curveJson.contains("tensions") && curveJson["tensions"].is_array())
                                    for(const auto& tensionJson : curveJson["tensions"])
                                        if(tensionJson.is_object())
                                            curve.curveTensions.push_back({
                                                ofClamp(tensionJson.value("inflection", 0.5f), 0.01f, 0.99f),
                                                ofClamp(tensionJson.value("steepness", 1.0f), 0.1f, 10.0f)});
                                if(curve.curvePoints.empty()) continue;
                                lane.pianoToolCurves.push_back(std::move(curve));
                                ofxOceanodeTimelineEnsurePianoToolCurve(lane, curveJson.value("key", std::string()),
                                                                        curveJson.value("name", std::string()), low, high,
                                                                        low, clip.contentDurationBeats);
                            }
                        if(laneJson.contains("pianoSourceNotes") && laneJson["pianoSourceNotes"].is_array())
                            for(const auto& noteJson : laneJson["pianoSourceNotes"]) {
                                if(!noteJson.is_object()) continue;
                                ofxOceanodeTimelinePianoNote note;
                                note.startBeat = std::max(0.0, noteJson.value("startBeat", 0.0));
                                note.durationBeats = std::max(1.0 / 256.0, noteJson.value("durationBeats", 0.25));
                                note.pitch = static_cast<int>(ofClamp(noteJson.value("pitch", 60), 0, 127));
                                note.velocity = ofClamp(noteJson.value("velocity", 1.0f), 0.0f, 1.0f);
                                lane.pianoSourceNotes.push_back(note);
                            }
                        if(lane.type == ofxOceanodeTimelineLaneType::MultiCurve)
                            ofxOceanodeTimelineSetMultiCurveCount(lane, static_cast<int>(lane.multiCurves.size()),
                                                                  clip.contentDurationBeats);
                        if(laneJson.contains("colors") && laneJson["colors"].is_array())
                            for(const auto& colorJson : laneJson["colors"]) {
                                ofFloatColor color(1.0f, 1.0f, 1.0f, 1.0f);
                                if(colorJson.is_array() && colorJson.size() >= 3) {
                                    auto channel = [&](size_t i, float fallback) {
                                        return i < colorJson.size() && colorJson[i].is_number() ? colorJson[i].get<float>() : fallback;
                                    };
                                    color = ofFloatColor(channel(0, 1.0f), channel(1, 1.0f), channel(2, 1.0f), channel(3, 1.0f));
                                }
                                lane.colors.push_back(color);
                            }
                        if(laneJson.contains("pianoNotes") && laneJson["pianoNotes"].is_array()) {
                            for(const auto& noteJson : laneJson["pianoNotes"]) {
                                if(!noteJson.is_object()) continue;
                                lane.pianoNotes.push_back({
                                    std::max(0.0, noteJson.value("startBeat", 0.0)),
                                    std::max(1.0 / 24.0, noteJson.value("durationBeats", 0.25)),
                                    static_cast<int>(ofClamp(noteJson.value("pitch", 60), 0, 127)),
                                    ofClamp(noteJson.value("velocity", 1.0f), 0.0f, 1.0f),
                                    ofClamp(noteJson.value("probability", 1.0f), 0.0f, 1.0f),
                                    ofClamp(noteJson.value("mutation", 0.0f), 0.0f, 1.0f),
                                    std::clamp(noteJson.value("mutationGroup", 0), 0, kMaxMutationGroups - 1)
                                });
                                lane.pianoNotes.back().slide = noteJson.value("slide", false);
                                // Places saved before followPlaces 2 counted chord tones
                                // as sorted pitch classes (a 9th under the third) and a
                                // Bass lane in plain semitones: those are placed again
                                // after load from the pitch they were saved at, which is
                                // what they sounded, so nothing changes. (A scale's
                                // places counted the same then.)
                                const bool placesCurrent = lane.pianoFollowAs == 1 || laneJson.value("followPlaces", 0) >= 2;
                                if(placesCurrent && noteJson.contains("harmony") && noteJson["harmony"].is_array() && noteJson["harmony"].size() >= 4) {
                                    auto& note = lane.pianoNotes.back();
                                    const auto& h = noteJson["harmony"];
                                    note.harmonyRelative = true;
                                    note.harmonyDegree = h[0].get<int>(); note.harmonyOctave = h[1].get<int>();
                                    note.harmonyOffset = h[2].get<int>(); note.harmonyPitch = h[3].get<int>();
                                    // (Its anchor, saved since 2026-12-25 (older builds read the first four);
                                    // a file without it anchors where it sounded.)
                                    note.harmonyAnchor = h.size() >= 5 && h[4].is_number_integer() ? h[4].get<int>() : note.harmonyPitch;
                                }
                                if(noteJson.contains("expression") && noteJson["expression"].is_object()) {
                                    const auto& fields=noteJson["expression"];
                                    for(auto it=fields.begin();it!=fields.end();++it) if(it.value().is_number()) {
                                        auto id=mapBinding(it.key());
                                        if(std::find(lane.expressionIds.begin(),lane.expressionIds.end(),id)!=lane.expressionIds.end())
                                            lane.pianoNotes.back().expression[id]=std::clamp(it.value().get<float>(),0.f,1.f);
                                    }
                                }
                            }
                            // A note of a group that didn't load follows A.
                            for(auto& note : lane.pianoNotes)
                                if(note.mutationGroup > static_cast<int>(lane.mutationGroups.size())) note.mutationGroup = 0;
                        }
                        lane.multiRowCount = ofClamp(laneJson.value("multiRowCount", 4), 1, 16);
                        if(laneJson.contains("multiValueRows") && laneJson["multiValueRows"].is_array()) {
                            for(const auto& rowJson : laneJson["multiValueRows"]) {
                                std::vector<ofxOceanodeTimelineValueRegion> row;
                                if(rowJson.is_array()) {
                                    for(const auto& regionJson : rowJson) {
                                        if(!regionJson.is_object()) continue;
                                        row.push_back({
                                            std::max(0.0, regionJson.value("startBeat", 0.0)),
                                            std::max(1.0 / 24.0, regionJson.value("durationBeats", 1.0)),
                                            regionJson.value("value", 0.0f)
                                        });
                                    }
                                }
                                lane.multiValueRows.push_back(std::move(row));
                            }
                        }
                        if(laneJson.contains("multiGateRows") && laneJson["multiGateRows"].is_array()) {
                            for(const auto& rowJson : laneJson["multiGateRows"]) {
                                std::vector<ofxOceanodeTimelineGateRegion> row;
                                if(rowJson.is_array()) {
                                    for(const auto& regionJson : rowJson) {
                                        if(!regionJson.is_object()) continue;
                                        row.push_back({
                                            std::max(0.0, regionJson.value("startBeat", 0.0)),
                                            std::max(1.0 / 24.0, regionJson.value("durationBeats", 1.0)),
                                            ofClamp(regionJson.value("velocity", 1.0f), 0.0f, 1.0f)
                                        });
                                    }
                                }
                                lane.multiGateRows.push_back(std::move(row));
                            }
                        }
                        if(laneJson.contains("drumGrid") && laneJson["drumGrid"].is_object())
                            drumGridFromJson(laneJson["drumGrid"], lane);
                        if(ofxOceanodeTimelineIsLfoLane(lane.type)) {
                            if(laneJson.contains("lfoControls")) lfoControlsFromJson(laneJson["lfoControls"], lane);
                            // Any control missing (or added since) starts at its default.
                            ofxOceanodeTimelineLfo::ensureControls(lane, clip.contentDurationBeats);
                        }
                        lane.multiValueInteger = laneJson.value("multiValueInteger", false);
                        if(laneJson.contains("multiSliderValues") && laneJson["multiSliderValues"].is_array()) {
                            // Real values in the lane's own valueMin/valueMax
                            // units, not normalized 0..1 -- unlike curve
                            // points, so no 0..1 clamp here (an earlier
                            // version of this loader incorrectly clamped to
                            // 0..1, corrupting any lane whose range didn't
                            // happen to already be 0..1).
                            for(const auto& v : laneJson["multiSliderValues"])
                                lane.multiSliderValues.push_back(v.get<float>());
                        }
                        lane.valueQuantizeSteps = std::max(0, laneJson.value("valueQuantizeSteps", 0));
                        // Before the toggle existed, a step count of 2+ meant snapping was on.
                        lane.valueSnap = laneJson.value("valueSnap", lane.valueQuantizeSteps >= 2);
                        lane.waveFilePath = laneJson.value("waveFilePath", std::string());
                        lane.waveGain = ofClamp(laneJson.value("waveGain", 1.0f), 0.0f, 4.0f);
                        if(lane.isWaveVolume) {
                            // Migrate the first legacy per-clip volume lane
                            // into the new track-wide automation domain.
                            track.isWaveTrack = true;
                            if(track.waveVolumePoints.empty()) {
                                track.waveVolumeAutomationEnabled = true;
                                for(const auto& point : lane.curvePoints) {
                                    const float value = ofClamp(lane.valueMin +
                                        point.value * (lane.valueMax - lane.valueMin), 0.0f, 4.0f);
                                    track.waveVolumePoints.push_back({
                                        ofxOceanodeTimelineClipTime::sourceToTimelineBeat(clip, point.beat, 0),
                                        value
                                    });
                                }
                            }
                            continue;
                        }
                        if(lane.type == ofxOceanodeTimelineLaneType::Wave) {
                            // Migrate the old representation in which each
                            // audio clip contained a Wave lane.
                            track.isWaveTrack = true;
                            if(clip.waveFilePath.empty()) clip.waveFilePath = lane.waveFilePath;
                            clip.waveGain = lane.waveGain;
                            continue;
                        }
                        ofxOceanodeTimelineSyncMultiCurves(lane); // once its settings are read
                        clip.lanes.push_back(std::move(lane));
                    }
                }
                // Another pattern's clip: set aside once everything is read.
                if(clipJson.contains("pattern") && clipJson["pattern"].is_number_integer())
                    loadedClipPattern[clip.id] = std::clamp(clipJson["pattern"].get<int>(), 0,
                                                            ofxOceanodeTimelineSequence::kMaxPatterns - 1);
                track.clips.push_back(std::move(clip));
            }
        }

        if(track.waveVolumePoints.size() > 1) {
            std::sort(track.waveVolumePoints.begin(), track.waveVolumePoints.end(),
                      [](const auto& a, const auto& b) { return a.beat < b.beat; });
            track.waveVolumeTensions.resize(track.waveVolumePoints.size() - 1);
        }
        // Wave clips are independent audio slices. Older presets could
        // inherit the generic timeline's repeat flag after an edge drag,
        // which cropped a slice when its visible duration was shorter than
        // its source content: only a clip saved as looping ("waveLoop")
        // repeats. The others keep their visible duration and map the
        // complete source over it.
        // The stored contentStretch is also recomputed for clips that were
        // already non-repeating: a stale value (e.g. 1.0 saved next to a
        // shorter duration) made the audio rate disagree with the position.
        if(track.isWaveTrack) {
            for(auto& clip : track.clips) normalizeWaveClipMapping(clip);
        }
        // A shared capture has one destination; after "Separate parameter
        // clips" there is intentionally one destination per parameter.
        // Wave/LFO clips can never participate in either form.
        for(auto& clip : track.clips) {
            if(track.isWaveTrack) clip.isStateCapture = false;
        }
        if(track.isWaveTrack && track.waveVolumePoints.empty()) {
            track.waveVolumePoints = {{0.0, track.waveVolume}, {4.0, track.waveVolume}};
            track.waveVolumeTensions.assign(1, ofxOceanodeTimelineCurveTension{});
        }

        if(trackJson.contains("noteGroups") && trackJson["noteGroups"].is_array()) {
            for(const auto& groupJson : trackJson["noteGroups"]) {
                if(!groupJson.is_object()) continue;
                ofxOceanodeTimelineNoteGroup group;
                group.id = groupJson.value("id", std::string());
                if(group.id.empty() || std::any_of(track.noteGroups.begin(), track.noteGroups.end(),
                                                   [&](const auto& g) { return g.id == group.id; })) continue;
                group.name = groupJson.value("name", std::string("Notes"));
                group.pitchBindingId = mapBinding(groupJson.value("pitch", std::string()));
                group.gateBindingId = mapBinding(groupJson.value("gate", std::string()));
                group.velocityBindingId = mapBinding(groupJson.value("velocity", std::string()));
                {
                    const std::string savedDuration = groupJson.value("duration", std::string());
                    group.durationBindingId = mapBinding(savedDuration);
                    group.durationDecided = groupJson.value("durationDecided", !savedDuration.empty());
                    const std::string savedFilter = groupJson.value("filter", std::string());
                    group.filterBindingId = mapBinding(savedFilter);
                    group.filterDecided = groupJson.value("filterDecided", !savedFilter.empty());
                    const std::string savedStutter = groupJson.value("stutter", std::string());
                    group.stutterBindingId = mapBinding(savedStutter);
                    group.stutterDecided = groupJson.value("stutterDecided", !savedStutter.empty());
                }
                group.expanded = groupJson.value("expanded", false);
                group.rowHeight = ofClamp(groupJson.value("rowHeight", 48.0f), 20.0f, 300.0f);
                group.voices = ofClamp(groupJson.value("voices", 0), 0, 128);
                // A binding belongs to one group only.
                for(auto* role : {&group.pitchBindingId, &group.gateBindingId, &group.velocityBindingId, &group.durationBindingId,
                                  &group.filterBindingId, &group.stutterBindingId})
                    if(findNoteGroupForBinding(track, *role) != nullptr) role->clear();
                track.noteGroups.push_back(group);
            }
            normalizeNoteGroups(track);
        }

        // A Mute Track: its rule. Its bindings are its played copy's only
        // (ofxOceanodeTimelineMuteTracks.inl): any in the file are dropped.
        // An FX Track: its rule, return and effects. Its bindings are its
        // played copy's only (ofxOceanodeTimelineFxTracks.inl): any in the file are dropped.
        track.isFxTrack = !track.isWaveTrack && !track.isGlobalTrack && !track.isFolder && track.macroCanvas.empty() &&
                          !track.isMorphTrack && !track.isMarkerTrack && !track.isChannelTrack() && !track.isMixerTrack() &&
                          trackJson.value("isFxTrack", false);
        if(track.isFxTrack) {
            track.solo = false;   // (it has no solo, as a Mute Track)
            track.fxAll = trackJson.value("fxAll", true);
            track.fxGlideMs = ofClamp(trackJson.value("fxGlideMs", 10.0f), 0.0f, 100.0f);
            track.fxSeed = std::max(0, trackJson.value("fxSeed", 0));
            track.fxSlot = trackJson.value("fxSlot", -1);
            track.fxCanvas = trackJson.value("fxCanvas", std::string());
            track.fxReturn = trackJson.value("fxReturn", std::string());
            track.fxTracks.clear();
            if(trackJson.contains("fxTracks") && trackJson["fxTracks"].is_array())
                for(const auto& id : trackJson["fxTracks"])
                    if(id.is_string() && std::find(track.fxTracks.begin(), track.fxTracks.end(), id.get<std::string>()) == track.fxTracks.end())
                        track.fxTracks.push_back(id.get<std::string>());
            track.fxEffects.clear();
            if(trackJson.contains("fxEffects") && trackJson["fxEffects"].is_array())
                for(const auto& effectJson : trackJson["fxEffects"]) {
                    if(!effectJson.is_object()) continue;
                    ofxOceanodeTimelineFxEffect effect;
                    effect.id = effectJson.value("id", std::string());
                    if(effect.id.empty()) continue;
                    effect.name = effectJson.value("name", effect.id);
                    effect.model = effectJson.value("model", std::string());
                    effect.node = effectJson.value("node", std::string());
                    if(effectJson.contains("color") && effectJson["color"].is_array() && effectJson["color"].size() == 3)
                        effect.color = ofColor(effectJson["color"][0].get<int>(), effectJson["color"][1].get<int>(), effectJson["color"][2].get<int>());
                    if(effectJson.contains("values") && effectJson["values"].is_array())
                        for(const auto& valueJson : effectJson["values"]) {
                            if(!valueJson.is_object()) continue;
                            ofxOceanodeTimelineFxValue value;
                            value.node = valueJson.value("node", effect.node);
                            value.parameter = valueJson.value("parameter", std::string());
                            if(value.parameter.empty()) continue;
                            value.block = valueJson.value("block", 1.0f);
                            value.end = valueJson.value("end", value.block);
                            value.ramp = valueJson.value("ramp", false);
                            value.rest = valueJson.value("rest", 0.0f);
                            if(valueJson.contains("choices") && valueJson["choices"].is_array())
                                for(const auto& choice : valueJson["choices"]) if(choice.is_number()) value.choices.push_back(choice.get<float>());
                            effect.values.push_back(std::move(value));
                        }
                    if(std::none_of(track.fxEffects.begin(), track.fxEffects.end(), [&](const auto& e) { return e.id == effect.id; }))
                        track.fxEffects.push_back(std::move(effect));
                }
            track.bindings.clear();
            track.noteGroups.clear();
            for(auto& clip : track.clips)
                for(auto& lane : clip.lanes) { lane.bindingIds.clear(); lane.hiddenBindingIds.clear(); }
        }

        track.isMuteTrack = !track.isWaveTrack && !track.isGlobalTrack && !track.isFolder && track.macroCanvas.empty() &&
                            !track.isMorphTrack && !track.isMarkerTrack && !track.isChannelTrack() && !track.isMixerTrack() &&
                            trackJson.value("isMuteTrack", false);
        if(track.isMuteTrack) {
            track.solo = false;   // (it has no solo: see setTrackSolo)
            track.muteAll = trackJson.value("muteAll", true);
            track.muteGlideMs = ofClamp(trackJson.value("muteGlideMs", 10.0f), 0.0f, 100.0f);
            track.muteTracks.clear();
            if(trackJson.contains("muteTracks") && trackJson["muteTracks"].is_array())
                for(const auto& id : trackJson["muteTracks"])
                    if(id.is_string() && std::find(track.muteTracks.begin(), track.muteTracks.end(), id.get<std::string>()) == track.muteTracks.end())
                        track.muteTracks.push_back(id.get<std::string>());
            track.bindings.clear();
            track.noteGroups.clear();
            for(auto& clip : track.clips)
                for(auto& lane : clip.lanes) { lane.bindingIds.clear(); lane.hiddenBindingIds.clear(); }
        }

        sequence.tracks.push_back(std::move(track));
        } catch(const std::exception& e) {
            ofLogError("ofxOceanodeTimeline") << "Skipped a timeline track that could not be read: " << e.what();
        }
    }
    // Folders refer to tracks by their saved ids: follow any renaming, then
    // put each folder's contents after it (a missing folder: top level).
    for(auto& track : sequence.tracks) {
        const auto renamed = loadedTrackIdRemap.find(track.parentId);
        if(renamed != loadedTrackIdRemap.end()) track.parentId = renamed->second;
    }
    sequence.normalizeFolders();

    // Continue numbering after the highest id in use, so an id is never
    // handed out again while something may still remember it.
    auto nextAfter = [](const std::string& id, uint64_t current) {
        const auto underscore = id.find_last_of('_');
        if(underscore == std::string::npos || underscore + 1 >= id.size()) return current;
        const std::string digits = id.substr(underscore + 1);
        if(!std::all_of(digits.begin(), digits.end(), [](unsigned char c) { return std::isdigit(c) != 0; })) return current;
        if(digits.size() > 18) return current;
        return std::max<uint64_t>(current, std::stoull(digits) + 1);
    };
    sequence.nextTrackNumber = sequence.tracks.size() + 1;
    sequence.nextBindingNumber = 1;
    sequence.nextClipNumber = 1;
    sequence.nextLaneNumber = 1;
    for(const auto& track : sequence.tracks) {
        sequence.nextTrackNumber = nextAfter(track.id, sequence.nextTrackNumber);
        for(const auto& binding : track.bindings) sequence.nextBindingNumber = nextAfter(binding.id, sequence.nextBindingNumber);
        for(const auto& clip : track.clips) {
            sequence.nextClipNumber = nextAfter(clip.id, sequence.nextClipNumber);
            for(const auto& lane : clip.lanes) sequence.nextLaneNumber = nextAfter(lane.id, sequence.nextLaneNumber);
        }
    }

    // Rebuild waveform caches after loading, once ids and clip storage are
    // final. Legacy Wave lanes were migrated to their containing clip above.
    for(auto& track : sequence.tracks) {
        for(auto& clip : track.clips) {
            if(track.isWaveTrack && !clip.waveFilePath.empty()) reloadWaveform(sequence, track.id, clip.id);
        }
    }

    if(json.contains("clipGroups") && json["clipGroups"].is_array()) {
        for(const auto& groupJson : json["clipGroups"]) {
            if(!groupJson.is_object()) continue;
            ofxOceanodeTimelineClipGroup group;
            group.id = uniqueLoadedId(groupJson.value("id", std::string()),
                                      "timeline_group", sequence.nextGroupNumber, loadedGroupIds);
            if(groupJson.contains("members") && groupJson["members"].is_array()) {
                for(const auto& memberJson : groupJson["members"]) {
                    if(!memberJson.is_object()) continue;
                    const std::string rawTrackId = memberJson.value("trackId", std::string());
                    const std::string rawClipId = memberJson.value("clipId", std::string());
                    const auto trackRemapIt = loadedTrackIdRemap.find(rawTrackId);
                    const auto clipRemapIt = loadedClipIdRemap.find(rawClipId);
                    const std::string resolvedTrackId = trackRemapIt != loadedTrackIdRemap.end() ? trackRemapIt->second : rawTrackId;
                    const std::string resolvedClipId = clipRemapIt != loadedClipIdRemap.end() ? clipRemapIt->second : rawClipId;
                    // Drop a member whose clip didn't survive the load above
                    // (a hand-edited file, or a clip that no longer exists)
                    // rather than keep a dangling reference around.
                    if(sequence.findClip(resolvedTrackId, resolvedClipId) != nullptr)
                        group.members.emplace_back(resolvedTrackId, resolvedClipId);
                }
            }
            if(group.members.size() >= 2) sequence.clipGroups.push_back(std::move(group));
        }
    }
    sequence.nextGroupNumber = sequence.clipGroups.size() + 1;
    for(const auto& group : sequence.clipGroups) sequence.nextGroupNumber = nextAfter(group.id, sequence.nextGroupNumber);

    if(json.contains("play") && json["play"].is_object()) playSettingsFromJson(json["play"], sequence.play);

    // Patterns: the clips read are all on their tracks; those of a pattern
    // other than the current one (a clip saying none is the first's) go
    // aside, with the groups whose clips they are.
    const int current = json.contains("pattern") && json["pattern"].is_number_integer()
        ? std::clamp(json["pattern"].get<int>(), 0, ofxOceanodeTimelineSequence::kMaxPatterns - 1) : 0;
    sequence.pattern = current;
    if(!loadedClipPattern.empty() || current != 0) {
        auto patternOf = [&](const std::string& clipId) {
            const auto found = loadedClipPattern.find(clipId);
            return found == loadedClipPattern.end() ? 0 : found->second;
        };
        for(auto& track : sequence.tracks) {
            std::vector<ofxOceanodeTimelineClip> kept;
            for(auto& clip : track.clips) {
                const int pattern = patternOf(clip.id);
                if(pattern == current) kept.push_back(std::move(clip));
                else track.patternClips[pattern].push_back(std::move(clip));
            }
            track.clips = std::move(kept);
        }
        std::vector<ofxOceanodeTimelineClipGroup> keptGroups;
        for(auto& group : sequence.clipGroups) {
            const int pattern = group.members.empty() ? 0 : patternOf(group.members.front().second);
            if(pattern == current) keptGroups.push_back(std::move(group));
            else sequence.patternClipGroups[pattern].push_back(std::move(group));
        }
        sequence.clipGroups = std::move(keptGroups);
    }
}
namespace {

void clipFileError(std::string* error, const std::string& message) {
    if(error) *error = message;
}
bool validClipDocument(const ofJson& document) {
    if(!document.is_object() || document.value("format", std::string()) != "ofxOceanodeTimelineClip" ||
       document.value("version", 0) != 1 || !document.contains("track") || !document["track"].is_object()) return false;
    const auto& track = document["track"];
    if(!track.contains("clips") || !track["clips"].is_array() || track["clips"].size() != 1 ||
       !track["clips"][0].is_object() || !track.contains("bindings") || !track["bindings"].is_array()) return false;
    std::set<std::string> ids;
    for(const auto& binding : track["bindings"]) {
        if(!binding.is_object()) return false;
        const std::string id = binding.value("id", std::string());
        if(id.empty() || !ids.insert(id).second) return false;
    }
    return true;
}
} // namespace

ofJson ofxOceanodeTimelineManager::exportClip(const std::string& trackId, const std::string& clipId) const {
    return exportClip(editSequence(), trackId, clipId);
}

ofJson ofxOceanodeTimelineManager::exportClip(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                              const std::string& clipId) const {
    const auto* track = getTrack(sequence, trackId);
    const auto* clip = getClip(sequence, trackId, clipId);
    if(track == nullptr || clip == nullptr) return ofJson();
    ofxOceanodeTimelineTrack portable;
    portable.id = "clip_track";
    portable.name = track->name;
    portable.color = track->color;
    portable.isWaveTrack = track->isWaveTrack;
    portable.isGlobalTrack = track->isGlobalTrack;
    // (A Macro Morphing Track's clip names a source of its track's engine:
    // the engine's state stays with the track.)
    portable.isMorphTrack = track->isMorphTrack;
    portable.clips.push_back(*clip);
    portable.clips.front().startBeat = 0.0;
    // A reusable capture must not become the destination track's live capture buffer.
    portable.clips.front().isStateCapture = false;
    std::set<std::string> used;
    for(const auto& lane : clip->lanes) {
        used.insert(lane.bindingIds.begin(), lane.bindingIds.end());
        used.insert(lane.pianoPitchBindingId);
        used.insert(lane.pianoGateBindingId);
        used.insert(lane.pianoVelocityBindingId);
        used.insert(lane.drumDurationBindingId);
        used.insert(lane.drumFilterBindingId);
        used.insert(lane.drumStutterBindingId);
    }
    for(const auto& binding : track->bindings)
        if(used.count(binding.id)) portable.bindings.push_back(binding);
    for(auto group : track->noteGroups) {
        if(!used.count(group.pitchBindingId)) group.pitchBindingId.clear();
        if(!used.count(group.gateBindingId)) group.gateBindingId.clear();
        if(!used.count(group.velocityBindingId)) group.velocityBindingId.clear();
        if(!used.count(group.durationBindingId)) group.durationBindingId.clear();
        if(!used.count(group.filterBindingId)) group.filterBindingId.clear();
        if(!used.count(group.stutterBindingId)) group.stutterBindingId.clear();
        if(!group.members().empty()) portable.noteGroups.push_back(std::move(group));
    }
    // The preset codec, so every lane type and future lane field stays in sync.
    return {{"format", "ofxOceanodeTimelineClip"}, {"version", 1},
            {"timelineVersion", kPresetVersion}, {"track", trackToJson(portable)}};
}

bool ofxOceanodeTimelineManager::saveClipFile(const std::string& trackId, const std::string& clipId,
    const std::string& path, std::string* error) const {
    return saveClipFile(editSequence(), trackId, clipId, path, error);
}

bool ofxOceanodeTimelineManager::saveClipFile(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
    const std::string& clipId, const std::string& path, std::string* error) const {
    clipFileError(error, "");
    std::filesystem::path copiedMedia;
    try {
        auto document = exportClip(sequence, trackId, clipId);
        if(document.is_null() || path.empty()) {
            clipFileError(error, "The clip or save path is no longer available."); return false;
        }
        const auto destination = std::filesystem::absolute(path);
        auto& audio = document["track"]["clips"][0]["waveFilePath"];
        if(audio.is_string() && !audio.get<std::string>().empty()) {
            const auto source = std::filesystem::path(ofToDataPath(ofxOceanodeTimelineSamples::resolveAudioPath(audio.get<std::string>()), true));
            const auto folder = destination.parent_path() / (destination.filename().string() + ".media");
            std::filesystem::create_directories(folder);
            copiedMedia = folder / (ofToString(ofGetSystemTimeMicros()) + "-" + source.filename().string());
            std::filesystem::copy_file(source, copiedMedia);
            audio = std::filesystem::relative(copiedMedia, destination.parent_path()).generic_string();
        }
        if(!oceanodePresetSave::saveJson(destination.string(), document)) {
            if(!copiedMedia.empty()) std::filesystem::remove(copiedMedia);
            clipFileError(error, "Could not write the clip file."); return false;
        }
        return true;
    } catch(const std::exception& e) {
        if(!copiedMedia.empty()) { std::error_code ignored; std::filesystem::remove(copiedMedia, ignored); }
        clipFileError(error, e.what()); return false;
    }
}

ofJson ofxOceanodeTimelineManager::readClipFile(const std::string& path, std::string* error) {
    clipFileError(error, "");
    try {
        auto document = ofLoadJson(path);
        if(!validClipDocument(document) || document.value("timelineVersion", kPresetVersion) > kPresetVersion) {
            clipFileError(error, "This is not a supported Oceanode clip file."); return ofJson();
        }
        auto encoded = document["track"];
        const auto audioPath = encoded["clips"][0].value("waveFilePath", std::string());
        encoded["clips"][0]["waveFilePath"] = "";
        // The codec needs a manager to host it (no project, no transport).
        ofxOceanodeTimelineManager codec;
        ofxOceanodeTimelineSequence decoded;
        codec.sequenceContentFromJson(decoded, withoutNulls({{"version", kPresetVersion}, {"tracks", ofJson::array({encoded})}}));
        if(decoded.tracks.size() != 1 || decoded.tracks.front().clips.size() != 1) {
            clipFileError(error, "The clip contents could not be read."); return ofJson();
        }
        document = codec.exportClip(decoded, decoded.tracks.front().id, decoded.tracks.front().clips.front().id);
        if(!audioPath.empty()) {
            std::filesystem::path media(audioPath);
            if(media.is_relative()) media = std::filesystem::absolute(path).parent_path() / media;
            document["track"]["clips"][0]["waveFilePath"] = media.lexically_normal().string();
        }
        return document;
    } catch(const std::exception& e) {
        clipFileError(error, e.what()); return ofJson();
    }
}

std::pair<std::string, std::string> ofxOceanodeTimelineManager::importClip(const ofJson& document,
    const std::string& trackId, double startBeat, const std::map<std::string, std::string>& targetPaths,
    std::string* error) {
    return importClip(editSequence(), document, trackId, startBeat, targetPaths, error);
}

std::pair<std::string, std::string> ofxOceanodeTimelineManager::importClip(ofxOceanodeTimelineSequence& sequence,
    const ofJson& document, const std::string& trackId, double startBeat,
    const std::map<std::string, std::string>& targetPaths, std::string* error) {
    clipFileError(error, "");
    try {
        if(!validClipDocument(document) || document.value("timelineVersion", kPresetVersion) > kPresetVersion ||
           !std::isfinite(startBeat)) {
            clipFileError(error, "This is not a supported Oceanode clip file."); return {};
        }
        // Decode before touching the destination. No project targets or transport
        // are attached to this manager, and waveform IO is deferred until insertion.
        auto encodedTrack = document["track"];
        const auto audioPath = encodedTrack["clips"][0].value("waveFilePath", std::string());
        encodedTrack["clips"][0]["waveFilePath"] = "";
        ofxOceanodeTimelineSequence decoded;
        sequenceContentFromJson(decoded, withoutNulls({{"version", kPresetVersion}, {"tracks", ofJson::array({encodedTrack})}}));
        if(decoded.tracks.size() != 1 || decoded.tracks.front().clips.size() != 1) {
            clipFileError(error, "The clip contents could not be read."); return {};
        }
        auto source = std::move(decoded.tracks.front());
        auto copy = std::move(source.clips.front());
        copy.waveFilePath = audioPath;
        copy.isStateCapture = false;
        auto* destination = trackId.empty() ? nullptr : getTrack(sequence, trackId);
        if(!trackId.empty() && (destination == nullptr || destination->isWaveTrack != source.isWaveTrack)) {
            clipFileError(error, "Choose an audio track for audio clips, or an automation track for other clips."); return {};
        }
        // A morphing clip plays a source of its track's engine: it goes on a
        // Macro Morphing Track only, never on a track made for it (a timeline
        // has one, and a new one would have no sources), and nothing else does.
        if(source.isMorphTrack != (destination != nullptr && destination->isMorphTrack)) {
            clipFileError(error, source.isMorphTrack ? "Choose the Macro Morphing Track for a morphing clip."
                                                     : "A Macro Morphing Track takes morphing clips only."); return {};
        }
        // Explicit mappings only: never connect an imported clip merely because
        // a different project happens to reuse the original parameter names.
        for(const auto& binding : source.bindings) {
            const auto mapping = targetPaths.find(binding.id);
            if(mapping == targetPaths.end() || mapping->second.empty()) continue;
            auto* parameter = container == nullptr ? nullptr : container->findTimelineParameter(mapping->second);
            if(parameter == nullptr || !isStepLaneCompatible(*parameter) ||
               (parameter->getFlags() & ofxOceanodeParameterFlags_ReadOnly)) {
                clipFileError(error, "A chosen target is unavailable or cannot be automated."); return {};
            }
        }
        // A piano role must retain its own destination; reject ambiguous remaps.
        for(const auto& lane : copy.lanes) {
            std::set<std::string> roles;
            for(const auto* role : {&lane.pianoPitchBindingId, &lane.pianoGateBindingId, &lane.pianoVelocityBindingId,
                                    &lane.drumDurationBindingId, &lane.drumFilterBindingId, &lane.drumStutterBindingId}) {
                const auto mapping = targetPaths.find(*role);
                if(mapping != targetPaths.end() && !mapping->second.empty() && !roles.insert(mapping->second).second) {
                    clipFileError(error, "Choose different parameters for pitch, gate and velocity."); return {};
                }
            }
        }
        const std::string destinationId = destination ? trackId : (source.isWaveTrack
            ? createWaveTrack(sequence, source.name) : createTrack(sequence, source.name));
        destination = getTrack(sequence, destinationId);
        if(trackId.empty()) destination->color = source.color;
        std::map<std::string, std::string> remap;
        std::set<std::string> newBindingIds;
        for(const auto& binding : source.bindings) {
            const auto mapping = targetPaths.find(binding.id);
            if(mapping == targetPaths.end() || mapping->second.empty()) continue;
            std::string id;
            for(const auto& existing : destination->bindings)
                if(existing.parameterPath == mapping->second) id = existing.id;
            if(id.empty()) {
                auto* parameter = container->findTimelineParameter(mapping->second);
                id = addBinding(sequence, destinationId, *parameter, binding.mode);
                newBindingIds.insert(id);
                if(auto* added = getBinding(sequence, destinationId, id)) {
                    added->clampToParameterRange = binding.clampToParameterRange;
                    added->bypass = binding.bypass;
                }
            }
            remap[binding.id] = id;
        }
        auto mapped = [&](const std::string& id) {
            const auto it = remap.find(id); return it == remap.end() ? std::string() : it->second;
        };
        for(auto& lane : copy.lanes) {
            std::vector<std::string> ids;
            for(const auto& old : lane.bindingIds) {
                const auto id = mapped(old);
                if(!id.empty() && std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
            }
            lane.bindingIds = std::move(ids);
            std::vector<std::string> hidden;
            for(const auto& old : lane.hiddenBindingIds) {
                const auto id = mapped(old);
                if(!id.empty() && std::find(hidden.begin(), hidden.end(), id) == hidden.end()) hidden.push_back(id);
            }
            lane.hiddenBindingIds = std::move(hidden);
            lane.pianoPitchBindingId = mapped(lane.pianoPitchBindingId);
            lane.pianoGateBindingId = mapped(lane.pianoGateBindingId);
            lane.pianoVelocityBindingId = mapped(lane.pianoVelocityBindingId);
            lane.remapExpression(mapped);
            lane.drumDurationBindingId = mapped(lane.drumDurationBindingId);
            lane.drumFilterBindingId = mapped(lane.drumFilterBindingId);
            lane.drumStutterBindingId = mapped(lane.drumStutterBindingId);
        }
        // Preserve existing note groups and their lanes. New groups are added
        // directly so importing cannot retarget piano lanes already on the track.
        for(const auto& group : source.noteGroups) {
            const auto pitch = mapped(group.pitchBindingId), gate = mapped(group.gateBindingId), velocity = mapped(group.velocityBindingId);
            const auto duration = mapped(group.durationBindingId), filter = mapped(group.filterBindingId);
            const auto stutter = mapped(group.stutterBindingId);
            if(pitch.empty() && gate.empty() && velocity.empty()) continue;
            bool occupied = false;
            for(const auto& id : {pitch, gate, velocity, duration, filter, stutter})
                if(!id.empty() && (!newBindingIds.count(id) || findNoteGroupForBinding(*destination, id))) occupied = true;
            if(!occupied) {
                auto added = group;
                size_t number = 1;
                do { added.id = "timeline_notes_" + ofToString(number++); }
                while(getNoteGroup(sequence, destinationId, added.id) != nullptr);
                added.pitchBindingId = pitch;
                added.gateBindingId = gate;
                added.velocityBindingId = velocity;
                added.durationBindingId = duration;
                added.filterBindingId = filter;
                added.stutterBindingId = stutter;
                destination->noteGroups.push_back(std::move(added));
            }
        }
        const auto id = createClip(sequence, destinationId, copy.name, std::max(0.0, startBeat), copy.durationBeats);
        if(getClip(sequence, destinationId, id) == nullptr) {
            // (A Macro Morphing Track places a clip by its overlap rules, or not at all.)
            clipFileError(error, "There is no room for the clip there."); return {};
        }
        copy.id = id;
        copy.name = getClip(sequence, destinationId, id)->name;
        copy.startBeat = std::max(0.0, startBeat);
        if(source.isMorphTrack) {
            copy.startBeat = getClip(sequence, destinationId, id)->startBeat;
            copy.durationBeats = getClip(sequence, destinationId, id)->durationBeats;
        }
        auto lanes = std::move(copy.lanes);
        copy.lanes.clear();
        *getClip(sequence, destinationId, id) = std::move(copy);
        for(auto& lane : lanes) {
            lane.id = sequence.makeUniqueLaneId(); ++sequence.nextLaneNumber;
            ofxOceanodeTimelineSyncLfoControlIds(lane);
            getClip(sequence, destinationId, id)->lanes.push_back(std::move(lane));
        }
        if(source.isWaveTrack && !audioPath.empty()) reloadWaveform(sequence, destinationId, id);
        invalidateEvaluationIndexes();
        invalidateSchedule();
        return {destinationId, id};
    } catch(const std::exception& e) {
        clipFileError(error, e.what()); return {};
    }
}

bool ofxOceanodeTimelineManager::savePreset(const std::string& presetFolderPath) const {
    const std::string path = presetFolderPath + "/timeline.json";
    if(!failedLoadPath.empty() && failedLoadPath == path && ofFile::doesFileExist(path)) {
        // This file could not be read when it was loaded: keep a copy before
        // overwriting it, so nothing is lost for good.
        ofFile::copyFromTo(path, presetFolderPath + "/timeline.unreadable.json", false, true);
        failedLoadPath.clear();
    }
    // Wave clips' audio goes with the preset: copied into its samples folder,
    // the saved path naming that copy (the running clips keep their files).
    ofJson json = toJson();
    ofxOceanodeTimelineSamples::embedWavePaths(json, ofxOceanodeTimelineSamples::saveRoot(presetFolderPath));
    return oceanodePresetSave::saveJson(path, json);
}

bool ofxOceanodeTimelineManager::loadPreset(const std::string& presetFolderPath) {
    const std::string path = presetFolderPath + "/timeline.json";
    // Once the file is read (or there is none): the macros of the project
    // loaded before this, and what their timelines drive out here is kept
    // in this file (see restoreOutsideTargets).
    struct Restore {
        ofxOceanodeTimelineManager& manager;
        ~Restore() { manager.restoreOutsideTargets(std::string(), manager.rootTimelines); }
    } restore{*this};
    if(!ofFile::doesFileExist(path)) {
        clear();
        return false;
    }
    failedLoadPath.clear();
    try {
        ofJson json = ofLoadJson(path);
        // (Embedded audio is this folder's, whatever it was called when saved.)
        ofxOceanodeTimelineSamples::rebaseWavePaths(json, presetFolderPath);
        if(!json.is_object()) {
            // ofLoadJson reports a parse error and hands back nothing.
            ofLogError("ofxOceanodeTimeline") << "Could not read " << path
                << " (a copy is kept as timeline.unreadable.json on the next save)";
            clear();
            failedLoadPath = path;
            return false;
        }
        fromJson(json);
        // Its free timelines set to play on load start once their players run.
        // (Named: a bare insert({}) picks the initializer_list overload and inserts nothing.)
        for(const auto& timeline : rootTimelines.timelines) playOnLoadPending.insert(TimelineRef{std::string(), timeline->timelineId});
        for(auto& timeline : rootTimelines.timelines) timeline->loadStamp = ofxOceanodeTimelineSequence::nextLoadStamp();
        return true;
    } catch(const std::exception& e) {
        ofLogError("ofxOceanodeTimeline") << "Could not load timeline: " << e.what()
            << " (a copy is kept as timeline.unreadable.json on the next save)";
        clear();
        failedLoadPath = path;
        return false;
    }
}

ofJson ofxOceanodeTimelineManager::sequenceToJson(const ofxOceanodeTimelineSequence& sequence) const {
    // The content codec of timeline.json, with the timeline's id and its own
    // tempo, loop and meter beside its play settings too (older readers
    // took them from there).
    ofJson json = sequenceContentToJson(sequence);
    json["version"] = kPresetVersion;
    if(!sequence.timelineId.empty()) json["id"] = sequence.timelineId;
    // The current pattern, only when not the first (older files stay as they were).
    if(sequence.pattern != 0) json["pattern"] = sequence.pattern;
    const auto transport = playTransportToJson(sequence.play);
    json["tempo"] = transport["tempo"];
    json["loop"] = transport["loop"];
    json["timeSignature"] = transport["timeSignature"];
    return json;
}

void ofxOceanodeTimelineManager::sequenceFromJson(ofxOceanodeTimelineSequence& sequence, const ofJson& input) {
    const ofJson json = withoutNulls(input);
    sequenceContentFromJson(sequence, json); // keeps its id and canvas
    // An older file keeps the timeline's tempo, loop and meter beside its
    // play settings (a newer one has them in "play" already).
    const bool wholePlay = json.is_object() && json.contains("play") && json["play"].is_object() && json["play"].contains("tempo");
    if(!wholePlay) playTransportFromJson(json, sequence.play);
}

ofJson ofxOceanodeTimelineManager::canvasToJson(const ofxOceanodeTimelineCanvas& canvas) const {
    ofJson json;
    json["timelines"] = ofJson::array();
    for(const auto& timeline : canvas.timelines) json["timelines"].push_back(sequenceToJson(*timeline));
    json["nextTimelineNumber"] = canvas.nextTimelineNumber;
    return json;
}

namespace {
// The number of a "tl_N" id (0 when it is not one).
uint64_t timelineIdNumber(const std::string& id) {
    if(id.rfind("tl_", 0) != 0 || id.size() <= 3 || id.size() > 21) return 0;
    const std::string digits = id.substr(3);
    if(!std::all_of(digits.begin(), digits.end(), [](unsigned char c) { return std::isdigit(c) != 0; })) return 0;
    return std::stoull(digits);
}
} // namespace

void ofxOceanodeTimelineManager::canvasFromJson(ofxOceanodeTimelineCanvas& canvas, const ofJson& json) {
    canvas.timelines.clear();
    canvas.nextTimelineNumber = 1;
    canvas.outsideTargets = ofJson::array();
    if(!json.is_object()) return;
    // Kept as read: given to the macro timelines below once this canvas has
    // loaded (see restoreOutsideTargets).
    if(json.contains("outsideTargets") && json["outsideTargets"].is_array()) canvas.outsideTargets = json["outsideTargets"];
    if(json.contains("timelines") && json["timelines"].is_array()) {
        for(const auto& timelineJson : json["timelines"]) {
            if(!timelineJson.is_object()) continue;
            const std::string id = timelineJson.value("id", std::string());
            if(id.empty() || canvas.find(id) != nullptr) continue;
            auto timeline = std::make_shared<ofxOceanodeTimelineSequence>();
            timeline->base = canvas.base;
            sequenceFromJson(*timeline, timelineJson);
            timeline->timelineId = id;
            canvas.timelines.push_back(std::move(timeline));
        }
    }
    // Numbering continues after the highest id in use.
    uint64_t next = std::max<uint64_t>(json.value("nextTimelineNumber", 1), 1);
    for(const auto& timeline : canvas.timelines) next = std::max(next, timelineIdNumber(timeline->timelineId) + 1);
    canvas.nextTimelineNumber = next;
    // What follows from the file (Follow notes placed in the harmony, an arp
    // rendered from it) is settled at the next update, outside any history:
    // as an edit, it would be an undo step that makes itself again.
    forgetChannelMemo();
    settleAfterLoad = true;
    // FX Tracks' missing nodes are made again after a load (ofxOceanodeTimelineFxTracks.inl).
    fxMadeOnce.clear();
    fxFailedAt.clear();
}

ofJson ofxOceanodeTimelineManager::upgradeTimelineDocument(ofJson json, bool macroFile) {
    if(!json.is_object()) return json;
    const int version = json.value("version", 0);
    // Written before 15: a timeline at the top level (the canvas's then
    // default one), the canvas's further timelines in "timelines". (A
    // document of today's shape that also carries "tracks" at its top level
    // is left alone: the tests mirror the first timeline there.)
    const bool older = version > 0 && version < 15;
    const bool topLevelTimeline = json.contains("tracks") && !json.contains("timelines");
    if(!older && !topLevelTimeline) return json;
    const bool hadPlay = json.contains("play") && json["play"].is_object();
    ofJson playJson = hadPlay ? json["play"] : ofJson::object();
    // A macro file (and the older shape generally) kept the timeline's own
    // tempo, loop and meter beside its play settings; a project file's are
    // the global transport's and stay where they are.
    const bool wholePlay = hadPlay && json["play"].contains("tempo");
    if(macroFile && !wholePlay)
        for(const char* key : {"tempo", "loop", "timeSignature"})
            if(json.contains(key)) playJson[key] = json[key];
    ofxOceanodeTimelinePlaySettings play;
    playSettingsFromJson(playJson, play);
    ofJson timeline = {{"id", "tl_1"}, {"play", playJson}};
    timeline["tracks"] = json.contains("tracks") && json["tracks"].is_array() ? json["tracks"] : ofJson::array();
    timeline["clipGroups"] = json.contains("clipGroups") && json["clipGroups"].is_array() ? json["clipGroups"] : ofJson::array();
    // The default timeline was there once made on purpose, in use, playing
    // on its own, or set up (older files made it by using it).
    const bool created = hadPlay && json["play"].value("created", false);
    const bool existed = created || !timeline["tracks"].empty() || play.free || play != ofxOceanodeTimelinePlaySettings();
    ofJson timelines = json.contains("timelines") && json["timelines"].is_array() ? json["timelines"] : ofJson::array();
    if(existed) timelines.insert(timelines.begin(), std::move(timeline));
    for(const char* key : {"tracks", "clipGroups", "play"}) json.erase(key);
    // Macro tracks placing a canvas's then-default timeline: "tl_1" now.
    for(auto& entry : timelines) {
        if(!entry.is_object() || !entry.contains("tracks") || !entry["tracks"].is_array()) continue;
        for(auto& track : entry["tracks"])
            if(track.is_object() && !track.value("macroCanvas", std::string()).empty() &&
               track.value("macroTimeline", std::string()).empty())
                track["macroTimeline"] = "tl_1";
    }
    json["timelines"] = std::move(timelines);
    uint64_t next = std::max<uint64_t>(json.value("nextTimelineNumber", 1), 1);
    for(const auto& entry : json["timelines"])
        if(entry.is_object()) next = std::max(next, timelineIdNumber(entry.value("id", std::string())) + 1);
    json["nextTimelineNumber"] = next;
    // References to a canvas's then-default timeline name it.
    auto name = [](ofJson& ref) {
        if(ref.is_object() && ref.value("timeline", std::string()).empty()) ref["timeline"] = "tl_1";
    };
    for(const char* key : {"windows", "players"})
        if(json.contains(key) && json[key].is_array())
            for(auto& ref : json[key]) name(ref);
    if(json.contains("clipFollow") && json["clipFollow"].is_array()) {
        ofJson follow = ofJson::array();
        for(const auto& entry : json["clipFollow"]) {
            if(entry.is_string()) follow.push_back({{"canvas", entry.get<std::string>()}, {"timeline", "tl_1"}});
            else if(entry.is_object()) { auto copy = entry; name(copy); follow.push_back(std::move(copy)); }
        }
        json["clipFollow"] = std::move(follow);
    }
    json["version"] = kPresetVersion;
    return json;
}
