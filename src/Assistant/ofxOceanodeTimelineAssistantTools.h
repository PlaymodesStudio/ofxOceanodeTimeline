//
//  ofxOceanodeTimelineAssistantTools.h
//  ofxOceanodeTimeline
//
//  The assistant's read tools against the live patch (phase 1: read and
//  explain, nothing is changed): get_state, get_track, get_node,
//  list_library. Their definitions (strict JSON schemas) and the code that
//  runs them on the main thread. Every result is text in musical units.
//  Header only; included by the assistant's panel.
//

#pragma once

#include "ofxOceanodeTimelineAssistantState.h"
#include "ofxOceanodeTimelineAssistantProvider.h"
#include "ofxOceanodeTimelineAssistantLibrary.h"
#include "ofxOceanodeTimelineAssistantSelection.h"
#include "../Timeline/ofxOceanodeTimeline.h"
#include "../Timeline/ofxOceanodeTimelineAudioGraph.h"
#include "ofxOceanodeContainer.h"
#include "ofxOceanodeNodeMacro.h"
#include "ofxOceanodeNode.h"
#include <nlohmann/json.hpp>
#include <set>
#include <type_traits>

namespace ofxOceanodeTimelineAssistant {


// The tools, as the API takes them: strict schemas (every property required,
// no others), inputs streamed as they are written.
inline nlohmann::json toolDefinitions() {
    using Json = nlohmann::json;
    auto tool = [](const std::string& name, const std::string& description, Json properties) {
        Json required = Json::array();
        for(auto it = properties.begin(); it != properties.end(); ++it) required.push_back(it.key());
        return Json{{"name", name}, {"description", description}, {"strict", true}, {"eager_input_streaming", true},
                    {"input_schema", {{"type", "object"}, {"properties", properties}, {"required", required}, {"additionalProperties", false}}}};
    };
    Json tools = Json::array();
    tools.push_back(tool("get_state",
        "Read the song on the timeline. scope \"song\": the whole song, compact (tempo, harmony, every track with its "
        "clips, drum rows as steps grouped by bar, note patterns, Mute/FX tracks, the mixer). scope \"bars 5-8\" (or "
        "\"bar 3\"): every track's notes and hits bar by bar in that range, with the chords there. scope \"selection\": "
        "the tracks and clips the user selected, in full.",
        {{"scope", {{"type", "string"}, {"description", "\"song\", \"bars A-B\", \"bar N\" or \"selection\""}}}}));
    tools.push_back(tool("get_track",
        "One track in full: every clip, every note bar by bar (beat in bar, MIDI name, length), every drum hit with "
        "velocity, probability, pitch and decay, and the parameters it drives.",
        {{"track", {{"type", "string"}, {"description", "Track name (any case), id, or 1-based position"}}},
         {"bars", {{"type", "string"}, {"description", "\"\" for the whole song, or \"5-8\" / \"3\""}}}}));
    tools.push_back(tool("get_node",
        "A node's controls with their values and ranges: the instrument of a track and the effects after it (give "
        "the track's name), or any node by name (\"SC_analogBox_1\", optionally \"Macro 1 / Macro 3::SC_analogBox_1\"). "
        "Also the mixer: node \"mixer\".",
        {{"node", {{"type", "string"}, {"description", "Track name, node name, canvas::node, or \"mixer\""}}}}));
    tools.push_back(tool("list_library",
        "What can be used: \"samples\" searches the sample libraries by words in the path (best libraries first), "
        "\"instruments\" and \"effects\" list the node types a track can be made of, \"notes\" lists the knowledge "
        "files loaded.",
        {{"kind", {{"type", "string"}, {"enum", {"samples", "instruments", "effects", "notes"}}}},
         {"query", {{"type", "string"}, {"description", "Words to match (\"snare warm\", \"kick 808\"); \"\" lists all"}}}}));
    return tools;
}

// The live patch around one timeline.
struct LiveContext {
    ofxOceanodeTimelineManager* manager = nullptr;
    ofxOceanodeContainer* root = nullptr;
    ofxOceanodeTimelineRef ref;
    Selection selection;
    LibraryIndex* library = nullptr;
    std::vector<std::string> knowledgeFiles;
    // Tests: the mixer text, when there is no live patch to read it from.
    std::function<std::string()> mixerOverride;

    const ofxOceanodeTimelineSequence* sequence() const {
        return manager != nullptr ? manager->findTimeline(ref) : nullptr;
    }
    SongInfo songInfo() const {
        SongInfo info;
        const auto* seq = sequence();
        if(seq != nullptr && seq->play.free) info.bpm = seq->play.bpm;
        else if(root != nullptr) info.bpm = root->getTransportState().bpm;
        if(manager != nullptr) {
            info.numerator = manager->getTimeSignatureNumerator();
            info.denominator = manager->getTimeSignatureDenominator();
            info.gridBeats = manager->getMasterGridBeats() > 0.0 ? manager->getMasterGridBeats() : 0.25;
        }
        if(seq != nullptr && seq->play.free) {
            info.numerator = seq->play.timeSignatureNumerator;
            info.denominator = seq->play.timeSignatureDenominator;
        }
        return info;
    }

    // Every node of the patch, with its canvas path ("" the root).
    void forEachNode(const std::function<void(const std::string& canvas, ofxOceanodeNodeModel& model)>& visit) const {
        std::function<void(ofxOceanodeContainer&, const std::string&)> walk = [&](ofxOceanodeContainer& container, const std::string& path) {
            for(auto* node : container.getAllModules()) {
                auto& model = node->getNodeModel();
                visit(path, model);
                if(auto* macro = dynamic_cast<ofxOceanodeNodeMacro*>(&model))
                    if(auto inner = macro->getContainer())
                        walk(*inner, path.empty() ? model.getParameterGroup().getName() : path + " / " + model.getParameterGroup().getName());
            }
        };
        if(root != nullptr) walk(*root, "");
    }

    std::string nodeLabel(ofxOceanodeNodeModel& node) const {
        return node.nodeName() + " \"" + node.getParameterGroup().getName() + "\"";
    }

    // The track's instrument, its chain and strip, for the summary's track lines.
    std::string trackInstrument(const ofxOceanodeTimelineTrack& track) const {
        if(manager == nullptr) return "";
        auto* node = manager->channelNode(track);
        if(node == nullptr) return "";
        std::string text = node->nodeName() + " (" + node->getParameterGroup().getName() + ")";
        if(auto* audio = ofxOceanodeTimelineAudioGraph::provider()) {
            auto* source = audio->soundSource(*node);
            if(source != nullptr && source != node) text += " playing " + source->nodeName();
            const auto chain = audio->channelChain(source != nullptr ? *source : *node);
            std::string effects;
            for(size_t i = 1; i < chain.size(); ++i) effects += (effects.empty() ? "" : " -> ") + chain[i]->nodeName();
            if(!effects.empty()) text += " -> " + effects;
            const int strip = manager->channelStripOf(source != nullptr ? *source : *node);
            if(strip >= 0) text += " -> strip " + std::to_string(strip + 1);
        }
        return text;
    }

    // The mixers the song's channel tracks reach, each as the provider writes it.
    std::string mixerText() const {
        if(mixerOverride) return mixerOverride();
        auto* assistant = ofxOceanodeTimelineAssistantProviders::provider();
        auto* audio = ofxOceanodeTimelineAudioGraph::provider();
        const auto* seq = sequence();
        if(assistant == nullptr || manager == nullptr || seq == nullptr) return "";
        std::vector<std::pair<ofxOceanodeNodeModel*, std::map<int, std::string>>> mixers;
        for(const auto& track : seq->tracks) {
            auto* node = manager->channelNode(track);
            if(node == nullptr) continue;
            auto* source = audio != nullptr ? audio->soundSource(*node) : node;
            if(source == nullptr) source = node;
            auto* mixer = manager->channelMixerOf(*source);
            if(mixer == nullptr) continue;
            auto found = std::find_if(mixers.begin(), mixers.end(), [&](const auto& m) { return m.first == mixer; });
            if(found == mixers.end()) { mixers.push_back({mixer, {}}); found = mixers.end() - 1; }
            const int strip = manager->channelStripOf(*source);
            if(strip >= 0) found->second[strip] = track.name;
        }
        std::string text;
        for(auto& mixer : mixers) text += assistant->describeMixer(*mixer.first, mixer.second);
        return text;
    }

    Hooks hooks() const {
        Hooks h;
        h.trackInstrument = [this](const ofxOceanodeTimelineTrack& track) { return trackInstrument(track); };
        h.mixer = [this]() { return mixerText(); };
        return h;
    }
};

// A node parameter's ofParameter<T>: node parameters are Oceanode wrappers
// (ofxOceanodeParameter<T>) around it; a plain ofParameter is read too.
template<class T> ofParameter<T>* parameterAs(const std::shared_ptr<ofAbstractParameter>& parameter) {
    if(auto wrapped = std::dynamic_pointer_cast<ofxOceanodeParameter<T>>(parameter)) return &wrapped->getParameter();
    if(auto plain = std::dynamic_pointer_cast<ofParameter<T>>(parameter)) return plain.get();
    return nullptr;
}

// A node's parameters, generically: value, range, for every control a hand sets.
inline std::string genericNode(ofxOceanodeNodeModel& node, const std::string& canvas) {
    std::ostringstream out;
    out << "NODE " << node.nodeName() << " \"" << node.getParameterGroup().getName() << "\""
        << (canvas.empty() ? std::string() : " in " + canvas) << "\n";
    int listed = 0, skipped = 0;
    for(const auto& parameter : node.getParameterGroup()) {
        if(listed >= 120) { ++skipped; continue; }
        const std::string name = parameter->getName();
        std::vector<std::string> options;
        if(auto oceanode = std::dynamic_pointer_cast<ofxOceanodeAbstractParameter>(parameter)) options = oceanode->getDropdownOptions();
        if(auto* p = parameterAs<float>(parameter)) {
            out << "  " << name << " = " << num(p->get(), 4) << "  [" << num(p->getMin(), 4) << " .. " << num(p->getMax(), 4) << "]\n";
        } else if(auto* p = parameterAs<int>(parameter)) {
            out << "  " << name << " = " << p->get();
            if(!options.empty() && p->get() >= 0 && p->get() < static_cast<int>(options.size())) out << " (" << options[static_cast<size_t>(p->get())] << ")";
            out << "  [" << p->getMin() << " .. " << p->getMax() << "]\n";
        } else if(auto* p = parameterAs<bool>(parameter)) {
            out << "  " << name << " = " << (p->get() ? "on" : "off") << "\n";
        } else if(auto* p = parameterAs<std::string>(parameter)) {
            if(p->get().size() > 120) out << "  " << name << " = (text, " << p->get().size() << " chars)\n";
            else out << "  " << name << " = \"" << p->get() << "\"\n";
        } else if(auto* p = parameterAs<std::vector<float>>(parameter)) {
            const auto& v = p->get();
            out << "  " << name << " = ";
            // (In full up to 64 values: a step pattern or a note list is read from here.)
            if(v.size() <= 64) { out << "["; for(size_t i = 0; i < v.size(); ++i) out << (i ? ", " : "") << num(v[i], 3); out << "]"; }
            else {
                const auto [lo, hi] = std::minmax_element(v.begin(), v.end());
                out << v.size() << " values, " << num(*lo, 3) << " .. " << num(*hi, 3);
            }
            const auto& mn = p->getMin(); const auto& mx = p->getMax();
            if(!mn.empty() && !mx.empty()) out << "  [" << num(mn.front(), 3) << " .. " << num(mx.front(), 3) << "]";
            out << "\n";
        } else if(auto* p = parameterAs<std::vector<int>>(parameter)) {
            out << "  " << name << " = " << p->get().size() << " ints\n";
        } else {
            continue;   // audio ports, buttons, groups: not values
        }
        ++listed;
    }
    if(skipped) out << "  (" << skipped << " more not listed)\n";
    return out.str();
}

inline std::string describeNodeText(ofxOceanodeNodeModel& node, const std::string& canvas) {
    std::string text = genericNode(node, canvas);
    if(auto* assistant = ofxOceanodeTimelineAssistantProviders::provider()) text += assistant->describeNode(node);
    return text;
}

// Runs one tool. isError: the input could not be served (the message says why,
// for the model to try again differently).
inline std::string runTool(const std::string& name, const nlohmann::json& input, const LiveContext& context, bool& isError) {
    isError = false;
    auto str = [&](const char* key) {
        return input.is_object() && input.contains(key) && input[key].is_string() ? input[key].get<std::string>() : std::string();
    };
    auto fail = [&](const std::string& why) { isError = true; return why; };
    const auto* sequence = context.sequence();
    const auto info = context.songInfo();
    const auto hooks = context.hooks();

    if(name == "get_state") {
        if(sequence == nullptr) return fail("No timeline is open.");
        const auto scope = lowerCopy(str("scope"));
        if(scope.empty() || scope == "song" || scope == "all") return songSummary(*sequence, info, hooks);
        if(scope == "selection") {
            const auto& selection = context.selection;
            if(!selection.valid || (selection.trackIds.empty() && selection.clips.empty()))
                return "Nothing is selected in the timeline. (Use scope \"song\" or \"bars A-B\".)";
            std::set<std::string> tracks = selection.trackIds;
            double from = 1e18, to = -1e18;
            for(const auto& [trackId, clipId] : selection.clips) {
                tracks.insert(trackId);
                if(const auto* clip = sequence->findClip(trackId, clipId)) {
                    from = std::min(from, clip->startBeat);
                    to = std::max(to, clip->startBeat + clip->durationBeats);
                }
            }
            if(to < from) { from = 0.0; to = songEnd(*sequence, info); }
            std::string out = "SELECTION: beats " + num(from) + "-" + num(to) + "\n";
            for(const auto& id : tracks)
                if(const auto* track = sequence->findTrack(id)) out += trackDetail(*sequence, *track, info, from, to, hooks);
            return out;
        }
        double from = 0.0, to = 0.0;
        if(!parseBars(scope, info, songEnd(*sequence, info), from, to))
            return fail("Unknown scope \"" + str("scope") + "\": use \"song\", \"bars 5-8\", \"bar 3\" or \"selection\".");
        return barsDetail(*sequence, info, from, to, hooks);
    }

    if(name == "get_track") {
        if(sequence == nullptr) return fail("No timeline is open.");
        const auto* track = findTrack(*sequence, str("track"));
        if(track == nullptr) {
            std::string names;
            for(const auto& t : sequence->tracks) names += (names.empty() ? "" : ", ") + t.name;
            return fail("No track \"" + str("track") + "\". Tracks: " + names);
        }
        double from = 0.0, to = 0.0;
        if(!parseBars(str("bars"), info, songEnd(*sequence, info), from, to)) return fail("Unreadable bars \"" + str("bars") + "\".");
        return trackDetail(*sequence, *track, info, from, to, hooks);
    }

    if(name == "get_node") {
        const auto query = str("node");
        if(lowerCopy(query) == "mixer") {
            const auto text = context.mixerText();
            return text.empty() ? fail("No mixer is reached by the song's tracks.") : text;
        }
        // A track: its instrument and the effects after it.
        if(sequence != nullptr && context.manager != nullptr)
            if(const auto* track = findTrack(*sequence, query))
                if(auto* node = context.manager->channelNode(*track)) {
                    std::string out = "TRACK " + track->name + "\n";
                    auto* audio = ofxOceanodeTimelineAudioGraph::provider();
                    auto* source = audio != nullptr ? audio->soundSource(*node) : node;
                    std::vector<ofxOceanodeNodeModel*> chain{node};
                    if(audio != nullptr && source != nullptr) {
                        if(source != node) chain.push_back(source);
                        for(auto* effect : audio->channelChain(*source)) if(effect != source && effect != node) chain.push_back(effect);
                    }
                    for(auto* model : chain) out += describeNodeText(*model, model->getParents());
                    return out;
                }
        // A node by name, or canvas::name.
        std::string canvas, nodeName = query;
        const auto sep = query.find("::");
        if(sep != std::string::npos) { canvas = query.substr(0, sep); nodeName = query.substr(sep + 2); }
        std::string found, candidates;
        int count = 0;
        context.forEachNode([&](const std::string& path, ofxOceanodeNodeModel& model) {
            const auto label = model.getParameterGroup().getName();
            if(count < 60) candidates += (candidates.empty() ? "" : ", ") + (path.empty() ? label : path + "::" + label);
            ++count;
            if(!found.empty()) return;
            if(lowerCopy(label) != lowerCopy(nodeName) && lowerCopy(model.nodeName()) != lowerCopy(nodeName)) return;
            if(!canvas.empty() && lowerCopy(path) != lowerCopy(canvas)) return;
            found = describeNodeText(model, path);
        });
        if(!found.empty()) return found;
        return fail("No node \"" + query + "\". Nodes: " + candidates + (count > 60 ? ", ..." : ""));
    }

    if(name == "list_library") {
        const auto kind = str("kind");
        const auto query = str("query");
        if(kind == "samples") {
            if(context.library == nullptr) return fail("No sample library.");
            if(!context.library->isReady()) return "The sample library is still being indexed; try again in a few seconds.";
            size_t total = 0;
            const auto hits = context.library->search(query, 40, total);
            std::string out = "SAMPLES matching \"" + query + "\": " + std::to_string(total) + (total > hits.size() ? " (first " + std::to_string(hits.size()) + ")" : "") + "\n";
            for(const auto& hit : hits) out += "  " + hit.label + "/" + hit.relative + "\n";
            return out;
        }
        if(kind == "instruments" || kind == "effects") {
            auto* audio = ofxOceanodeTimelineAudioGraph::provider();
            if(audio == nullptr || context.root == nullptr) return fail("No audio engine in this build.");
            const bool effects = kind == "effects";
            const auto words = lowerCopy(query);
            std::string out = std::string(effects ? "EFFECTS" : "INSTRUMENTS") + " (category: name)\n";
            int listed = 0;
            for(const auto& model : audio->audioModels(*context.root)) {
                const bool isEffect = model.role == ofxOceanodeTimelineAudioModel::Role::Effect;
                if(isEffect != effects) continue;
                const auto line = (model.category.empty() ? std::string() : model.category + ": ") + model.label +
                                  (model.role == ofxOceanodeTimelineAudioModel::Role::Drum ? " (drum)" : "");
                if(!words.empty() && lowerCopy(line + " " + model.name).find(words) == std::string::npos) continue;
                if(++listed > 150) { out += "  ...\n"; break; }
                out += "  " + line + "\n";
            }
            return out;
        }
        if(kind == "notes") {
            std::string out = "KNOWLEDGE FILES (already in your instructions):\n";
            for(const auto& file : context.knowledgeFiles) out += "  " + file + "\n";
            return out;
        }
        return fail("Unknown kind \"" + kind + "\".");
    }
    return fail("Unknown tool " + name + ".");
}

}  // namespace ofxOceanodeTimelineAssistant
