//
//  ofxOceanodeTimelineAssistantSurvey.h
//  ofxOceanodeTimeline
//
//  A patch as the composition assistant needs to see it before converting a
//  hand-patched project to the timeline's track conventions
//  (docs/assistant.md): every sound source, what plays it (the chain of nodes
//  behind its gate and pitch inputs, with seeds and patterns, followed
//  through portals and macro pins), where its audio goes (effects, mixer,
//  strip) and whether it is a track already. The timeline's state shows none
//  of this: cables are invisible there.
//
//  A pure function of a neutral graph (nodes with a few settings, cables),
//  which is filled from a saved preset folder here (the tests run it on real
//  presets) or from the live patch (ofxOceanodeTimelineAssistantConvert.h).
//  Standard library and JSON only. Header only.
//

#pragma once

#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace ofxOceanodeTimelineAssistant {
namespace survey {

struct Node {
    std::string canvas;   // "" the root, "Macro_1", "Macro_1/Macro_2"
    std::string name;     // its name in its canvas ("SC_analogBox_1")
    bool instrument = false;                    // takes notes (the live patch knows; a folder guesses)
    std::map<std::string, std::string> info;    // settings worth showing ("Seed" -> "1")
};
struct Cable { std::string canvas, from, fromPort, to, toPort; };
struct Graph {
    std::vector<Node> nodes;
    std::vector<Cable> cables;
    // Sound sources that are tracks already: canvas + "::" + name -> the track's name.
    std::map<std::string, std::string> tracks;
    std::string preset;   // what is open
    int timelineTracks = 0;

    const Node* find(const std::string& canvas, const std::string& name) const {
        for(const auto& node : nodes) if(node.canvas == canvas && node.name == name) return &node;
        return nullptr;
    }
};

// "SC_analogBox_1" -> "SC_analogBox"; "SC_SuperSaw*_1" -> "SC_SuperSaw".
inline std::string typeOf(std::string name) {
    const auto underscore = name.find_last_of('_');
    if(underscore != std::string::npos && underscore + 1 < name.size() &&
       std::all_of(name.begin() + static_cast<long>(underscore) + 1, name.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); }))
        name.erase(underscore);
    name.erase(std::remove(name.begin(), name.end(), '*'), name.end());
    return name;
}
inline bool starts(const std::string& text, const char* prefix) { return text.rfind(prefix, 0) == 0; }
inline std::string parentCanvas(const std::string& canvas) {
    const auto slash = canvas.find_last_of('/');
    return slash == std::string::npos ? std::string() : canvas.substr(0, slash);
}
inline std::string lastOf(const std::string& canvas) {
    const auto slash = canvas.find_last_of('/');
    return slash == std::string::npos ? canvas : canvas.substr(slash + 1);
}
inline bool isMixer(const std::string& type) { return type.find("Mixer") != std::string::npos; }
inline bool isOutput(const std::string& type) { return type == "SC_Output"; }
inline bool noteInput(const std::string& port) {
    std::string p = port;
    for(auto& c : p) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return p == "gate" || p == "pitch" || p == "trigger" || p == "trigger_gate" || p == "trigger/gate" || starts(p, "trig/gate") || p == "levels" ||
           p == "notes" || p == "velocity";
}

// What a node is, with the settings that say whether it repeats.
inline std::string label(const Node& node) {
    std::string text = node.name;
    std::string details;
    for(const auto& [key, value] : node.info) {
        if(key == "Name" && !starts(typeOf(node.name), "Portal") && !starts(typeOf(node.name), "Router")) continue;
        details += (details.empty() ? "" : ", ") + key + " " + value;
    }
    return details.empty() ? text : text + " (" + details + ")";
}

// The sources of an input, each a chain back through portals and macro pins
// until a node that makes values (depth-limited; a visited set stops loops).
inline void upstream(const Graph& graph, const std::string& canvas, const std::string& node, const std::string& port, int depth,
                     std::set<std::string>& visited, std::vector<std::string>& out, const std::string& trail = std::string()) {
    if(depth > 8) { if(!trail.empty()) out.push_back(trail + " <- ..."); return; }
    bool any = false;
    for(const auto& cable : graph.cables) {
        if(cable.canvas != canvas || cable.to != node || (!port.empty() && cable.toPort != port)) continue;
        any = true;
        const std::string key = canvas + "::" + cable.from + "." + cable.fromPort;
        if(!visited.insert(key).second) continue;
        const auto* source = graph.find(canvas, cable.from);
        const std::string type = typeOf(cable.from);
        const std::string here = (trail.empty() ? "" : trail + " <- ") + (source != nullptr ? label(*source) : cable.from);
        if(starts(type, "Portal")) {
            // A portal that only sends here: the portal of the same name that is fed (anywhere in the patch).
            bool fed = false;
            for(const auto& c : graph.cables) fed |= c.canvas == canvas && c.to == cable.from;
            if(fed) { upstream(graph, canvas, cable.from, "", depth + 1, visited, out, here); continue; }
            const std::string name = source != nullptr && source->info.count("Name") ? source->info.at("Name") : std::string();
            bool found = false;
            for(const auto& other : graph.nodes) {
                if(!starts(typeOf(other.name), "Portal") || !other.info.count("Name") || other.info.at("Name") != name) continue;
                if(other.canvas == canvas && other.name == cable.from) continue;
                bool otherFed = false;
                for(const auto& c : graph.cables) otherFed |= c.canvas == other.canvas && c.to == other.name;
                if(!otherFed) continue;
                found = true;
                upstream(graph, other.canvas, other.name, "", depth + 1, visited, out, (trail.empty() ? "" : trail + " <- ") + "portal \"" + name + "\"");
            }
            if(!found) out.push_back(here + " (a constant)");
        } else if(starts(type, "Macro")) {
            // A macro's output pin: the router of that name inside it.
            const std::string inner = canvas.empty() ? cable.from : canvas + "/" + cable.from;
            bool found = false;
            for(const auto& other : graph.nodes) {
                if(other.canvas != inner || !starts(typeOf(other.name), "Router") || !other.info.count("Name") || other.info.at("Name") != cable.fromPort) continue;
                found = true;
                upstream(graph, inner, other.name, "", depth + 1, visited, out, (trail.empty() ? "" : trail + " <- ") + cable.from + "." + cable.fromPort);
            }
            if(!found) out.push_back(here);
        } else if(starts(type, "Router")) {
            // Inside a macro, a router with no cable into it is the macro's input pin: what feeds that pin outside.
            bool fed = false;
            for(const auto& c : graph.cables) fed |= c.canvas == canvas && c.to == cable.from;
            if(fed) { upstream(graph, canvas, cable.from, "", depth + 1, visited, out, trail); continue; }
            const std::string pin = source != nullptr && source->info.count("Name") ? source->info.at("Name") : std::string();
            if(canvas.empty() || pin.empty()) { out.push_back(here + " (set by hand)"); continue; }
            const size_t before = out.size();
            upstream(graph, parentCanvas(canvas), lastOf(canvas), pin, depth + 1, visited, out, trail);
            if(out.size() == before) out.push_back((trail.empty() ? "" : trail + " <- ") + "pin \"" + pin + "\" (set by hand)");
        } else {
            // A node that makes or shapes values: named, then what feeds it, a little way back.
            const size_t before = out.size();
            if(depth < 3) upstream(graph, canvas, cable.from, "", depth + 1, visited, out, here);
            if(out.size() == before) out.push_back(here);
        }
    }
    if(!any && !trail.empty()) out.push_back(trail);
}

// Where a node's audio goes: the nodes after it up to a mixer or an output.
inline std::string downstream(const Graph& graph, std::string canvas, std::string node) {
    std::string path;
    std::set<std::string> seen;
    for(int step = 0; step < 16; ++step) {
        const Cable* next = nullptr;
        for(const auto& cable : graph.cables) {
            if(cable.canvas != canvas || cable.from != node) continue;
            std::string port = cable.fromPort;
            for(auto& c : port) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            // (An audio out: "Out", "Out S1", "ScBus", a macro's "Out" pin.)
            const bool audio = starts(port, "out") || port == "scbus" || starts(typeOf(cable.to), "Router_ScBus") || starts(typeOf(cable.to), "Portal_ScBus");
            if(!audio) continue;
            if(next == nullptr || isMixer(typeOf(cable.to)) || isOutput(typeOf(cable.to))) next = &cable;
        }
        if(next == nullptr) {
            // The canvas's audio output router: on from the macro node outside.
            const auto* here = graph.find(canvas, node);
            if(!canvas.empty() && here != nullptr && starts(typeOf(node), "Router_ScBus") && here->info.count("Name")) {
                bool found = false;
                for(const auto& cable : graph.cables)
                    if(cable.canvas == parentCanvas(canvas) && cable.from == lastOf(canvas) && cable.fromPort == here->info.at("Name")) found = true;
                if(found) { const std::string pin = here->info.at("Name"); node = lastOf(canvas); canvas = parentCanvas(canvas);
                            // (continue from the macro node, through that pin)
                            const Cable* out = nullptr;
                            for(const auto& cable : graph.cables) if(cable.canvas == canvas && cable.from == node && cable.fromPort == pin) out = &cable;
                            if(out == nullptr) break;
                            next = out; }
            }
            if(next == nullptr) { path += (path.empty() ? "" : " -> ") + std::string("nothing (its audio reaches no mixer or output)"); break; }
        }
        const std::string type = typeOf(next->to);
        if(!seen.insert(next->canvas + "::" + next->to).second) break;
        if(isMixer(type)) { path += (path.empty() ? "" : " -> ") + next->to + " input \"" + next->toPort + "\""; break; }
        if(isOutput(type)) { path += (path.empty() ? "" : " -> ") + next->to + " (straight to the output, no mixer)"; break; }
        if(!starts(type, "Router") && !starts(type, "Portal")) path += (path.empty() ? "" : " -> ") + next->to;
        canvas = next->canvas;
        node = next->to;
    }
    return path;
}

// The patch as text.
inline std::string describe(const Graph& graph) {
    std::ostringstream out;
    out << "PATCH SURVEY" << (graph.preset.empty() ? std::string() : " of \"" + graph.preset + "\"") << ": " << graph.nodes.size() << " nodes, "
        << graph.cables.size() << " cables; the timeline has " << graph.timelineTracks << " track" << (graph.timelineTracks == 1 ? "" : "s") << ".\n";
    // Mixers and outputs.
    std::string mixers, outputs;
    int proMixers = 0, otherMixers = 0;
    for(const auto& node : graph.nodes) {
        const auto type = typeOf(node.name);
        if(isMixer(type) && starts(type, "SC_")) {
            int inputs = 0;
            for(const auto& cable : graph.cables) if(cable.canvas == node.canvas && cable.to == node.name) ++inputs;
            mixers += " " + node.name + (node.canvas.empty() ? "" : " in " + node.canvas) + " (" + std::to_string(inputs) + " inputs cabled);";
            (type == "SC_Mixer_Pro" ? proMixers : otherMixers)++;
        }
        if(isOutput(type)) outputs += " " + node.name + ";";
    }
    out << "Mixers:" << (mixers.empty() ? " none" : mixers) << "  Outputs:" << (outputs.empty() ? " none" : outputs) << "\n";
    if(otherMixers > 0)
        out << "  (" << otherMixers << " mixer" << (otherMixers == 1 ? " is" : "s are") << " not a Mixer Pro: tracks need Mixer Pro strips, so " <<
               (otherMixers == 1 ? "it has" : "they have") << " to be replaced strip by strip, by hand for now.)\n";
    for(const auto& node : graph.nodes)
        if(typeOf(node.name) == "Global_Pitch") out << "Global Pitch: " << label(node) << " (a scale applied to every pitch: carry it on the Harmony track instead)\n";
    // Sound sources.
    out << "SOUND SOURCES (what plays each, and where it goes)\n";
    int count = 0, tracked = 0;
    for(const auto& node : graph.nodes) {
        if(!node.instrument) continue;
        ++count;
        out << "- " << node.name << (node.canvas.empty() ? std::string() : " in " + node.canvas);
        const auto track = graph.tracks.find(node.canvas + "::" + node.name);
        if(track != graph.tracks.end()) { out << "  [track \"" << track->second << "\"]"; ++tracked; }
        else out << "  [not a track]";
        out << "\n";
        std::set<std::string> ports;
        for(const auto& cable : graph.cables) if(cable.canvas == node.canvas && cable.to == node.name && noteInput(cable.toPort)) ports.insert(cable.toPort);
        if(ports.empty()) out << "    played by: nothing cabled into its gate or pitch (the timeline, a keyboard, or it drones)\n";
        for(const auto& port : ports) {
            std::set<std::string> visited;
            std::vector<std::string> chains;
            upstream(graph, node.canvas, node.name, port, 0, visited, chains);
            out << "    " << port << " <- ";
            // (The ways into it, each cut to what fits a line: get_node has the rest.)
            for(size_t i = 0; i < chains.size() && i < 3; ++i) out << (i ? " | " : "") << (chains[i].size() > 170 ? chains[i].substr(0, 167) + "..." : chains[i]);
            if(chains.size() > 3) out << " | ... (" << chains.size() - 3 << " more)";
            out << "\n";
        }
        out << "    audio -> " << downstream(graph, node.canvas, node.name) << "\n";
    }
    if(count == 0) out << "  none found\n";
    else out << count << " sound source" << (count == 1 ? "" : "s") << ", " << tracked << " already " << (tracked == 1 ? "a track" : "tracks") << ".\n";
    return out.str();
}

// ---- From a preset folder (the tests; the live patch has its own filler) ----

inline std::string settingText(const nlohmann::json& value) {
    if(value.is_string()) return value.get<std::string>();
    std::string text = value.dump();
    return text.size() > 90 ? text.substr(0, 87) + "..." : text;
}
// The settings of a saved node worth showing.
inline void collectInfo(const nlohmann::json& saved, Node& node) {
    if(!saved.is_object()) return;
    for(const char* key : {"Name", "Seed", "MelSeed", "MutSeed", "CSV_Input", "Density", "Mutation", "Probabilistic", "Chance", "SlotData_0", "Scale", "Transpose"})
        if(saved.contains(key)) {
            const auto text = settingText(saved[key]);
            if(!text.empty() && text != "\"\"") node.info[key] = text;
        }
}
inline bool looksLikeInstrument(const Graph& graph, const Node& node) {
    const auto type = typeOf(node.name);
    if(!starts(type, "SC_") || isMixer(type) || isOutput(type)) return false;
    // (Sequencers and helpers that are SC nodes but make no sound of their own.)
    for(const char* no : {"SC_MetroBox", "SC_EuclideanBox", "SC_ArpeggiatorBox", "SC_ChordBox", "SC_HarmonyBox", "SC_RandomValues", "SC_Pitch", "SC_Chord",
                          "SC_Metro", "SC_LogicOps", "SC_Envelope", "SC_Arithmetic", "SC_transportPhasor", "SC_Buffer", "SC_Sig", "SC_ChannelDuplicator",
                          "SC_Spectrogram", "SC_Code", "SC_Radio"})
        if(starts(type, no)) return false;
    // (Audio cabled into it: an effect, whatever else it takes.)
    for(const auto& cable : graph.cables)
        if(cable.canvas == node.canvas && cable.to == node.name && (cable.toPort == "In" || starts(cable.toPort, "In ") || cable.toPort == "Input")) return false;
    for(const char* effect : {"SC_EchoBox", "SC_GrainFxBox", "SC_SpectralFilterBox", "SC_AnimaBox"})
        if(starts(type, effect)) return false;
    for(const auto& cable : graph.cables)
        if(cable.canvas == node.canvas && cable.to == node.name && noteInput(cable.toPort)) return true;
    return type.size() > 3 && type.compare(type.size() - 3, 3, "Box") == 0;
}
inline void loadFolder(const std::string& folder, const std::string& canvas, Graph& graph) {
    namespace fs = std::filesystem;
    std::error_code error;
    for(fs::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
        const auto file = it->path();
        const std::string stem = file.stem().string();
        if(it->is_directory(error)) {
            if(starts(stem, "Macro_")) loadFolder(file.string(), canvas.empty() ? stem : canvas + "/" + stem, graph);
            continue;
        }
        if(file.extension() != ".json") continue;
        std::ifstream in(file);
        const auto json = nlohmann::json::parse(in, nullptr, false);
        if(json.is_discarded()) continue;
        if(stem == "connections") {
            if(!json.is_object()) continue;
            for(auto from = json.begin(); from != json.end(); ++from)
                if(from.value().is_object())
                    for(auto port = from.value().begin(); port != from.value().end(); ++port)
                        if(port.value().is_object())
                            for(auto to = port.value().begin(); to != port.value().end(); ++to)
                                if(to.value().is_object())
                                    for(auto toPort = to.value().begin(); toPort != to.value().end(); ++toPort)
                                        graph.cables.push_back({canvas, from.key(), port.key(), to.key(), toPort.key()});
            continue;
        }
        // A node file: "<Type>_<n>.json".
        const auto underscore = stem.find_last_of('_');
        if(underscore == std::string::npos || underscore + 1 >= stem.size() ||
           !std::all_of(stem.begin() + static_cast<long>(underscore) + 1, stem.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); })) continue;
        Node node;
        node.canvas = canvas;
        node.name = stem;
        collectInfo(json, node);
        if(starts(stem, "Macro_") && json.is_object() && json.contains("Local_Name") && json["Local_Name"].is_string() && !json["Local_Name"].get<std::string>().empty())
            node.info["called"] = json["Local_Name"].get<std::string>();
        graph.nodes.push_back(std::move(node));
    }
}
inline Graph fromPresetFolder(const std::string& folder) {
    Graph graph;
    graph.preset = std::filesystem::path(folder).filename().string();
    loadFolder(folder, "", graph);
    std::sort(graph.nodes.begin(), graph.nodes.end(), [](const Node& a, const Node& b) { return a.canvas != b.canvas ? a.canvas < b.canvas : a.name < b.name; });
    for(auto& node : graph.nodes) node.instrument = looksLikeInstrument(graph, node);
    std::ifstream in((std::filesystem::path(folder) / "timeline.json").string());
    const auto timeline = nlohmann::json::parse(in, nullptr, false);
    if(timeline.is_object() && timeline.contains("timelines") && timeline["timelines"].is_array())
        for(const auto& t : timeline["timelines"])
            if(t.contains("tracks") && t["tracks"].is_array())
                for(const auto& track : t["tracks"]) {
                    ++graph.timelineTracks;
                    const auto source = track.value("channelSource", std::string());
                    if(source.empty()) continue;
                    // ("Macro 1 / Macro 3" as saved -> "Macro_1/Macro_3" as folders are named.)
                    std::string canvas = track.value("channelCanvas", std::string());
                    std::string key;
                    for(size_t i = 0; i < canvas.size(); ++i) {
                        if(canvas.compare(i, 3, " / ") == 0) { key += '/'; i += 2; }
                        else key += canvas[i] == ' ' ? '_' : canvas[i];
                    }
                    graph.tracks[key + "::" + source] = track.value("name", std::string());
                }
    return graph;
}

}  // namespace survey
}  // namespace ofxOceanodeTimelineAssistant
