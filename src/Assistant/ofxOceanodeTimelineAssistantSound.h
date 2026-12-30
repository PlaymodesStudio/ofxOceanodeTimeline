//
//  ofxOceanodeTimelineAssistantSound.h
//  ofxOceanodeTimeline
//
//  The composition assistant's sound tools (phase 3, docs/assistant.md):
//  set_controls (a node's parameters and, through the audio addon, a Box's
//  window controls and a kit's pads), set_mod_route, set_mixer, load_sample.
//
//  They set the live parameters the windows edit, so a change sounds at once.
//  Every value is checked against its parameter's range before anything is
//  set, a call applies whole or not at all, and each result says what the
//  value was and is.
//
//  Undo: node values are in no history (the timeline's holds the timeline),
//  so a request keeps its own: every value as it was before its first change
//  (SoundSession), put back by the panel's "Undo request" and by the
//  undo_last_change tool, together with the timeline's step. Cmd+Z in the
//  timeline does not reach sound changes.
//
//  What needs the audio addon (window controls, mixer, samples, routes)
//  comes through ofxOceanodeTimelineAssistantProvider. Header only.
//

#pragma once

#include "ofxOceanodeTimelineAssistantEdits.h"
#include <unordered_set>

namespace ofxOceanodeTimelineAssistant {

struct SoundSession {
    // What this request changed, newest last: each puts one thing back.
    std::vector<std::function<void(const LiveContext&)>> undo;
    void beginRequest() { undo.clear(); }
    bool undoAll(const LiveContext& context) {
        if(undo.empty()) return false;
        for(auto it = undo.rbegin(); it != undo.rend(); ++it) (*it)(context);
        undo.clear();
        return true;
    }
};

// A sample file given as an absolute path or as list_library lists it: its
// absolute path in `path`. False with `error`.
inline bool resolveSampleFile(const LiveContext& context, std::string& path, std::string& error) {
    std::error_code fsError;
    if(!path.empty() && path.front() == '/' && std::filesystem::is_regular_file(path, fsError)) return true;
    std::string absolute;
    int matches = 0;
    if(context.library != nullptr && context.library->isReady()) {
        const auto slash = path.find_last_of('/');
        size_t total = 0;
        for(const auto& entry : context.library->search(slash == std::string::npos ? path : path.substr(slash + 1), 200, total)) {
            const std::string listed = entry.label + "/" + entry.relative;
            if(listed == path || entry.relative == path || (listed.size() > path.size() && listed.compare(listed.size() - path.size(), path.size(), path) == 0)) {
                if(matches == 0) absolute = entry.absolute;
                ++matches;
            }
        }
    }
    if(matches == 0) { error = "No file \"" + path + "\" in the sample library. Search with list_library(\"samples\", ...) and give a result as listed."; return false; }
    if(matches > 1 && path.find('/') == std::string::npos) { error = "Several files are called \"" + path + "\": give it with its folders, as list_library lists it."; return false; }
    path = absolute;
    return true;
}

inline bool isSoundTool(const std::string& name) {
    return name == "set_controls" || name == "set_mod_route" || name == "set_mixer" || name == "load_sample" || name == "set_step_pattern";
}

inline nlohmann::json soundToolDefinitions() {
    using Json = nlohmann::json;
    auto tool = [](const std::string& name, const std::string& description, Json properties) {
        Json required = Json::array();
        for(auto it = properties.begin(); it != properties.end(); ++it) required.push_back(it.key());
        return Json{{"name", name}, {"description", description}, {"strict", true}, {"eager_input_streaming", true},
                    {"input_schema", {{"type", "object"}, {"properties", properties}, {"required", required}, {"additionalProperties", false}}}};
    };
    auto described = [](Json type, const std::string& description) { type["description"] = description; return type; };
    const Json text = {{"type", "string"}};
    const Json node = described(text, "A track's name (its instrument), or a node as get_node names it (\"SC_Filter4Pole_1\", or \"Macro 1 / Macro 8::SC_Filter4Pole_1\")");
    Json tools = Json::array();
    tools.push_back(tool("set_controls",
        "Set controls of an instrument or effect: the values get_node shows. Keys are as get_node prints them: a node "
        "parameter by its name (\"Detune\", \"Cutp\"), a Box's window control as Section_Name (\"Env2_Decay\", \"Osc2_Level\", "
        "\"Saturation_On\", \"Cutoff\"). For a kit (SampleBox) give the pad number and that pad's keys (\"Level\", \"Pan\", \"Reverse\"). "
        "Every value is checked against the control's range; the result shows each value before and after. Read the node first.",
        {{"node", node},
         {"pad", described(Json{{"type", "integer"}}, "0 for the node itself; a kit's pad number (1..) for that pad's controls")},
         {"values", described(text, "Settings separated by ';', each \"Key=value\": numbers, on/off, or a dropdown option's name. \"Cutoff=62; Env2_Decay=0.2; Saturation_On=off\"")}}));
    tools.push_back(tool("set_mod_route",
        "Set one route of a synth's modulation matrix (AnalogBox): how much a source moves a target. 0 removes the route.",
        {{"node", node},
         {"source", described(text, "LFO1..LFO8, Env1..Env4, Velocity, Random, Ext1..Ext8, Voice")},
         {"target", described(text, "A target's name as get_node lists them (\"Cutoff\", \"Pitch\", \"Amp\")")},
         {"amount", described(Json{{"type", "number"}}, "-1 .. 1")}}));
    tools.push_back(tool("set_mixer",
        "Change one mixer strip. Settings: level (dB, up to +12), pan (-1..1), mute, solo, send <return name> (dB, 0 or below, or off), "
        "duck_by (a track's strip, or off), duck_strength (0..1), duck_threshold (dB), duck_attack, duck_release (ms), adapt "
        "(Direct/Wrap/Blocks/Stretch), highpass (Hz or off), hp_slope (12/24), comp (on/off), comp_threshold, comp_ratio, comp_attack, "
        "comp_release, comp_makeup, comp_mix, sat (on/off), sat_drive, sat_mix, echo (on/off), echo_beats, echo_feedback, echo_mix, "
        "reverb (on/off), reverb_decay, reverb_size, reverb_predelay, reverb_mix, width, mono_below (Hz or off). The result shows the strip as it is now.",
        {{"strip", described(text, "A track strip by name or number, or \"return Space\", \"bus 1\"")},
         {"settings", described(text, "Settings separated by ';', each \"name=value\": \"level=-3 dB; duck_by=Kick; duck_strength=0.6; send Space=-12\"")}}));
    tools.push_back(tool("load_sample",
        "Load a sound file onto a pad of a kit (SampleBox). Find files with list_library(\"samples\", ...) and give one as it is listed, "
        "or give the path get_sound returned (a Splice or Freesound sound). "
        "The pad's row keeps its hits; the sample loads in a moment. A pad number past the kit's last adds the pads up to it (a SampleBox has "
        "up to 16): then give the new pad a row with set_drum_row.",
        {{"node", node}, {"pad", described(Json{{"type", "integer"}}, "The pad number, 1..")},
         {"file", described(text, "A file as list_library lists it (\"SAMPLES/PERCUSSION/SPLICE/.../snare.wav\"), or an absolute path")}}));
    tools.push_back(tool("set_step_pattern",
        "Write a track of a Box that plays a pattern of its own (a Rhythm Box: a step sequencer, in time with the transport, no notes from the "
        "timeline). get_node on the Box shows its tracks and patterns. Give a track's name or number to change it, or a type to add one. Fields "
        "left empty (\"\", 0, -1) keep what is there.",
        {{"node", node},
         {"track", described(text, "The track's name or 1-based number; a new name (or \"\") with a type adds a track")},
         {"type", described(text, "For a new track: sample, kick, snare, noise, click or sub (the last five are synthesized); \"\" otherwise")},
         {"steps", described(text, "One character a step, spaces ignored: X accent, x hit, o ghost, ? a hit on a 50% chance, . rest. Shorter than the "
                                   "track: it repeats. \"\" keeps the pattern")},
         {"beats", described(Json{{"type", "integer"}}, "The track's length in beats; 0 keeps it")},
         {"steps_per_beat", described(Json{{"type", "integer"}}, "Steps in a beat (4 = 16ths, 3 = triplets, 8 = 32nds); 0 keeps it. beats x steps_per_beat is 64 at most")},
         {"sample", described(text, "For a sample track: a file as list_library lists it, or a path get_sound returned; \"\" keeps it")},
         {"volume", described(Json{{"type", "number"}}, "The track's volume 0..1; -1 keeps it")},
         {"mute", described(text, "\"on\", \"off\", or \"\" to keep it")},
         {"swing", described(Json{{"type", "number"}}, "The whole Box's swing 0..0.5; -1 keeps it")}}));
    return tools;
}

// ---- Nodes ----

struct NodeRef { std::string canvas, label; };

// A node by track name (the instrument that makes its sound), or by its name.
inline ofxOceanodeNodeModel* resolveNode(const LiveContext& context, const std::string& query, NodeRef& ref, std::string& trackId, std::string& error) {
    const auto* sequence = context.sequence();
    auto* audio = ofxOceanodeTimelineAudioGraph::provider();
    trackId.clear();
    if(sequence != nullptr && context.manager != nullptr)
        if(const auto* track = findTrack(*sequence, query))
            if(auto* node = context.manager->channelNode(*track)) {
                auto* source = audio != nullptr ? audio->soundSource(*node) : node;
                if(source == nullptr) source = node;
                ref = {source->getParents(), source->getParameterGroup().getName()};
                trackId = track->id;
                return source;
            }
    std::string canvas, name = query;
    const auto sep = query.find("::");
    if(sep != std::string::npos) { canvas = query.substr(0, sep); name = query.substr(sep + 2); }
    ofxOceanodeNodeModel* found = nullptr;
    int matches = 0;
    std::string candidates;
    context.forEachNode([&](const std::string& path, ofxOceanodeNodeModel& model) {
        const auto label = model.getParameterGroup().getName();
        if(candidates.size() < 1500) candidates += (candidates.empty() ? "" : ", ") + (path.empty() ? label : path + "::" + label);
        if(lowerCopy(label) != lowerCopy(name)) return;
        if(!canvas.empty() && lowerCopy(path) != lowerCopy(canvas)) return;
        ++matches;
        if(found == nullptr) { found = &model; ref = {path, label}; }
    });
    if(found == nullptr) { error = "No node \"" + query + "\". Nodes: " + candidates; return nullptr; }
    if(matches > 1) { error = "Several nodes are called \"" + name + "\": name its canvas too (\"Macro 1 / Macro 3::" + name + "\"). Nodes: " + candidates; return nullptr; }
    // The track that plays it, for the scope: the one whose chain holds it.
    if(sequence != nullptr && context.manager != nullptr && audio != nullptr)
        for(const auto& track : sequence->tracks) {
            auto* node = context.manager->channelNode(track);
            if(node == nullptr) continue;
            auto* source = audio->soundSource(*node);
            if(source == nullptr) source = node;
            const auto chain = audio->channelChain(*source);
            if(node == found || source == found || std::find(chain.begin(), chain.end(), found) != chain.end()) { trackId = track.id; break; }
        }
    return found;
}
inline ofxOceanodeNodeModel* findNode(const LiveContext& context, const NodeRef& ref) {
    ofxOceanodeNodeModel* found = nullptr;
    context.forEachNode([&](const std::string& path, ofxOceanodeNodeModel& model) {
        if(found == nullptr && path == ref.canvas && model.getParameterGroup().getName() == ref.label) found = &model;
    });
    return found;
}

// ---- One value ----

// What a control is, behind either kind of parameter (a node's Oceanode
// wrapper, a Box window's plain ofParameter).
template<class T> ofParameter<T>* plainParameter(ofAbstractParameter* parameter) {
    if(auto* wrapped = dynamic_cast<ofxOceanodeParameter<T>*>(parameter)) return &wrapped->getParameter();
    return dynamic_cast<ofParameter<T>*>(parameter);
}

struct ValuePlan {
    std::function<void()> apply;
    // The value it had, onto the control found again later (the request's undo).
    std::function<void(ofAbstractParameter*)> restore;
    std::string before, after, range;
};

// Checks `text` against the control and plans the set. False with `error`.
inline bool planValue(ofAbstractParameter* parameter, const std::string& key, const std::string& text, ValuePlan& plan, std::string& error) {
    const auto lowered = lowerCopy(text);
    double number = 0.0;
    const bool isNumber = parseNumber(text, number);
    std::vector<std::string> options;
    if(auto* oceanode = dynamic_cast<ofxOceanodeAbstractParameter*>(parameter)) options = oceanode->getDropdownOptions();
    if(auto* p = plainParameter<float>(parameter)) {
        if(!isNumber) { error = key + " takes a number, not \"" + text + "\"."; return false; }
        if(number < p->getMin() - 1e-6 || number > p->getMax() + 1e-6) {
            error = key + " is " + num(p->getMin(), 4) + " .. " + num(p->getMax(), 4) + " (now " + num(p->get(), 4) + "); " + num(number, 4) + " is out of range.";
            return false;
        }
        plan.before = num(p->get(), 4); plan.after = num(number, 4);
        plan.range = num(p->getMin(), 4) + " .. " + num(p->getMax(), 4);
        plan.apply = [p, number]() { p->set(static_cast<float>(number)); };
        plan.restore = [old = p->get()](ofAbstractParameter* c) { if(auto* q = plainParameter<float>(c)) q->set(old); };
        return true;
    }
    if(auto* p = plainParameter<int>(parameter)) {
        int value = 0;
        bool read = false;
        for(size_t i = 0; i < options.size(); ++i) if(lowerCopy(options[i]) == lowered) { value = static_cast<int>(i); read = true; }
        if(!read && isNumber && std::abs(number - std::round(number)) < 1e-9) { value = static_cast<int>(std::lround(number)); read = true; }
        if(!read && (lowered == "on" || lowered == "off")) { value = lowered == "on" ? 1 : 0; read = true; }
        if(!read) {
            error = key + " takes a whole number" + (options.empty() ? std::string() : " or one of its options") + ", not \"" + text + "\".";
            if(!options.empty()) { error += " Options:"; for(const auto& o : options) error += " " + o + ";"; }
            return false;
        }
        if(value < p->getMin() || value > p->getMax()) {
            error = key + " is " + std::to_string(p->getMin()) + " .. " + std::to_string(p->getMax()) + " (now " + std::to_string(p->get()) + "); " + std::to_string(value) + " is out of range.";
            return false;
        }
        auto named = [&](int v) { return std::to_string(v) + (v >= 0 && v < static_cast<int>(options.size()) ? " (" + options[static_cast<size_t>(v)] + ")" : std::string()); };
        plan.before = named(p->get()); plan.after = named(value);
        plan.range = std::to_string(p->getMin()) + " .. " + std::to_string(p->getMax());
        plan.apply = [p, value]() { p->set(value); };
        plan.restore = [old = p->get()](ofAbstractParameter* c) { if(auto* q = plainParameter<int>(c)) q->set(old); };
        return true;
    }
    if(auto* p = plainParameter<bool>(parameter)) {
        const bool on = lowered == "on" || lowered == "true" || lowered == "1" || lowered == "yes";
        if(!on && lowered != "off" && lowered != "false" && lowered != "0" && lowered != "no") { error = key + " is on or off, not \"" + text + "\"."; return false; }
        plan.before = p->get() ? "on" : "off"; plan.after = on ? "on" : "off";
        plan.apply = [p, on]() { p->set(on); };
        plan.restore = [old = p->get()](ofAbstractParameter* c) { if(auto* q = plainParameter<bool>(c)) q->set(old); };
        return true;
    }
    if(auto* p = plainParameter<std::vector<float>>(parameter)) {
        // One value for every voice or channel, or a comma-separated list.
        std::vector<float> values;
        for(const auto& item : splitTrimmed(text, ',')) {
            double v = 0.0;
            if(!parseNumber(item, v)) { error = key + " takes a number (or numbers separated by commas), not \"" + text + "\"."; return false; }
            values.push_back(static_cast<float>(v));
        }
        if(values.empty()) { error = key + " needs a value."; return false; }
        const float low = p->getMin().empty() ? -1e30f : p->getMin().front(), high = p->getMax().empty() ? 1e30f : p->getMax().front();
        for(float v : values)
            if(v < low - 1e-6f || v > high + 1e-6f) {
                error = key + " is " + num(low, 4) + " .. " + num(high, 4) + "; " + num(v, 4) + " is out of range.";
                return false;
            }
        if(values.size() == 1 && p->get().size() > 1) { const float one = values.front(); values.assign(p->get().size(), one); }
        auto shown = [](const std::vector<float>& v) {
            if(v.empty()) return std::string("[]");
            if(std::all_of(v.begin(), v.end(), [&](float x) { return std::abs(x - v.front()) < 1e-6f; })) return num(v.front(), 4);
            std::string s = "[";
            for(size_t i = 0; i < v.size() && i < 8; ++i) s += (i ? ", " : "") + num(v[i], 3);
            return s + (v.size() > 8 ? ", ...]" : "]");
        };
        plan.before = shown(p->get()); plan.after = shown(values);
        plan.range = num(low, 4) + " .. " + num(high, 4);
        plan.apply = [p, values]() { p->set(values); };
        plan.restore = [old = p->get()](ofAbstractParameter* c) { if(auto* q = plainParameter<std::vector<float>>(c)) q->set(old); };
        return true;
    }
    if(auto* p = plainParameter<std::string>(parameter)) {
        plan.before = "\"" + p->get() + "\""; plan.after = "\"" + text + "\"";
        plan.apply = [p, text]() { p->set(text); };
        plan.restore = [old = p->get()](ofAbstractParameter* c) { if(auto* q = plainParameter<std::string>(c)) q->set(old); };
        return true;
    }
    error = key + " is not a value that can be set from here.";
    return false;
}

// A control of `node`: a window control from the audio addon, else a node parameter by name.
inline ofAbstractParameter* findControl(ofxOceanodeNodeModel& node, const std::string& key, int pad) {
    if(auto* assistant = ofxOceanodeTimelineAssistantProviders::provider())
        if(auto* control = assistant->soundControl(node, key, pad)) return control;
    if(pad != 0) return nullptr;
    const auto wanted = lowerCopy(key);
    for(const auto& parameter : node.getParameterGroup()) {
        if(lowerCopy(parameter->getName()) == wanted || lowerCopy(parameter->getEscapedName()) == wanted) return parameter.get();
    }
    return nullptr;
}

inline std::string sourceLabel(int s) {
    if(s < 8) return "LFO" + std::to_string(s + 1);
    if(s < 12) return "Env" + std::to_string(s - 7);
    if(s == 12) return "Velocity";
    if(s == 13) return "Random";
    if(s < 22) return "Ext" + std::to_string(s - 13);
    return "Voice";
}

// ---- Running them ----

inline std::string runSoundTool(const std::string& name, const nlohmann::json& input, const LiveContext& context, EditSession& edits,
                                SoundSession& session, bool& isError) {
    isError = false;
    auto fail = [&](const std::string& why) { isError = true; return why; };
    auto str = [&](const char* key) { return input.is_object() && input.contains(key) && input[key].is_string() ? input[key].get<std::string>() : std::string(); };
    auto numberOf = [&](const char* key) { return input.is_object() && input.contains(key) && input[key].is_number() ? input[key].get<double>() : 0.0; };
    if(!edits.enabled) return fail("Edits are switched off in the panel (\"Allow edits\"). Describe the change as text instead.");
    auto* assistant = ofxOceanodeTimelineAssistantProviders::provider();
    const auto* sequence = context.sequence();
    auto inScope = [&](const std::string& trackId, const std::string& what) -> std::string {
        if(edits.scope.trackIds.empty() || (!trackId.empty() && edits.scope.trackIds.count(trackId))) return "";
        std::string names;
        if(sequence != nullptr)
            for(const auto& id : edits.scope.trackIds) if(const auto* t = sequence->findTrack(id)) names += (names.empty() ? "" : ", ") + t->name;
        return what + " is outside this request's scope (the user selected: " + names + "). Tell the user and ask them to select it or clear the selection.";
    };

    if(name == "set_controls") {
        std::string error, trackId;
        NodeRef ref;
        auto* node = resolveNode(context, str("node"), ref, trackId, error);
        if(node == nullptr) return fail(error);
        if(!(error = inScope(trackId, "\"" + str("node") + "\"")).empty()) return fail(error);
        const int pad = static_cast<int>(numberOf("pad"));
        const int pads = assistant != nullptr ? assistant->kitPads(*node) : 0;
        if(pad < 0 || (pad > 0 && pads == 0)) return fail("\"" + ref.label + "\" has no pads: use pad 0.");
        if(pad > pads) return fail("\"" + ref.label + "\" has pads 1.." + std::to_string(pads) + ".");
        std::unordered_set<ofxOceanodeAbstractParameter*> bound;
        if(context.manager != nullptr) context.manager->collectBoundParameters(bound);
        struct Planned { std::string key; ValuePlan plan; };
        std::vector<Planned> planned;
        for(const auto& entry : splitTrimmed(str("values"), ';')) {
            const auto eq = entry.find('=');
            if(eq == std::string::npos) return fail("Write each setting as Key=value; \"" + entry + "\" has no '='. Nothing was changed.");
            const auto parts = std::pair<std::string, std::string>{splitTrimmed(entry.substr(0, eq), '\n').empty() ? "" : splitTrimmed(entry.substr(0, eq), '\n').front(),
                                                                    splitTrimmed(entry.substr(eq + 1), '\n').empty() ? "" : splitTrimmed(entry.substr(eq + 1), '\n').front()};
            std::string key = parts.first;
            auto* control = findControl(*node, key, pad);
            if(control == nullptr) {
                // The window's keys are Section_Name: a space typed for the underscore is forgiven.
                std::string underscored = key;
                for(auto& c : underscored) if(c == ' ') c = '_';
                control = findControl(*node, underscored, pad);
                if(control != nullptr) key = underscored;
            }
            if(control == nullptr) {
                std::string keys;
                if(assistant != nullptr) for(const auto& k : assistant->soundControlKeys(*node, pad)) if(keys.size() < 2500) keys += " " + k + ";";
                if(pad == 0) for(const auto& parameter : node->getParameterGroup()) if(keys.size() < 3000) keys += " " + parameter->getName() + ";";
                return fail("\"" + ref.label + "\"" + (pad > 0 ? " pad " + std::to_string(pad) : std::string()) + " has no control \"" + parts.first +
                            "\". Nothing was changed. Controls:" + keys);
            }
            if(auto* oceanode = dynamic_cast<ofxOceanodeAbstractParameter*>(control)) {
                if(bound.count(oceanode)) return fail(key + " is driven by the timeline (a track automates it): setting it would not hold. Nothing was changed.");
                if(oceanode->hasInConnection()) return fail(key + " is fed by a cable: its value comes from there. Nothing was changed.");
            }
            Planned item{key, {}};
            if(!planValue(control, key, parts.second, item.plan, error)) return fail(error + " Nothing was changed.");
            planned.push_back(std::move(item));
        }
        if(planned.empty()) return fail("No settings given.");
        std::ostringstream out;
        out << "Set on \"" << ref.label << "\"" << (pad > 0 ? " pad " + std::to_string(pad) : std::string()) << ":";
        for(auto& item : planned) {
            item.plan.apply();
            out << "\n  " << item.key << ": " << item.plan.before << " -> " << item.plan.after;
            if(!item.plan.range.empty()) out << "  [" << item.plan.range << "]";
            // Back to what it was: found again by name (the node may be gone by then).
            const auto key = item.key;
            const auto restore = item.plan.restore;
            session.undo.push_back([ref, key, pad, restore](const LiveContext& later) {
                auto* laterNode = findNode(later, ref);
                auto* control = laterNode != nullptr ? findControl(*laterNode, key, pad) : nullptr;
                if(control != nullptr && restore) restore(control);
            });
        }
        ++edits.changes;
        return out.str() + "\n";
    }

    if(name == "set_mod_route") {
        std::string error, trackId;
        NodeRef ref;
        auto* node = resolveNode(context, str("node"), ref, trackId, error);
        if(node == nullptr) return fail(error);
        if(!(error = inScope(trackId, "\"" + str("node") + "\"")).empty()) return fail(error);
        const auto targets = assistant != nullptr ? assistant->routeTargets(*node) : std::vector<std::string>{};
        if(targets.empty()) return fail("\"" + ref.label + "\" has no modulation matrix that can be set from here.");
        int source = -1, target = -1;
        std::string wantedSource = lowerCopy(str("source")), wantedTarget = lowerCopy(str("target"));
        wantedSource.erase(std::remove(wantedSource.begin(), wantedSource.end(), ' '), wantedSource.end());
        for(int s = 0; s < 23; ++s) if(lowerCopy(sourceLabel(s)) == wantedSource) source = s;
        if(wantedSource == "vel") source = 12;
        for(size_t t = 0; t < targets.size(); ++t) if(lowerCopy(targets[t]) == wantedTarget) target = static_cast<int>(t);
        if(source < 0) return fail("Unknown source \"" + str("source") + "\": LFO1..LFO8, Env1..Env4, Velocity, Random, Ext1..Ext8, Voice.");
        if(target < 0) {
            error = "Unknown target \"" + str("target") + "\". Targets:";
            for(const auto& t : targets) error += " " + t + ";";
            return fail(error);
        }
        const double amount = numberOf("amount");
        if(amount < -1.0 || amount > 1.0) return fail("A route's amount is -1 .. 1.");
        float previous = 0.0f;
        if(!assistant->setRoute(*node, source, target, static_cast<float>(amount), previous)) return fail("The route could not be set.");
        session.undo.push_back([ref, source, target, previous](const LiveContext& later) {
            auto* laterNode = findNode(later, ref);
            auto* provider = ofxOceanodeTimelineAssistantProviders::provider();
            float ignored = 0.0f;
            if(laterNode != nullptr && provider != nullptr) provider->setRoute(*laterNode, source, target, previous, ignored);
        });
        ++edits.changes;
        return "Route on \"" + ref.label + "\": " + sourceLabel(source) + " -> " + targets[static_cast<size_t>(target)] + " " + num(previous, 3) + " -> " + num(amount, 3) + ".";
    }

    if(name == "set_mixer") {
        if(assistant == nullptr || context.manager == nullptr || sequence == nullptr) return fail("No mixer in this build.");
        // The mixer the song's tracks reach.
        auto* audio = ofxOceanodeTimelineAudioGraph::provider();
        ofxOceanodeNodeModel* mixer = nullptr;
        std::string stripTrackId;
        const auto wanted = lowerCopy(str("strip"));
        for(const auto& track : sequence->tracks) {
            auto* node = context.manager->channelNode(track);
            if(node == nullptr) continue;
            auto* source = audio != nullptr ? audio->soundSource(*node) : node;
            if(source == nullptr) source = node;
            auto* reached = context.manager->channelMixerOf(*source);
            if(reached == nullptr) continue;
            if(mixer == nullptr) mixer = reached;
            const int strip = context.manager->channelStripOf(*source);
            if(reached == mixer && (lowerCopy(track.name) == wanted || (strip >= 0 && wanted == std::to_string(strip + 1)))) stripTrackId = track.id;
        }
        if(mixer == nullptr) return fail("No mixer is reached by the song's tracks.");
        std::string error;
        if(!(error = inScope(stripTrackId, "Strip \"" + str("strip") + "\"")).empty()) return fail(error);
        std::vector<std::pair<std::string, std::string>> settings;
        for(const auto& entry : splitTrimmed(str("settings"), ';')) {
            const auto eq = entry.find('=');
            if(eq == std::string::npos) return fail("Write each setting as name=value; \"" + entry + "\" has no '='. Nothing was changed.");
            const auto key = splitTrimmed(entry.substr(0, eq), '\n'), value = splitTrimmed(entry.substr(eq + 1), '\n');
            if(key.empty() || value.empty()) return fail("Write each setting as name=value; \"" + entry + "\" is incomplete. Nothing was changed.");
            settings.push_back({key.front(), value.front()});
        }
        std::function<void()> undo;
        std::string result;
        if(!assistant->editMixer(*mixer, str("strip"), settings, undo, result, error)) return fail(error);
        const NodeRef mixerRef{mixer->getParents(), mixer->getParameterGroup().getName()};
        if(undo) session.undo.push_back([undo, mixerRef](const LiveContext& later) { if(findNode(later, mixerRef) != nullptr) undo(); });
        ++edits.changes;
        return result;
    }

    if(name == "set_step_pattern") {
        if(assistant == nullptr) return fail("No audio addon in this build.");
        std::string error, trackId;
        NodeRef ref;
        auto* node = resolveNode(context, str("node"), ref, trackId, error);
        if(node == nullptr) return fail(error);
        if(!(error = inScope(trackId, "\"" + str("node") + "\"")).empty()) return fail(error);
        // (A number left out keeps what is there, as -1 does.)
        auto kept = [&](const char* key) { return input.is_object() && input.contains(key) && input[key].is_number() ? input[key].get<double>() : -1.0; };
        nlohmann::json request = {{"track", str("track")}, {"type", str("type")}, {"steps", str("steps")}, {"mute", str("mute")},
                                  {"beats", numberOf("beats")}, {"steps_per_beat", numberOf("steps_per_beat")}, {"volume", kept("volume")},
                                  {"swing", kept("swing")}};
        // A sample: an absolute path, or one as list_library lists it.
        if(!str("sample").empty()) {
            std::string path = str("sample");
            if(!resolveSampleFile(context, path, error)) return fail(error);
            request["sample"] = path;
        }
        std::string result;
        std::function<void()> undo;
        if(!assistant->setStepPattern(*node, request, result, error, undo))
            return fail(error.empty() ? "\"" + ref.label + "\" has no pattern of its own to write (a Rhythm Box does). For an instrument that takes notes, write its clip." : error);
        if(undo) session.undo.push_back([undo, ref](const LiveContext& later) { if(findNode(later, ref) != nullptr) undo(); });
        ++edits.changes;
        return "\"" + ref.label + "\": " + result;
    }

    if(name == "load_sample") {
        if(assistant == nullptr) return fail("No audio addon in this build.");
        std::string error, trackId;
        NodeRef ref;
        auto* node = resolveNode(context, str("node"), ref, trackId, error);
        if(node == nullptr) return fail(error);
        if(!(error = inScope(trackId, "\"" + str("node") + "\"")).empty()) return fail(error);
        const int pad = static_cast<int>(numberOf("pad"));
        const int pads = assistant->kitPads(*node);
        if(pads == 0) return fail("\"" + ref.label + "\" is not a kit: samples go onto a SampleBox's pads.");
        const int limit = std::max(pads, assistant->kitPadLimit(*node));
        if(pad < 1 || pad > limit) return fail("\"" + ref.label + "\" has pads 1.." + std::to_string(pads) + (limit > pads ? " and can have up to " + std::to_string(limit) + "." : "."));
        const int added = std::max(0, pad - pads);
        // The file: an absolute path, or one as list_library lists it.
        std::string path = str("file");
        if(!resolveSampleFile(context, path, error)) return fail(error);
        std::string previous;
        if(!assistant->loadSample(*node, pad, path, previous, error)) return fail(error);
        session.undo.push_back([ref, pad, previous](const LiveContext& later) {
            auto* laterNode = findNode(later, ref);
            auto* provider = ofxOceanodeTimelineAssistantProviders::provider();
            std::string ignored, why;
            if(laterNode != nullptr && provider != nullptr && !previous.empty()) provider->loadSample(*laterNode, pad, previous, ignored, why);
        });
        ++edits.changes;
        auto file = [](const std::string& p) { const auto s = p.find_last_of('/'); return s == std::string::npos ? p : p.substr(s + 1); };
        return "Pad " + std::to_string(pad) + " of \"" + ref.label + "\" now plays " + file(path) + (previous.empty() ? std::string() : " (it played " + file(previous) + ")") +
               ". It loads in a moment; the pad's settings (level, envelope, pitch) are unchanged." +
               (added > 0 ? " The kit had " + std::to_string(pads) + " pad" + (pads == 1 ? "" : "s") + ": " + std::to_string(added) + " added (undoing the request leaves the new pad" +
                            (added == 1 ? "" : "s") + " there, with this sample). Give pad " + std::to_string(pad) + " a row with set_drum_row to play it." : "");
    }
    return fail("Unknown tool " + name + ".");
}

// undo_last_change for a request that changed sound, the timeline, or both.
inline std::string runUndoLastChange(const nlohmann::json& input, const LiveContext& context, EditSession& edits, SoundSession& sound, bool& isError) {
    const bool soundUndone = sound.undoAll(context);
    bool timelineError = false;
    const auto text = runEditTool("undo_last_change", input, context, edits, timelineError);
    if(!timelineError) { isError = false; return text + (soundUndone ? " The sound changes of this request were put back too." : ""); }
    if(soundUndone) { isError = false; return "Undone: the sound changes of this request were put back. (Timeline: " + text + ")"; }
    isError = true;
    return text;
}

}  // namespace ofxOceanodeTimelineAssistant
