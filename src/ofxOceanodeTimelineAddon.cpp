#include "Nodes/ofxOceanodeNodeMacro.h"
#include "ofxOceanodeTimeline.h"
#include "ofxOceanode.h"
#include "ofxOceanodeShared.h"
#include "ofxOceanodeTimelineController.h"
#include "Assistant/ofxOceanodeTimelineAssistantController.h"
#include "lfoTrack.h"
#include "timelineTransport.h"
#include "timelineHarmony.h"
#include "Controls/ofxOceanodeTimelineWalkTab.h"
#include "Controls/ofxOceanodeTimelineRandomTab.h"
#include "imgui.h"
#include <algorithm>
#include <functional>
#include <stdexcept>

namespace {
class TimelineExtension : public ofxOceanodeAutomationExtension {
public:
    explicit TimelineExtension(ofxOceanodeContainer* owner) : host(owner), manager(owner), initialEditState(manager.presetEditState()) {}
    ofJson presetEditState() const override {
        auto state = manager.presetEditState();
        return state == initialEditState ? ofJson() : state;
    }
    ofxOceanodeContainer* host;
    ofxOceanodeTimelineManager manager;
    ofJson initialEditState;
    void clear() override { manager.clear(); }
    void beginParameterCache() override {
        // Patch changes the timeline asked for, before this pass reads it.
        manager.serviceChannelRequests();
        manager.beginParameterCache();
    }
    void evaluateAutomation() override { manager.evaluateAutomation(); }
    void applyAutomation() override { manager.applyAutomation(); }
    void endParameterCache() override { manager.endParameterCache(); }
    void draw() override { manager.drawMorphEngines(); }
    void forEachClockedGuest(const std::function<void(ofxOceanodeContainer&)>& visit) override { manager.forEachMorphGraph(visit); }
    std::vector<std::string> unsavedExternalWork() override { return manager.morphUnsavedSources(); }
    bool saveExternalWork(std::string& error) override { return manager.saveMorphUnsavedSources(error); }
    bool loadPreset(const std::string& path) override { return manager.loadPreset(path); }
    bool savePreset(const std::string& path) const override { return manager.savePreset(path); }
    bool getPlayOnPresetLoad() const override { return manager.getPlayOnPresetLoad(); }
    bool isBpmAutomationEnabled() const override { return manager.isBpmAutomationEnabled(); }
    bool preservesSecondsOnBpmChange() const override { return manager.getTimebase() == ofxOceanodeTimelineTimebase::Time; }
    void retimeForBpmChange(double before, double after) override { manager.retimeForBpmChange(before, after); }
    double getBeatsPerBar() const override { return manager.getBeatsPerBar(); }
    bool didLoopWrapThisFrame() const override { return manager.didLoopWrapThisFrame(); }
    bool getParameterTrackColor(const ofxOceanodeAbstractParameter& p, ofColor& color) const override {
        return manager.getParameterTrackColor(p, color);
    }
    void collectBoundParameters(std::unordered_set<ofxOceanodeAbstractParameter*>& result) const override {
        manager.collectBoundParameters(result);
    }
    void collectStateDrivenParameters(std::unordered_set<ofxOceanodeAbstractParameter*>& result) const override {
        manager.collectGlobalDrivenParameters(result);
    }
    void retargetParameterPaths(const std::map<std::string, std::string>& oldToNew) override {
        manager.retargetAllParameterPaths(oldToNew);
    }
    ofJson encapsulateParameters(ofxOceanodeContainer& canvas, ofxOceanodeContainer& macroContainer,
                                 const std::map<std::string, std::string>& oldToNew, bool moveIntoMacro) override {
        return manager.encapsulateParameters(canvas, macroContainer, oldToNew, moveIntoMacro);
    }
    void replayParameterMove(ofxOceanodeContainer& canvas, ofxOceanodeContainer* macroContainer,
                             const std::map<std::string, std::string>& oldToNew, const ofJson& record,
                             bool backwards) override {
        manager.replayParameterMove(canvas, macroContainer, oldToNew, record, backwards);
    }
    void loadMacroPreset(ofxOceanodeContainer& macroContainer, const std::string& folder) override {
        manager.loadMacroSequence(macroContainer, folder);
    }
    void prepareMacroPreset(const std::string& folder) override {
        manager.prepareMacroSequence(folder);
    }
    std::vector<CanvasTimeline> canvasTimelines(const ofxOceanodeContainer& canvas) override {
        std::vector<CanvasTimeline> result;
        const auto& windows = manager.getTimelineWindows();
        for(const auto& listed : manager.timelinesOfCanvas(canvas.getCanvasID())) {
            const auto ref = ofxOceanodeTimelineManager::normalizedRef(listed);
            if(!manager.timelineExists(ref)) continue;
            const bool open = std::any_of(windows.begin(), windows.end(), [&](const auto& window) {
                return ofxOceanodeTimelineManager::normalizedRef(window.ref) == ref;
            });
            result.push_back({ref.canvas, ref.timeline, manager.timelineName(ref), open});
        }
        return result;
    }
    void setTimelineWindowOpen(const std::string& canvas, const std::string& timeline, bool open,
                               const std::string& label) override {
        manager.setHostedTimelineWindow({canvas, timeline}, open, label);
    }
    bool saveMacroPreset(const ofxOceanodeContainer& macroContainer, const std::string& folder) const override {
        return manager.saveMacroSequence(macroContainer, folder);
    }
    void saveClipboard(ofxOceanodeContainer& canvas, const std::vector<ofxOceanodeNode*>& nodes,
                       const std::string& folder) override {
        manager.saveClipboardAutomation(canvas, nodes, folder);
    }
    void clipboardPasted(ofxOceanodeContainer& canvas, const std::string& folder,
                         const std::map<std::string, std::string>& oldToNew) override {
        manager.offerClipboardAutomation(canvas, folder, oldToNew);
    }
    void removeParameterBindings(ofxOceanodeAbstractParameter& parameter) override {
        manager.removeBindingsOf(parameter);
    }
    void drawParameterMenu(ofxOceanodeAbstractParameter& absParam) override {
        if(manager.isStepLaneCompatible(absParam)){
            auto& timelineManager = manager;
            using TimelineRef = ofxOceanodeTimelineManager::TimelineRef;
            // The timelines this parameter can be added to: those of its own
            // canvas and of every canvas around it, from the root down (a
            // timeline drives what is inside its canvas).
            std::vector<std::pair<TimelineRef, ofxOceanodeContainer*>> eligible;
            std::vector<std::pair<std::string, ofxOceanodeContainer*>> eligibleCanvases;
            {
                std::vector<std::string> canvases{std::string()};
                const std::string own = absParam.getNodeModel() != nullptr ? absParam.getNodeModel()->getParents() : std::string();
                for(size_t at = own.find(" / "); ; at = own.find(" / ", at + 3)) {
                    const std::string prefix = at == std::string::npos ? own : own.substr(0, at);
                    if(!prefix.empty() && prefix != "Canvas" && prefix != "0" &&
                       std::find(canvases.begin(), canvases.end(), prefix) == canvases.end())
                        canvases.push_back(prefix);
                    if(at == std::string::npos) break;
                }
                for(const auto& canvas : canvases) {
                    auto* canvasContainer = timelineManager.canvasContainer(canvas);
                    if(canvasContainer == nullptr) continue;
                    eligibleCanvases.push_back({canvas, canvasContainer});
                    // A canvas with no timeline is offered too: a New
                    // Timeline entry that makes its first one.
                    auto refs = timelineManager.timelinesOfCanvas(canvas);
                    if(refs.empty()) refs.push_back(TimelineRef{canvas, std::string()});
                    for(const auto& ref : refs)
                        eligible.push_back({ref, canvasContainer});
                }
            }
            // The path a timeline of that canvas saves for this parameter.
            auto pathFor = [&](ofxOceanodeContainer* canvas) {
                return canvas == host ? host->getTimelineParameterPath(absParam)
                    : ofxOceanodeTimelineAliases::toSaved(canvas->getCanvasID(), host->getTimelineParameterPath(absParam, *canvas));
            };
            // A new clip driving it on a track of that timeline (a new track
            // when trackId is empty), a new lane in one of the track's clips,
            // or one more target of a lane, set up in the editor's dialog.
            using Kind = ofxOceanodeTimelineManager::ParameterClipRequest::Kind;
            auto requestClip = [&](const TimelineRef& ref, ofxOceanodeContainer* canvas, const std::string& trackId,
                                   Kind kind = Kind::Clip) {
                timelineManager.requestParameterClip({ref, trackId, pathFor(canvas), kind});
            };
            auto timelineHeading = [&](const TimelineRef& ref) {
                const bool root = ref.canvas.empty() || ref.canvas == "Canvas" || ref.canvas == "0";
                return (root ? std::string() : ref.canvas + " > ") + timelineManager.timelineName(ref);
            };
            // A new timeline (on the parameter's canvas or one around it), with
            // the parameter on a first track: named, coloured and placed in
            // the New Timeline dialog, then shown in the editor.
            auto requestNewTimeline = [&](const std::string& owner) {
                ofxOceanodeTimelineManager::NewTimelineRequest request;
                for(const auto& entry : eligibleCanvases) request.canvases.push_back(entry.first);
                request.canvas = owner;
                request.parameter = &absParam;
                timelineManager.requestNewTimeline(request);
            };
            if(ImGui::BeginMenu("Add to Timeline")){
                // Every timeline it can join, each with its tracks under it
                // (New Track... first), in one list.
                for(const auto& [ref, canvas] : eligible) {
                    ImGui::PushID(ofxOceanodeTimelineManager::timeSourceId(ref).c_str());
                    if(!timelineManager.timelineExists(ref)) {
                        // A macro with no timeline yet: its own is made in the New
                        // Timeline dialog (name, colour, owner), this parameter on it.
                        const bool root = ref.canvas.empty() || ref.canvas == "Canvas" || ref.canvas == "0";
                        if(ImGui::Selectable(((root ? std::string("Main canvas") : ref.canvas) + " > New Timeline...").c_str()))
                            requestNewTimeline(ref.canvas);
                        if(ImGui::IsItemHovered())
                            ImGui::SetTooltip(root ? "The main canvas has no timeline: make one for this parameter.\nIts track, clip and lane are asked next."
                                                   : "This macro has no timeline: make one for this parameter.\nIts track, clip and lane are asked next.");
                        ImGui::PopID();
                        continue;
                    }
                    ImGui::TextDisabled("%s", timelineHeading(ref).c_str());
                    ImGui::Indent();
                    if(ImGui::Selectable("New Track...")) requestClip(ref, canvas, std::string());
                    if(ImGui::IsItemHovered()) ImGui::SetTooltip("A new track with a clip driving this parameter.");
                    if(auto* sequence = timelineManager.findTimeline(ref)) {
                        const std::string path = pathFor(canvas);
                        for(const auto& track : sequence->tracks) {
                            if(track.isWaveTrack || track.isGlobalTrack || track.isMarkerTrack || track.isFolder || track.isMacroTrack()) continue;
                            const bool bound = std::any_of(track.bindings.begin(), track.bindings.end(),
                                                           [&](const auto& binding) { return binding.parameterPath == path; });
                            // A track already driving it reads as such.
                            const std::string label = track.name + (bound ? "  (bound)" : "") + "##track" + track.id;
                            if(ImGui::BeginMenu(label.c_str())) {
                                const bool hasClip = !track.clips.empty();
                                const bool hasLane = std::any_of(track.clips.begin(), track.clips.end(),
                                                                 [](const auto& clip) { return !clip.lanes.empty(); });
                                if(ImGui::MenuItem("New Target...", nullptr, false, hasLane)) requestClip(ref, canvas, track.id, Kind::Target);
                                if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                                    ImGui::SetTooltip(hasLane ? "Make an existing lane of this track drive this parameter too."
                                                              : "This track has no lane to drive this parameter yet.");
                                if(ImGui::MenuItem("New Lane...", nullptr, false, hasClip)) requestClip(ref, canvas, track.id, Kind::Lane);
                                if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                                    ImGui::SetTooltip(hasClip ? "A new lane driving this parameter, in one of this track's clips."
                                                              : "This track has no clip to add a lane to yet.");
                                if(ImGui::MenuItem("New Clip...")) requestClip(ref, canvas, track.id);
                                if(ImGui::IsItemHovered()) ImGui::SetTooltip("A new clip on this track driving this parameter.");
                                ImGui::EndMenu();
                            }
                        }
                    }
                    ImGui::Unindent();
                    ImGui::PopID();
                }
                // One more timeline, on the parameter's own canvas (or, in the
                // dialog, one around it). Not when that canvas has none yet:
                // its first is already offered above, and this would be the
                // same entry twice.
                const std::string newTimelineCanvas = eligibleCanvases.empty() ? std::string() : eligibleCanvases.back().first;
                if(!timelineManager.timelinesOfCanvas(newTimelineCanvas).empty()) {
                    ImGui::Separator();
                    if(ImGui::Selectable("New Timeline...")) requestNewTimeline(newTimelineCanvas);
                    if(ImGui::IsItemHovered())
                        ImGui::SetTooltip("A new timeline for this parameter, on this canvas or one around it:\n"
                                          "its track, clip and lane are asked next.");
                }
                ImGui::EndMenu();
            }
            // Wherever it is bound, in any of those timelines.
            struct BoundLocation { TimelineRef ref; std::string trackId, label, bindingId; };
            std::vector<BoundLocation> boundLocations;
            for(const auto& [ref, canvas] : eligible) {
                auto* sequence = timelineManager.findTimeline(ref);
                if(sequence == nullptr) continue;
                const std::string path = pathFor(canvas);
                for(const auto& track : sequence->tracks)
                    for(const auto& binding : track.bindings)
                        if(binding.parameterPath == path)
                            boundLocations.push_back({ref, track.id, timelineManager.timelineName(ref) + " > " + track.name, binding.id});
            }
            auto removeAt = [&](const BoundLocation& location) {
                if(auto* sequence = timelineManager.timelineFor(location.ref))
                    timelineManager.removeBinding(*sequence, location.trackId, location.bindingId);
            };
            if(boundLocations.size() == 1){
                if(ImGui::Selectable("Remove from Timeline")) removeAt(boundLocations.front());
            }else if(boundLocations.size() > 1 && ImGui::BeginMenu("Remove from Timeline")){
                for(const auto& location : boundLocations)
                    if(ImGui::MenuItem((location.label + "##remove" + location.bindingId +
                                        ofxOceanodeTimelineManager::timeSourceId(location.ref)).c_str())) removeAt(location);
                ImGui::EndMenu();
            }
            {
                // Pitch, gate and velocity as one piano-roll row; the
                // timeline shows a dialog to pick the other two (or the
                // whole instrument, when the node is one).
                const std::string valueType = absParam.valueType();
                ofxOceanodeTimelineInstrument instrument;
                const bool isInstrument = absParam.getNodeModel() != nullptr &&
                    absParam.getNodeModel()->getTimelineInstrument(instrument);
                if((isInstrument || valueType == typeid(float).name() || valueType == typeid(int).name() ||
                    valueType == typeid(bool).name() || valueType == typeid(std::vector<float>).name() ||
                    valueType == typeid(std::vector<int>).name()) &&
                   ImGui::Selectable("Add to Timeline as Piano Roll...")){
                    timelineManager.requestNoteGroupSetup(&absParam);
                }
            }
        }

    }
    // The canvas's right-click menu: a new timeline on that canvas (the
    // main one, or a macro's at any depth), opened in a window of its own.
    void drawCanvasMenu(ofxOceanodeContainer& canvas) override {
        const bool root = &canvas == host || &canvas == &host->getAutomationHost();
        const std::string canvasId = root ? std::string() : canvas.getCanvasID();
        ImGui::Separator();
        if(ImGui::Selectable("New Timeline")) {
            // Its name, colour and owner (this canvas preselected) in the New Timeline dialog.
            ofxOceanodeTimelineManager::NewTimelineRequest request;
            request.canvas = canvasId;
            manager.requestNewTimeline(request);
            ImGui::CloseCurrentPopup();
        }
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", root ? "A new timeline, on the main canvas or a macro's, in a window of its own."
                                         : "A new timeline, on this macro's canvas or another, in a window of its own.");
    }
    void drawNodeMenu(ofxOceanodeNodeModel& model) override {
        using TimelineRef = ofxOceanodeTimelineManager::TimelineRef;
        // The canvases a node's timeline tracks can go on: the root, then the
        // ones around the node, down to its own.
        auto canvasesAround = [&](const std::string& own) {
            std::vector<std::string> canvases{std::string()};
            for(size_t at = own.find(" / "); ; at = own.find(" / ", at + 3)) {
                const std::string prefix = at == std::string::npos ? own : own.substr(0, at);
                if(!prefix.empty() && prefix != "Canvas" && prefix != "0" &&
                   std::find(canvases.begin(), canvases.end(), prefix) == canvases.end())
                    canvases.push_back(prefix);
                if(at == std::string::npos) break;
            }
            return canvases;
        };
        auto timelineLabel = [&](const TimelineRef& ref) {
            const bool root = ref.canvas.empty() || ref.canvas == "Canvas" || ref.canvas == "0";
            return (root ? std::string() : ref.canvas + " > ") + manager.timelineName(ref);
        };
        auto newTimelineOn = [&](const std::string& canvas, ofxOceanodeAbstractParameter* parameter) {
            ofxOceanodeTimelineManager::NewTimelineRequest request;
            request.canvas = canvas;
            request.parameter = parameter;
            manager.requestNewTimeline(request);
            ImGui::CloseCurrentPopup();
        };
        // "Add to Timeline as Channel": a channel track playing an instrument
        // node (its graph and strip follow it), on one of the candidates.
        auto channelItem = [&](ofxOceanodeNodeModel& played, const std::string& label, const std::vector<TimelineRef>& candidates) {
            if(ofxOceanodeTimelineAudioGraph::provider() == nullptr || candidates.empty()) return;
            const bool reaches = manager.canAdoptChannel(played);
            const bool routable = !reaches && manager.canRouteChannel(played);
            auto adopt = [&](const TimelineRef& ref) {
                manager.requestAdoptChannel(ref, played, routable);   // (at the update: the canvas may be drawing its nodes)
                ImGui::CloseCurrentPopup();
            };
            const std::string adoptLabel = routable ? label + " (route to a Mixer Pro)" : label;
            ImGui::BeginDisabled(!reaches && !routable);
            if(candidates.size() == 1) {
                if(ImGui::Selectable(adoptLabel.c_str())) adopt(candidates.front());
            } else if(ImGui::BeginMenu(adoptLabel.c_str())) {
                for(const auto& ref : candidates)
                    if(ImGui::MenuItem((timelineLabel(ref) + "##channel" + ofxOceanodeTimelineManager::timeSourceId(ref)).c_str())) adopt(ref);
                ImGui::EndMenu();
            }
            ImGui::EndDisabled();
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", reaches ? "A channel track playing it: its graph shows in the Track graph, its mixer strip follows the track."
                                  : routable ? "Its sound reaches no Mixer Pro strip yet: it gets a new strip on this canvas's Mixer Pro\n"
                                               "(one is made, with its output, if there is none), then a channel track plays it. One undo step."
                                             : "It has no audio output to route (or make a track with + Track > Instrument).");
        };
        // The timelines a node's tracks can go on: its canvas's and the ones around it.
        auto timelinesAround = [&](ofxOceanodeNodeModel& node) {
            std::vector<TimelineRef> candidates;
            for(const auto& canvas : canvasesAround(node.getParents()))
                for(const auto& ref : manager.timelinesOfCanvas(canvas)) candidates.push_back(ref);
            return candidates;
        };
        // A macro: its timelines (any number), each opened in the editor,
        // placed as clips, set free or followed by the nodes inside.
        if(auto* macro = dynamic_cast<ofxOceanodeNodeMacro*>(&model); macro != nullptr && macro->getContainer()){
            using ClockSource = ofxOceanodeTimelineManager::ClockSource;
            const std::string macroCanvas = manager.canvasIdOf(*macro->getContainer());
            const auto own = manager.timelinesOfCanvas(macroCanvas);
            ImGui::Separator();
            // One item acting on the macro's only timeline, a submenu over
            // several, or the way to make its first one.
            auto perTimeline = [&](const char* label, const char* tip, const std::function<bool(const TimelineRef&)>& enabled,
                                   const std::function<bool(const TimelineRef&)>& checked,
                                   const std::function<void(const TimelineRef&)>& act) {
                if(own.empty()) {
                    if(ImGui::MenuItem((std::string(label) + ": New Timeline...").c_str())) newTimelineOn(macroCanvas, nullptr);
                    if(ImGui::IsItemHovered()) ImGui::SetTooltip("This macro has no timeline: make one first.\n%s", tip);
                } else if(own.size() == 1) {
                    if(ImGui::MenuItem(label, nullptr, checked(own.front()), enabled(own.front()))) {
                        act(own.front());
                        ImGui::CloseCurrentPopup();
                    }
                    if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tip);
                } else if(ImGui::BeginMenu(label)) {
                    for(const auto& ref : own) {
                        const std::string item = manager.timelineName(ref) + "##" + ofxOceanodeTimelineManager::timeSourceId(ref);
                        if(ImGui::MenuItem(item.c_str(), nullptr, checked(ref), enabled(ref))) {
                            act(ref);
                            ImGui::CloseCurrentPopup();
                        }
                    }
                    ImGui::EndMenu();
                } else if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
            };
            auto always = [](const TimelineRef&) { return true; };
            auto never = [](const TimelineRef&) { return false; };
            perTimeline("Edit Timeline",
                        "Open this macro's timeline in its window (a new one when none shows it).\nIt is saved with the macro (copies of a library macro share it).",
                        always, never, [&](const TimelineRef& ref) { manager.requestTimelineScope(ref); });
            {
                // A clip of a timeline's Macro Morphing Track playing this
                // macro as a source: its saved folder (the one holding its
                // modules.json), loaded there as a graph of its own. Any
                // timeline that has such a track takes it.
                const char* tip = "Add this macro, as it was last saved, to the sources of a Macro Morphing Track:\n"
                                  "a clip after its last one, overlapping it.";
                std::string folder, why;
                if(!macro->isLocal()) {
                    folder = macro->getCurrentMacroPath();
                    if(folder.empty()) why = "This macro of the library has no folder: save it first.";
                } else {
                    // A local macro is saved with its preset, in a folder of
                    // its own there (inside the macro around it, when it
                    // has one): the folder it last saved to or loaded from.
                    folder = macro->getLocalPresetPath();
                    if(folder.empty()) why = "A local macro is saved with the preset: save the preset first.";
                }
                if(why.empty() && !ofFile::doesFileExist(folder + "/modules.json"))
                    why = macro->isLocal() ? "A local macro is saved with the preset: save the preset first."
                                           : "The macro's folder has no modules.json: save the macro first.";
                std::vector<TimelineRef> morphHosts;
                for(const auto& ref : manager.allTimelines())
                    if(auto* sequence = manager.timelineFor(ref))
                        if(manager.morphTrackOf(*sequence) != nullptr) morphHosts.push_back(ref);
                auto addSourceTo = [&](const TimelineRef& host) {
                    ImGui::CloseCurrentPopup();
                    auto* sequence = manager.timelineFor(host);
                    if(sequence == nullptr) return;
                    std::string error;
                    const std::string clipId = manager.addMorphSource(*sequence, ofFilePath::getAbsolutePath(folder), error);
                    if(clipId.empty()) {
                        // (No error: a node blocks the source, and its dialog is asking.)
                        // Shown by the timeline editor, as the track's own menu does.
                        if(!error.empty()) manager.reportMorphError(error);
                    } else manager.requestTimelineScope(host);
                };
                if(ImGui::BeginMenu("Add to Timeline Macro Morphing Track", why.empty() && !morphHosts.empty())) {
                    for(const auto& host : morphHosts) {
                        const std::string label = timelineLabel(host) + "##morphHost" + ofxOceanodeTimelineManager::timeSourceId(host);
                        if(ImGui::MenuItem(label.c_str())) addSourceTo(host);
                    }
                    ImGui::EndMenu();
                } else if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                    if(!why.empty()) ImGui::SetTooltip("%s", why.c_str());
                    else if(morphHosts.empty())
                        ImGui::SetTooltip("No timeline has a Macro Morphing Track: add one with + Track on a timeline's toolbar first.\n%s", tip);
                    else ImGui::SetTooltip("%s", tip);
                }
            }
            perTimeline("Free tempo for its timeline",
                        "The timeline gets its own transport: play, stop and seek it by itself,\n"
                        "at its own tempo, alongside the global transport. Nodes inside the macro\n"
                        "set to Auto follow it. Off: linked to the global transport.\n"
                        "(Greyed out: placed as clips in another timeline, it depends on that one.)",
                        [&](const TimelineRef& ref) { return manager.clockSourceOf(ref) != ClockSource::Dependent; },
                        [&](const TimelineRef& ref) { return manager.clockSourceOf(ref) == ClockSource::Free; },
                        [&](const TimelineRef& ref) { manager.setFree(ref, manager.clockSourceOf(ref) != ClockSource::Free); });
            perTimeline("Nodes inside follow its clips",
                        "Nodes inside set to Auto (Phasor, LFO Track, Beat Transport...) follow\n"
                        "the macro clip playing that timeline: its beat, restarting with each clip and\n"
                        "repeat, at its stretched tempo. One timeline of the macro at most. Off: they\n"
                        "follow the timeline around the macro. (Greyed out: a free timeline, followed anyway.)",
                        [&](const TimelineRef& ref) { return manager.clockSourceOf(ref) != ClockSource::Free; },
                        [&](const TimelineRef& ref) { return manager.nodesFollowClips(ref); },
                        [&](const TimelineRef& ref) { manager.setNodesFollowClips(ref, !manager.nodesFollowClips(ref)); });
            perTimeline("Open its timeline in a new window", "The timeline in a Timeline window of its own.",
                        always, never, [&](const TimelineRef& ref) { manager.openTimelineWindow(ref); });
            // The instruments inside it (at any depth) as channel tracks on a
            // timeline around the macro: a subgraph patched into a mixer by hand.
            std::vector<ofxOceanodeNodeModel*> played;
            std::function<void(ofxOceanodeContainer&)> collect = [&](ofxOceanodeContainer& container) {
                for(auto* node : container.getAllModules()) {
                    auto& inner = node->getNodeModel();
                    ofxOceanodeTimelineInstrument found;
                    if(inner.getTimelineInstrument(found) && !found.chords && (found.gate != nullptr || found.pitch != nullptr))
                        played.push_back(&inner);
                    if(auto* nested = dynamic_cast<ofxOceanodeNodeMacro*>(&inner); nested != nullptr && nested->getContainer())
                        collect(*nested->getContainer());
                }
            };
            collect(*macro->getContainer());
            const auto around = timelinesAround(model);
            if(!played.empty() && !around.empty() && ofxOceanodeTimelineAudioGraph::provider() != nullptr) {
                if(played.size() == 1) channelItem(*played.front(), "Add to Timeline as Channel", around);
                else if(ImGui::BeginMenu("Add to Timeline as Channel")) {
                    for(auto* node : played) {
                        ImGui::PushID(node);
                        channelItem(*node, node->getParameterGroup().getName(), around);
                        ImGui::PopID();
                    }
                    ImGui::EndMenu();
                }
            }
        }
        // An instrument (a synth that takes notes): a piano-roll row playing
        // it, set up in the timeline's dialog; a chord bank: a track with a
        // Chords lane, one row per chord. On a timeline of the node's canvas
        // or one around it.
        ofxOceanodeTimelineInstrument instrument;
        if(model.getTimelineInstrument(instrument) && (instrument.gate != nullptr || instrument.pitch != nullptr)){
            const bool chords = instrument.chords && instrument.gate != nullptr;
            const char* label = chords ? "Add to Timeline as Chord Track" : "Add to Timeline as Instrument...";
            const char* tip = chords ? "A track whose clips hold the chords: one row per chord of the bank,\ndrag in a row to play that chord for that long."
                                     : "A piano-roll row playing this instrument, set up in the timeline's dialog.";
            auto* parameter = instrument.gate != nullptr ? instrument.gate : instrument.pitch;
            const auto canvases = canvasesAround(model.getParents());
            const auto candidates = timelinesAround(model);
            auto addOn = [&](const TimelineRef& ref) {
                if(chords) {
                    auto* sequence = manager.timelineFor(ref);
                    if(sequence == nullptr) return;
                    const std::string trackId = manager.createTrack(*sequence, model.getParameterGroup().getName());
                    if(!manager.requestParameterLane(ref, trackId, *parameter)) manager.removeTrack(*sequence, trackId);
                } else manager.requestNoteGroupSetup(ref, parameter);
                ImGui::CloseCurrentPopup();
            };
            ImGui::Separator();
            // A channel track too, when its sound reaches a mixer strip (a DAW track: its graph and strip follow it).
            if(!chords) channelItem(model, "Add to Timeline as Channel", candidates);
            if(candidates.empty()) {
                if(ImGui::Selectable((std::string(label) + ": New Timeline...").c_str())) newTimelineOn(canvases.back(), parameter);
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("No timeline on this canvas or around it: make one, with this instrument on its first track.");
            } else if(candidates.size() == 1) {
                if(ImGui::Selectable(label)) addOn(candidates.front());
                if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
            } else if(ImGui::BeginMenu(label)) {
                for(const auto& ref : candidates)
                    if(ImGui::MenuItem((timelineLabel(ref) + "##on" + ofxOceanodeTimelineManager::timeSourceId(ref)).c_str())) addOn(ref);
                ImGui::EndMenu();
            } else if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
        }
    }
};
}

// ofxOceanodeTimelineModel.h's readers: the timelines without the manager's header.
namespace ofxOceanodeTimelineQuery {
namespace {
const ofxOceanodeTimelineManager* managerOf(ofxOceanodeContainer& container) {
    auto* extension = dynamic_cast<TimelineExtension*>(container.getAutomationExtension());
    return extension != nullptr ? &extension->manager : nullptr;
}
}
std::vector<std::pair<ofxOceanodeTimelineRef, const ofxOceanodeTimelineSequence*>> timelines(ofxOceanodeContainer& container) {
    std::vector<std::pair<ofxOceanodeTimelineRef, const ofxOceanodeTimelineSequence*>> result;
    if(const auto* manager = managerOf(container))
        for(const auto& ref : manager->allTimelines())
            if(const auto* sequence = manager->findTimeline(ref)) result.emplace_back(ref, sequence);
    return result;
}
const ofxOceanodeTimelineSequence* find(ofxOceanodeContainer& container, const ofxOceanodeTimelineRef& ref) {
    const auto* manager = managerOf(container);
    return manager != nullptr ? manager->findTimeline(ref) : nullptr;
}
}

// Compatibility accessors are linked only when the optional addon is present.
ofxOceanodeTimelineManager& ofxOceanodeContainer::getTimelineManager() {
    auto* extension = dynamic_cast<TimelineExtension*>(getAutomationExtension());
    if(!extension) throw std::logic_error("Call ofxOceanodeTimeline::setup(oceanode) after oceanode.setup()");
    return extension->manager;
}
const ofxOceanodeTimelineManager& ofxOceanodeContainer::getTimelineManager() const {
    return const_cast<ofxOceanodeContainer*>(this)->getTimelineManager();
}

ofxOceanodeTimelineManager& ofxOceanodeTimeline::attach(ofxOceanodeContainer& container) {
    auto& root = container.getAutomationHost();
    if(auto* extension = dynamic_cast<TimelineExtension*>(root.getAutomationExtension())) return extension->manager;
    if(root.getAutomationExtension()) throw std::logic_error("An automation extension is already attached");
    root.setAutomationExtension(std::make_unique<TimelineExtension>(&root));
    return root.getTimelineManager();
}

void ofxOceanodeTimeline::setup(ofxOceanode& oceanode) {
    auto container = oceanode.getContainer();
    if(!container) throw std::logic_error("Call oceanode.setup() before ofxOceanodeTimeline::setup(oceanode)");
    attach(*container);
    if(oceanode.getController<ofxOceanodeTimelineController>()) return;
    ofxOceanodeTimelineWalk::registerTool();   // in the piano roll's Random tab (the Jazz Walk as a lane generator)
    ofxOceanodeTimelineRandomNotes::registerTool();   // in the Random tab, above the deviation (random notes, lengths and handle values)
    oceanode.registerModel<lfoTrack>("Generators");
    oceanode.registerModel<timelineTransport>("Timeline");
    oceanode.registerModel<timelineHarmony>("Timeline");
    oceanode.addController(std::make_shared<ofxOceanodeTimelineController>(container));
    // The composition assistant (Window > Composer): reads and edits the timeline.
    oceanode.addController(std::make_shared<ofxOceanodeTimelineAssistantController>(container));
}
