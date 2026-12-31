//
//  ofxOceanodeTimelineChannelTracks.inl
//  ofxOceanodeTimeline
//
//  Channel tracks (ofxOceanodeTimelineAudioGraph.h): requests to the audio
//  provider and their service in the root update, a track macro's controls,
//  the combined undo of channel actions, Delete and Duplicate track, and
//  channel tracks from tracks and nodes made by hand.
//  Part of ofxOceanodeTimelineMacroSequences.cpp (it uses that file's
//  includes and helpers), included from it. Not compiled on its own.
//

// ---- Channel tracks (ofxOceanodeTimelineAudioGraph.h) ----
// Here, with the other code that walks the real patch: the regression
// fixture compiles the model without it.

namespace {
// Each channel mixer's strip count now, for what an action added.
std::map<ofxOceanodeNodeModel*, int> mixerStrips(const ofxOceanodeTimelineManager& manager) {
    std::map<ofxOceanodeNodeModel*, int> counts;
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    if(provider == nullptr) return counts;
    for(const auto& entry : manager.allTimelineSequences())
        for(const auto& track : entry.second->tracks)
            if(auto* node = manager.channelNode(track))
                if(auto* mixer = manager.channelMixerOf(*node)) counts[mixer] = provider->stripCount(*mixer);
    return counts;
}

// The strips each mixer has more than in `before`: added by an action, there
// after it (undo takes them out again).
std::vector<ofxOceanodeTimelineManager::StripOpRecord> appendedStripsOf(const std::map<ofxOceanodeNodeModel*, int>& before,
                                                                       const std::map<ofxOceanodeNodeModel*, int>& after) {
    std::vector<ofxOceanodeTimelineManager::StripOpRecord> ops;
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    if(provider == nullptr) return ops;
    for(const auto& [mixer, now] : after) {
        const auto was = before.find(mixer);
        if(was == before.end() || mixer->getHostContainer() == nullptr) continue;
        for(int index = was->second; index < now; ++index) {
            ofxOceanodeTimelineManager::StripOpRecord op;
            op.canvas = mixer->getHostContainer()->getCanvasID();
            op.mixer = mixer->getParameterGroup().getEscapedName();
            op.index = index;
            op.present = true;
            provider->stripState(*mixer, index, op.state);
            ops.push_back(std::move(op));
        }
    }
    return ops;
}
}

void ofxOceanodeTimelineManager::requestChannel(const TimelineRef& ref, const std::string& model, const std::string& name,
                                                const ofColor& color, double clipStart) {
    pendingChannels.push_back({normalizedRef(ref), model, name, color, clipStart});
}

void ofxOceanodeTimelineManager::serviceChannelRequests() {
    forgetChannelMemo();   // (and again after the patch work below)
    // A timeline just loaded: what its file implies, settled outside history.
    if(settleAfterLoad) {
        settleAfterLoad = false;
        const bool replaying = replayingTimelineEdit;
        replayingTimelineEdit = true;
        for(auto& [ref, sequence] : allTimelineSequences()) {
            reharmonize(*sequence, true);
            refreshPianoTools(*sequence);
        }
        replayingTimelineEdit = replaying;
    }
    serviceLiveInput();
    serviceFxTracks();
    applyHarmonyFollowers();
    for(auto& [ref, sequence] : allTimelineSequences())
        if(reharmonize(*sequence, false) > 0) {
            // (Into the step of the edit that moved the harmony or the notes,
            // when that one is closed already.)
            const bool open = timelineEditOpen(*sequence);
            beginTimelineEdit(*sequence);
            reharmonize(*sequence, true);
            if(!open) foldTimelineEdit(*sequence);
        }
    // (Then the tools: an arp from the harmony follows chords moved by it. Asking every generator lane whether
    // its notes are stale reads its settings whole: a few times a second is as good as every frame, and with
    // many generator lanes it was most of what a frame cost.)
    if(ofGetFrameNum() % 6 == 0)
        for(auto& [ref, sequence] : allTimelineSequences()) refreshPianoTools(*sequence);
    serviceMacroControlEdits();
    if(!pendingAdoptions.empty()) {
        auto adoptions = std::move(pendingAdoptions);
        pendingAdoptions.clear();
        for(const auto& request : adoptions) {
            std::string error;
            auto* node = nodeAt(request.canvas, request.node);
            if(node == nullptr) { channelErrors.push_back("Add as Channel: the node is gone."); continue; }
            if(adoptChannel(request.ref, *node, error, request.route).empty())
                channelErrors.push_back("Add as Channel: " + (error.empty() ? std::string("it could not be adopted.") : error));
        }
    }
    serviceTrackRequests();
    forgetChannelMemo();   // (tracks deleted or duplicated with their graphs)
    serviceMixerTracks();
    forgetChannelMemo();   // (buses and returns added or taken out)
    serviceSongControls();
    serviceChanceControls();
    syncMixerTracks();
    if(pendingChannels.empty() && pendingStripLooks.empty() && pendingEffectEdits.empty() &&
       pendingWaveChannels.empty() && pendingChannelWidth == 0) return;
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    if(const int width = std::exchange(pendingChannelWidth, 0); width > 0 && provider != nullptr) {
        // Each graph once (tracks of several timelines may share one).
        std::set<ofxOceanodeNodeModel*> done;
        for(const auto& entry : allTimelineSequences())
            for(const auto& track : entry.second->tracks)
                if(auto* node = channelNode(track); node != nullptr && done.insert(node).second)
                    provider->setChannelWidth(*node, width);
    }
    auto waves = std::move(pendingWaveChannels);
    pendingWaveChannels.clear();
    for(const auto& [ref, trackId] : waves) {
        auto* sequence = timelineFor(ref);
        auto* canvas = canvasContainer(ref.canvas);
        auto* track = sequence == nullptr ? nullptr : getTrack(*sequence, trackId);
        if(provider == nullptr || canvas == nullptr || track == nullptr || !track->isWaveTrack || track->isChannelTrack()) continue;
        std::string error;
        const uint64_t canvasBefore = canvasSerial();
        const auto stripsBefore = mixerStrips(*this);
        auto* node = provider->createWaveChannel(*canvas, timeSourceId(ref) + "|" + trackId, track->name, track->color,
                                                 projectChannels, error);
        if(node == nullptr) {
            if(!error.empty()) channelErrors.push_back(error);
            continue;
        }
        beginTimelineEdit(*sequence);   // closed and recorded by the editor, with the click that made the track
        track = getTrack(*sequence, trackId);
        auto* host = node->getHostContainer();
        if(track != nullptr && host != nullptr) {
            track->channelSource = node->getParameterGroup().getEscapedName();
            track->channelCanvas = host->getCanvasID();
        }
        linkChannelAction(*sequence, canvasBefore, appendedStripsOf(stripsBefore, mixerStrips(*this)));
    }
    auto edits = std::move(pendingEffectEdits);
    pendingEffectEdits.clear();
    for(const auto& edit : edits) {
        ofxOceanodeTimelineTrack named;
        named.channelCanvas = edit.canvas;
        named.channelSource = edit.node;
        auto* node = provider != nullptr ? channelNode(named) : nullptr;
        if(node == nullptr) { channelErrors.push_back("Its node is gone."); continue; }
        std::string error;
        bool done = false;
        // One undo step with the timelines that play from its canvas.
        const uint64_t canvasBefore = canvasSerial();
        const ofxOceanodeContainer* editedHost = node->getHostContainer();
        if(edit.replace) {
            // The new node's parameter paths, for what pointed at the old one's.
            std::map<std::string, std::string> paths;
            const std::string oldName = node->getParameterGroup().getEscapedName();
            const std::string oldLabel = [&] {
                std::string label = node->nodeName();
                if(label.rfind("SC ", 0) == 0) label = label.substr(3);
                if(!label.empty() && label.back() == '*') label.pop_back();
                return label;
            }();
            // As wide as the strip it plays into (a 4-channel synth into a
            // 2-channel strip keeps only its first two: a centred pan is heard
            // on one side), else the project's width.
            int width = projectChannels;
            if(auto* mixer = provider->channelMixer(*node); mixer != nullptr && mixer->getParameterGroup().contains("N Chan")) {
                // (The group holds Oceanode's wrapper, whose type() is its
                // ofParameter's: read it through the wrapper, never cast it
                // to an ofParameter, which read garbage as the width.)
                auto* parameter = dynamic_cast<ofxOceanodeAbstractParameter*>(&mixer->getParameterGroup().get("N Chan"));
                if(parameter != nullptr && parameter->valueType() == typeid(int).name())
                    width = std::clamp(parameter->cast<int>().getParameter().get(), 1, 64);
            }
            auto* fresh = provider->replaceNode(*node, edit.model, width,
                [&](ofxOceanodeAbstractParameter& from, ofxOceanodeAbstractParameter& to) {
                    paths[container->getTimelineParameterPath(from)] = container->getTimelineParameterPath(to);
                }, error);
            done = fresh != nullptr;
            if(done) {
                const std::string freshName = fresh->getParameterGroup().getEscapedName();
                // Only the timelines it touches: the track that plays it, and
                // automation of its parameters (a Global Track's keyframes too).
                auto touches = [&](const ofxOceanodeTimelineSequence& sequence) {
                    for(const auto& track : sequence.tracks) {
                        if(track.channelCanvas == edit.canvas && track.channelSource == oldName) return true;
                        for(const auto& binding : track.bindings) if(paths.count(binding.parameterPath) > 0) return true;
                        for(const auto& clip : track.clips) for(const auto& keyframe : clip.globalKeyframes) {
                            if(!keyframe.values) continue;
                            for(const auto& entry : *keyframe.values) if(paths.count(entry.first) > 0) return true;
                        }
                    }
                    return false;
                };
                for(auto& [ref, sequence] : allTimelineSequences()) {
                    if(!touches(*sequence)) continue;
                    beginTimelineEdit(*sequence);   // (closed and recorded by the editor, with the click)
                    if(!paths.empty()) retargetParameterPaths(*sequence, paths);
                    for(auto& track : sequence->tracks) {
                        if(track.channelCanvas != edit.canvas || track.channelSource != oldName) continue;
                        track.channelSource = freshName;
                        if(track.name == oldLabel && !edit.label.empty()) {
                            renameTrack(*sequence, track.id, edit.label);
                            if(auto* renamed = getTrack(*sequence, track.id)) syncChannelStrip(*renamed);
                        }
                    }
                }
            }
        } else if(edit.move) {
            ofxOceanodeTimelineTrack afterNamed;
            afterNamed.channelCanvas = edit.canvas;
            afterNamed.channelSource = edit.model;
            auto* after = channelNode(afterNamed);
            done = after != nullptr && provider->moveEffect(*node, *after, error);
            if(after == nullptr) error = "The node to put it after is gone.";
        } else {
            done = edit.remove ? provider->removeEffect(*node, error)
                               : provider->insertEffect(*node, edit.model, error) != nullptr;
        }
        if(!done) {
            ofLogWarning("ofxOceanodeTimeline") << "Effect: " << error;
            channelErrors.push_back(error);
        }
        linkChannelActionFor(editedHost, canvasBefore);
    }
    auto looks = std::move(pendingStripLooks);
    pendingStripLooks.clear();
    for(const auto& look : looks) {
        ofxOceanodeTimelineTrack named;
        named.channelCanvas = look.canvas;
        named.channelSource = look.source;
        if(auto* node = provider != nullptr ? channelNode(named) : nullptr) provider->setChannelStrip(*node, look.name, look.color);
    }
    if(pendingChannels.empty()) return;
    auto requests = std::move(pendingChannels);
    pendingChannels.clear();
    for(auto& request : requests) {
        CreatedChannel result;
        result.ref = request.ref;
        uint64_t canvasBefore = 0;
        std::map<ofxOceanodeNodeModel*, int> stripsBefore;
        auto* sequence = timelineFor(request.ref);
        auto* canvas = canvasContainer(request.ref.canvas);
        if(provider == nullptr) {
            result.error = "No audio addon builds channels in this app.";
        } else if(sequence == nullptr || canvas == nullptr) {
            result.error = "The timeline is gone.";
        } else if(auto* node = (canvasBefore = canvasSerial(), stripsBefore = mixerStrips(*this),
                                provider->createChannel(*canvas, request.model, request.name, request.color,
                                                        projectChannels, result.error))) {
            ofxOceanodeTimelineInstrument instrument;
            if(!node->getTimelineInstrument(instrument)) {
                result.error = "\"" + request.name + "\" was made, but takes no notes.";
            } else {
                // One step of the timeline's history: the editor closes it
                // (as it closes the click that asked for it) and records it.
                beginTimelineEdit(*sequence);
                result.trackId = createInstrumentTrack(*sequence, request.name, instrument, request.clipStart,
                                                       beatsPerBarOf(*sequence), &result.clipId, &result.laneId);
                if(auto* track = getTrack(*sequence, result.trackId)) {
                    track->color = request.color;
                    // (The notes may go through a node first: the channel is the synth's.)
                    auto* sound = provider->soundSource(*node);
                    if(sound == nullptr) sound = node;
                    track->channelSource = sound->getParameterGroup().getEscapedName();
                    auto* host = sound->getHostContainer();
                    track->channelCanvas = host != nullptr ? host->getCanvasID() : std::string();
                } else {
                    result.error = "\"" + request.name + "\" was made, but its track could not be.";
                }
                // Undo takes the patch away with the track.
                linkChannelAction(*sequence, canvasBefore, appendedStripsOf(stripsBefore, mixerStrips(*this)));
            }
        } else if(result.error.empty()) {
            result.error = "\"" + request.name + "\" could not be made.";
        }
        if(!result.error.empty()) ofLogWarning("ofxOceanodeTimeline") << "Channel: " << result.error;
        createdChannels.push_back(std::move(result));
    }
}

bool ofxOceanodeTimelineManager::hasChannelTracks() const {
    for(const auto& entry : allTimelineSequences())
        for(const auto& track : entry.second->tracks)
            if(track.isChannelTrack()) return true;
    return false;
}

// What the channel tracks resolve to (a node by canvas and name, its mixer
// and strip by following the patch), kept for the frame: the header, the
// Track graph, the selection and the mixer sync ask for the same ones many
// times a frame. Forgotten at a new frame, when the canvas history moves (a
// node made, cabled or deleted), and after the timeline's own patch work.
void ofxOceanodeTimelineManager::freshChannelMemo() const {
    const uint64_t frame = ofGetFrameNum();
    // (Any recorded canvas edit, an undo or redo of one, or a node made or
    // deleted on the root canvas: what was found may be gone.)
    const uint64_t revision = container == nullptr ? 0
        : container->getCanvasHistoryRevision() * 1000003ULL + container->getCanvasHistorySerial() * 7919ULL + container->getNodesRevision();
    if(channelMemo.frame == frame && channelMemo.revision == revision) return;
    channelMemo.frame = frame;
    channelMemo.revision = revision;
    channelMemo.nodes.clear();
    channelMemo.links.clear();
}

ofxOceanodeNodeModel* ofxOceanodeTimelineManager::channelNode(const ofxOceanodeTimelineTrack& track) const {
    if(!track.isChannelTrack() || container == nullptr) return nullptr;
    freshChannelMemo();
    const std::string key = track.channelCanvas + "\x1f" + track.channelSource;
    if(const auto memo = channelMemo.nodes.find(key); memo != channelMemo.nodes.end()) return memo->second;
    ofxOceanodeNodeModel* node = nullptr;
    auto* canvas = container->getContainerForCanvasID(track.channelCanvas);
    // (A canvas id it no longer finds gives the root back: not the channel's.)
    const bool rootId = track.channelCanvas.empty() || track.channelCanvas == "Canvas" || track.channelCanvas == "0" ||
                        track.channelCanvas == container->getCanvasID();
    if(canvas != nullptr && (canvas != container || rootId)) {
        const auto& nodes = canvas->getParameterGroupNodesMap();
        const auto found = nodes.find(track.channelSource);
        if(found != nodes.end() && found->second != nullptr) node = &found->second->getNodeModel();
    }
    channelMemo.nodes[key] = node;
    return node;
}

const std::pair<ofxOceanodeNodeModel*, int>& ofxOceanodeTimelineManager::channelLink(ofxOceanodeNodeModel& node) const {
    freshChannelMemo();
    auto found = channelMemo.links.find(&node);
    if(found != channelMemo.links.end()) return found->second;
    std::pair<ofxOceanodeNodeModel*, int> link{nullptr, -1};
    if(auto* provider = ofxOceanodeTimelineAudioGraph::provider()) {
        link.first = provider->channelMixer(node);
        link.second = link.first == nullptr ? -1 : provider->channelStrip(node);
    }
    return channelMemo.links.emplace(&node, link).first->second;
}

void ofxOceanodeTimelineManager::requestWaveChannel(const TimelineRef& ref, const std::string& trackId) {
    if(ofxOceanodeTimelineAudioGraph::provider() == nullptr || trackId.empty()) return;
    pendingWaveChannels.emplace_back(normalizedRef(ref), trackId);
}

void ofxOceanodeTimelineManager::requestInsertEffect(ofxOceanodeNodeModel& after, const std::string& model) {
    auto* host = after.getHostContainer();
    if(host == nullptr) return;
    pendingEffectEdits.push_back({host->getCanvasID(), after.getParameterGroup().getEscapedName(), model, false});
}

void ofxOceanodeTimelineManager::requestMoveEffect(ofxOceanodeNodeModel& effect, ofxOceanodeNodeModel& after) {
    auto* host = effect.getHostContainer();
    if(host == nullptr || after.getHostContainer() != host || &effect == &after) return;
    EffectEdit edit{host->getCanvasID(), effect.getParameterGroup().getEscapedName(),
                    after.getParameterGroup().getEscapedName(), false, true};
    pendingEffectEdits.push_back(std::move(edit));
}

void ofxOceanodeTimelineManager::requestReplaceNode(ofxOceanodeNodeModel& node, const std::string& model, const std::string& label) {
    auto* host = node.getHostContainer();
    if(host == nullptr || model.empty()) return;
    EffectEdit edit{host->getCanvasID(), node.getParameterGroup().getEscapedName(), model, false, false, true, label};
    pendingEffectEdits.push_back(std::move(edit));
}

void ofxOceanodeTimelineManager::requestRemoveEffect(ofxOceanodeNodeModel& effect) {
    auto* host = effect.getHostContainer();
    if(host == nullptr) return;
    pendingEffectEdits.push_back({host->getCanvasID(), effect.getParameterGroup().getEscapedName(), std::string(), true});
}

void ofxOceanodeTimelineManager::syncChannelStrip(const ofxOceanodeTimelineTrack& track) {
    if(!track.isChannelTrack() || ofxOceanodeTimelineAudioGraph::provider() == nullptr) return;
    // (A colour picker dragged sends one a frame: the latest wins.)
    for(auto& look : pendingStripLooks)
        if(look.canvas == track.channelCanvas && look.source == track.channelSource) {
            look.name = track.name;
            look.color = track.color;
            return;
        }
    pendingStripLooks.push_back({track.channelCanvas, track.channelSource, track.name, track.color});
}

// ---- Macro controls (docs/daw-channels-plan.md, "Macro controls") ----

namespace {
// The kinds of value a macro control takes: what the track graph's pads turn.
bool controlType(const std::string& type) {
    return type == typeid(float).name() || type == typeid(int).name() || type == typeid(bool).name() ||
           type == typeid(std::vector<float>).name() || type == typeid(std::vector<int>).name();
}
// Letters only, lower case: "Pitch[]" and "N Chan" read as "pitch", "nchan".
std::string letters(const std::string& name) {
    std::string out;
    for(char c : name) if(std::isalpha(static_cast<unsigned char>(c))) out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}
ofxOceanodeAbstractParameter* routerValueOf(abstractRouter& router) {
    auto& group = router.getParameterGroup();
    for(const char* name : {"Value", "Val"})
        if(group.contains(name)) return dynamic_cast<ofxOceanodeAbstractParameter*>(&group.get(name));
    return nullptr;
}
ofxOceanodeAbstractParameter* pinOf(ofxOceanodeNodeMacro& macro, const std::string& name) {
    for(auto& entry : macro.getParameterGroup())
        if(entry->getName() == name)
            if(auto* parameter = dynamic_cast<ofxOceanodeAbstractParameter*>(entry.get())) return parameter;
    return nullptr;
}
// `router` takes `parameter`'s range, then its value (a value set first would
// be clamped to the router's default 0..1).
void copyIntoRouter(abstractRouter& target, ofxOceanodeAbstractParameter& parameter) {
    const std::string type = parameter.valueType();
    auto copy = [&](auto* typed, auto& source) {
        if(typed == nullptr) return;
        typed->getMin().set(source.getMin());
        typed->getMax().set(source.getMax());
        typed->getValue().set(source.get());
    };
    if(type == typeid(float).name()) copy(dynamic_cast<::router<float>*>(&target), parameter.cast<float>().getParameter());
    else if(type == typeid(std::vector<float>).name())
        copy(dynamic_cast<::router<std::vector<float>>*>(&target), parameter.cast<std::vector<float>>().getParameter());
    else if(type == typeid(std::vector<int>).name())
        copy(dynamic_cast<::router<std::vector<int>>*>(&target), parameter.cast<std::vector<int>>().getParameter());
    else if(type == typeid(bool).name()) {
        if(auto* typed = dynamic_cast<::router<bool>*>(&target)) typed->getValue().set(parameter.cast<bool>().getParameter().get());
    } else if(type == typeid(int).name()) {
        auto& source = parameter.cast<int>().getParameter();
        if(auto* list = dynamic_cast<::routerDropdown*>(&target)) list->getValue().set(source.get());
        else copy(dynamic_cast<::router<int>*>(&target), source);
    }
}
}

bool ofxOceanodeTimelineManager::reservedControlName(const std::string& name) {
    static const std::set<std::string> reserved = {
        "pitch", "pitches", "pitchin", "note", "notes", "midinote", "gate", "gates", "gatein",
        "velocity", "velocities", "vel", "velocityin", "nchan", "nch", "channels", "numchannels", "out", "in"};
    const std::string plain = letters(name);
    return plain.empty() || reserved.count(plain) > 0;
}

std::string ofxOceanodeTimelineManager::trackMacroLibraryPath(const std::string& name) {
    std::string folder = ofTrim(name);
    ofStringReplace(folder, " ", "_");
    return ofToDataPath("Macros/AUDIO/" + folder, true);
}

ofxOceanodeNodeMacro* ofxOceanodeTimelineManager::macroAround(const ofxOceanodeContainer* canvas) const {
    if(canvas == nullptr || container == nullptr || canvas == container) return nullptr;
    // A macro's canvas id is its parent's, " / ", then its own: look only there.
    const std::string id = canvas->getCanvasID();
    const auto cut = id.rfind(" / ");
    ofxOceanodeContainer* parent = cut == std::string::npos ? container : container->getContainerForCanvasID(id.substr(0, cut));
    if(parent != nullptr)
        for(auto* node : parent->getAllModules())
            if(auto* macro = dynamic_cast<ofxOceanodeNodeMacro*>(&node->getNodeModel()))
                if(macro->getContainer().get() == canvas) return macro;
    // (A canvas id that doesn't follow the rule: search the whole patch.)
    return owningMacro(*container, *canvas);
}

ofxOceanodeNodeMacro* ofxOceanodeTimelineManager::trackMacro(const ofxOceanodeTimelineTrack& track) const {
    auto* source = channelNode(track);
    auto* host = source == nullptr ? nullptr : source->getHostContainer();
    if(host == nullptr || host == container) return nullptr;
    // Beside its mixer: loose in the Song.
    if(auto* provider = ofxOceanodeTimelineAudioGraph::provider())
        if(auto* mixer = channelMixerOf(*source); mixer != nullptr && mixer->getHostContainer() == host) return nullptr;
    // A canvas other channels play from too is shared (the Song), not the track's.
    for(const auto& entry : allTimelineSequences())
        for(const auto& other : entry.second->tracks) {
            if(!other.isChannelTrack() || (other.channelCanvas == track.channelCanvas && other.channelSource == track.channelSource)) continue;
            if(auto* node = channelNode(other); node != nullptr && node->getHostContainer() == host) return nullptr;
        }
    return macroAround(host);
}

std::vector<ofxOceanodeTimelineManager::MacroControl> ofxOceanodeTimelineManager::macroControls(ofxOceanodeNodeMacro& macro) const {
    std::vector<MacroControl> controls;
    auto inside = macro.getContainer();
    if(inside == nullptr) return controls;
    std::map<std::string, MacroControl> byName;
    for(auto* node : inside->getAllModules()) {
        auto* router = dynamic_cast<abstractRouter*>(&node->getNodeModel());
        auto* value = router == nullptr ? nullptr : routerValueOf(*router);
        if(value == nullptr || !controlType(value->valueType())) continue;
        const std::string name = router->getNameParam().get();
        // Fed from inside: an output, not a control.
        if(value->hasInConnection() || reservedControlName(name)) continue;
        MacroControl control;
        control.router = router;
        control.pin = pinOf(macro, name);
        if(control.pin == nullptr) continue;
        for(auto* cable : value->getOutConnections()) control.drives.push_back(&cable->getSinkParameter());
        // (A control of the notes' node beside the macro: its pin is cabled out.)
        for(auto* cable : control.pin->getOutConnections()) control.drives.push_back(&cable->getSinkParameter());
        byName[name] = control;
    }
    // In the macro's router order, then any it doesn't list.
    for(const auto& name : macro.getRouterSortOrder()) {
        const auto found = byName.find(name);
        if(found == byName.end()) continue;
        controls.push_back(found->second);
        byName.erase(found);
    }
    for(auto& entry : byName) controls.push_back(entry.second);
    return controls;
}

void ofxOceanodeTimelineManager::requestMacroControl(const TimelineRef& ref, const std::string& trackId,
                                                     ofxOceanodeAbstractParameter& parameter) {
    if(container == nullptr) return;
    MacroControlEdit edit;
    edit.kind = MacroControlEdit::Kind::Add;
    edit.ref = normalizedRef(ref);
    edit.trackId = trackId;
    edit.path = container->getTimelineParameterPath(parameter);
    pendingMacroControlEdits.push_back(std::move(edit));
}

void ofxOceanodeTimelineManager::requestRenameMacroControl(ofxOceanodeAbstractParameter& pin, const std::string& name) {
    if(container == nullptr) return;
    MacroControlEdit edit;
    edit.kind = MacroControlEdit::Kind::Rename;
    edit.path = container->getTimelineParameterPath(pin);
    edit.text = ofTrim(name);
    pendingMacroControlEdits.push_back(std::move(edit));
}

void ofxOceanodeTimelineManager::requestRemoveMacroControl(ofxOceanodeAbstractParameter& pin) {
    if(container == nullptr) return;
    MacroControlEdit edit;
    edit.kind = MacroControlEdit::Kind::Remove;
    edit.path = container->getTimelineParameterPath(pin);
    pendingMacroControlEdits.push_back(std::move(edit));
}

void ofxOceanodeTimelineManager::requestSaveTrackMacro(const TimelineRef& ref, const std::string& trackId,
                                                       const std::string& name, bool overwrite) {
    MacroControlEdit edit;
    edit.kind = MacroControlEdit::Kind::Save;
    edit.ref = normalizedRef(ref);
    edit.trackId = trackId;
    edit.text = ofTrim(name);
    edit.overwrite = overwrite;
    pendingMacroControlEdits.push_back(std::move(edit));
}

void ofxOceanodeTimelineManager::requestWrapTrack(const TimelineRef& ref, const std::string& trackId) {
    MacroControlEdit edit;
    edit.kind = MacroControlEdit::Kind::Wrap;
    edit.ref = normalizedRef(ref);
    edit.trackId = trackId;
    pendingMacroControlEdits.push_back(std::move(edit));
}

void ofxOceanodeTimelineManager::retargetEditedPaths(const std::map<std::string, std::string>& oldToNew) {
    if(oldToNew.empty()) return;
    for(auto& [ref, sequence] : allTimelineSequences()) {
        bool touches = false;
        for(const auto& track : sequence->tracks) {
            for(const auto& binding : track.bindings) if(oldToNew.count(binding.parameterPath) > 0) touches = true;
            for(const auto& clip : track.clips) for(const auto& keyframe : clip.globalKeyframes) {
                if(!keyframe.values) continue;
                for(const auto& entry : *keyframe.values) if(oldToNew.count(entry.first) > 0) touches = true;
            }
        }
        if(!touches) continue;
        beginTimelineEdit(*sequence);   // (closed and recorded by the editor, with the click)
        retargetParameterPaths(*sequence, oldToNew);
    }
}

ofxOceanodeNodeMacro* ofxOceanodeTimelineManager::wrapTrackGraph(const ofxOceanodeTimelineTrack& track, std::string& error) {
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    auto* source = channelNode(track);
    auto* host = source == nullptr ? nullptr : source->getHostContainer();
    auto* mixer = source == nullptr || provider == nullptr ? nullptr : provider->channelMixer(*source);
    if(host == nullptr || mixer == nullptr || mixer->getHostContainer() != host) {
        error = "\"" + track.name + "\": its graph is not in a macro of its own and its sound reaches no mixer beside it. "
                "Make its macro on the canvas (select its nodes, Encapsulate).";
        return nullptr;
    }
    std::vector<ofxOceanodeNode*> nodes;
    const auto& byName = host->getParameterGroupNodesMap();
    for(auto* model : provider->channelChain(*source)) {
        if(model == nullptr || model->getHostContainer() != host) continue;
        const auto found = byName.find(model->getParameterGroup().getEscapedName());
        if(found != byName.end() && found->second != nullptr) nodes.push_back(found->second);
    }
    if(nodes.empty()) {
        error = "\"" + track.name + "\": nothing of its graph to put in a macro.";
        return nullptr;
    }
    lastEncapsulatedPaths.clear();
    auto* made = host->encapsulateNodes(nodes, track.name, false);
    auto* macro = made == nullptr ? nullptr : dynamic_cast<ofxOceanodeNodeMacro*>(&made->getNodeModel());
    if(macro == nullptr) { error = "\"" + track.name + "\": its graph could not be put in a macro."; return nullptr; }
    // The routers encapsulation made for what came in (the notes' cables):
    // as wide as what they feed (a router starts at 0..1: a pitch would be
    // clamped), and a gate kept out of the macro's snapshots (one must
    // never recall a held gate), as a new channel's are.
    if(auto inside = macro->getContainer())
        for(auto* node : inside->getAllModules()) {
            auto* router = dynamic_cast<abstractRouter*>(&node->getNodeModel());
            auto* value = router == nullptr ? nullptr : routerValueOf(*router);
            if(value == nullptr || value->getOutConnections().empty()) continue;
            auto& sink = value->getOutConnections().front()->getSinkParameter();
            if(sink.valueType() != value->valueType()) continue;
            if(value->valueType() == typeid(std::vector<float>).name()) {
                if(auto* typed = dynamic_cast<::router<std::vector<float>>*>(router)) {
                    auto& range = sink.cast<std::vector<float>>().getParameter();
                    typed->getMin().set(range.getMin());
                    typed->getMax().set(range.getMax());
                }
            } else if(value->valueType() == typeid(float).name()) {
                if(auto* typed = dynamic_cast<::router<float>*>(router)) {
                    auto& range = sink.cast<float>().getParameter();
                    typed->getMin().set(range.getMin());
                    typed->getMax().set(range.getMax());
                }
            }
            const std::string plain = letters(router->getNameParam().get());
            if(plain == "gate" || plain == "gates" || plain == "pitch" || plain == "velocity")
                router->getSnapshotExcludeParam().set(true);
        }
    return macro;
}

void ofxOceanodeTimelineManager::serviceMacroControlEdits() {
    if(pendingMacroControlEdits.empty() || container == nullptr) return;
    auto edits = std::move(pendingMacroControlEdits);
    pendingMacroControlEdits.clear();
    auto fail = [&](const std::string& why) {
        ofLogWarning("ofxOceanodeTimeline") << "Macro control: " << why;
        channelErrors.push_back(why);
    };
    for(auto& edit : edits) {
        using Kind = MacroControlEdit::Kind;
        const uint64_t canvasBefore = canvasSerial();
        if(edit.kind == Kind::Chance) {
            auto* sequence = timelineFor(edit.ref);
            const auto* track = sequence == nullptr ? nullptr : getTrack(*sequence, edit.trackId);
            if(track == nullptr || !track->isChannelTrack() || channelNode(*track) == nullptr) {
                fail("That track is gone, or doesn't play a graph of its own.");
                continue;
            }
            const std::string trackName = track->name;
            auto* macro = trackMacro(*track);
            bool wrapped = false;
            if(macro == nullptr) {
                wrapped = true;
                std::string error;
                macro = wrapTrackGraph(*track, error);
                if(macro == nullptr) { fail(error); continue; }
            }
            auto graph = macro->getContainer();
            if(graph == nullptr) { fail("\"" + trackName + "\" has no macro canvas."); continue; }
            namespace chance = ofxOceanodeTimelineChanceControls;
            if(!wrapped) graph->beginCanvasEdit();
            // In a column left of the graph, under the routers already there.
            float left = 0.0f, below = 330.0f;
            bool anyNode = false;
            for(auto* node : graph->getAllModules())
                if(dynamic_cast<abstractRouter*>(&node->getNodeModel()) == nullptr) {
                    left = anyNode ? std::min(left, node->getNodeGui().getPosition().x) : node->getNodeGui().getPosition().x;
                    anyNode = true;
                }
            for(auto* node : graph->getAllModules())
                if(dynamic_cast<abstractRouter*>(&node->getNodeModel()) != nullptr && node->getNodeGui().getPosition().x < left - 100.0f)
                    below = std::max(below, node->getNodeGui().getPosition().y + 70.0f);
            int made = 0;
            for(const char* name : {chance::kChance, chance::kLevelChance, chance::kRelation, chance::kClipChance}) {
                if(pinOf(*macro, name) != nullptr) continue;
                auto* routerNode = graph->createNodeFromName("Router f");
                auto* made_router = routerNode == nullptr ? nullptr : dynamic_cast<::router<float>*>(&routerNode->getNodeModel());
                if(made_router == nullptr) {
                    if(routerNode != nullptr) routerNode->deleteSelf();
                    fail("No \"Router f\" in this app.");
                    break;
                }
                routerNode->getNodeGui().setPosition(glm::vec2(left - 260.0f, below));
                below += 110.0f;
                made_router->getNameParam().set(name);
                made_router->getMin().set(0.0f);
                made_router->getMax().set(1.0f);
                made_router->getValue().set(1.0f);
                ++made;
            }
            if(!wrapped) graph->endCanvasEdit();
            if(made > 0) {
                chanceControlsGeneration = 0;   // (found at the next update)
                forgetChannelMemo();
                linkChannelAction(*sequence, canvasBefore);
            }
            continue;
        }
        if(edit.kind == Kind::Add || edit.kind == Kind::Save || edit.kind == Kind::Wrap) {
            auto* sequence = timelineFor(edit.ref);
            const auto* track = sequence == nullptr ? nullptr : getTrack(*sequence, edit.trackId);
            if(track == nullptr || !track->isChannelTrack() || channelNode(*track) == nullptr) {
                fail("That track is gone, or doesn't play a graph of its own.");
                continue;
            }
            const std::string trackName = track->name;
            auto* parameter = edit.kind == Kind::Add ? container->findTimelineParameter(edit.path) : nullptr;
            if(edit.kind == Kind::Add) {
                if(parameter == nullptr || parameter->getNodeModel() == nullptr) { fail("That parameter is gone."); continue; }
                if(!controlType(parameter->valueType())) { fail("\"" + parameter->getName() + "\" can't be a macro control."); continue; }
                if(parameter->hasInConnection()) {
                    fail("\"" + parameter->getName() + "\" is already set by a cable.");
                    continue;
                }
            }
            // Its macro; a graph still loose in the Song gets one first.
            auto* macro = trackMacro(*track);
            bool wrapped = false;
            if(macro == nullptr) {
                wrapped = true;
                std::string error;
                macro = wrapTrackGraph(*track, error);
                if(macro == nullptr) { fail(error); continue; }
                if(edit.kind == Kind::Add) {
                    const auto moved = lastEncapsulatedPaths.find(edit.path);
                    parameter = moved == lastEncapsulatedPaths.end() ? nullptr : container->findTimelineParameter(moved->second);
                    if(parameter == nullptr) { fail("\"" + trackName + "\": its graph went into a macro, but the parameter was lost."); continue; }
                }
            }
            auto graph = macro->getContainer();
            if(graph == nullptr) { fail("\"" + trackName + "\" has no macro canvas."); continue; }

            if(edit.kind == Kind::Wrap) {
                // An instrument the timeline plays directly, now inside the
                // macro: its notes through a node beside it, and the track's
                // note targets with them.
                auto* provider = ofxOceanodeTimelineAudioGraph::provider();
                ofxOceanodeNodeModel* played = nullptr;
                if(!track->noteGroups.empty())
                    for(const auto& binding : track->bindings)
                        if(binding.id == track->noteGroups.front().gateBindingId && !binding.parameterPath.empty())
                            if(auto* gate = container->findTimelineParameter(binding.parameterPath)) played = gate->getNodeModel();
                ofxOceanodeTimelineInstrument before, after;
                if(provider != nullptr && played != nullptr && played->getHostContainer() == graph.get() && played->getTimelineInstrument(before)) {
                    auto pathOf = [&](ofxOceanodeAbstractParameter* parameter) {
                        return parameter == nullptr ? std::string() : container->getTimelineParameterPath(*parameter);
                    };
                    const std::string oldPaths[] = {pathOf(before.pitch), pathOf(before.gate), pathOf(before.velocity)};
                    std::string error;
                    auto* notes = provider->feedNotesThroughNode(*played, error);
                    if(notes != nullptr && notes->getTimelineInstrument(after)) {
                        const std::string newPaths[] = {pathOf(after.pitch), pathOf(after.gate), pathOf(after.velocity)};
                        std::map<std::string, std::string> moved;
                        for(int role = 0; role < 3; ++role)
                            if(!oldPaths[role].empty() && !newPaths[role].empty()) moved[oldPaths[role]] = newPaths[role];
                        retargetEditedPaths(moved);
                    } else if(!error.empty()) fail("\"" + trackName + "\": " + error);
                }
                forgetChannelMemo();
                linkChannelAction(*sequence, canvasBefore);
                continue;
            }

            if(edit.kind == Kind::Save) {
                if(edit.text.empty()) { fail("Enter a name to save the track as."); continue; }
                const std::string path = trackMacroLibraryPath(edit.text);
                if(!edit.overwrite && ofDirectory::doesDirectoryExist(path)) {
                    fail("\"" + edit.text + "\" is already in the Macro library: choose another name.");
                    continue;
                }
                if(!macro->saveGlobalDefinitionAs(path)) { fail("\"" + trackName + "\" could not be saved as \"" + edit.text + "\"."); continue; }
                // A channel preset: its strip's settings beside it, which a
                // track made from it takes (+ Track > Instrument > Macros).
                {
                    const std::string presetFile = ofFilePath::join(path, "timeline_channel.json");
                    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
                    auto* node = provider == nullptr ? nullptr : channelNode(*track);
                    auto* mixer = node == nullptr ? nullptr : provider->channelMixer(*node);
                    const int strip = node == nullptr ? -1 : provider->channelStrip(*node);
                    ofJson state;
                    if(mixer != nullptr && strip >= 0 && provider->stripState(*mixer, strip, state) && state.is_object())
                        ofSavePrettyJson(presetFile, ofJson{{"strip", state}});
                    else if(ofFile::doesFileExist(presetFile, false)) ofFile::removeFile(presetFile, false);   // (an old one, overwritten: not this track's)
                }
                continue;
            }

            // In the macro, or on the node feeding it the notes (a Timeline
            // Piano Roll beside it): then the control's pin is cabled out to it.
            bool outward = false;
            if(parameter->getNodeModel()->getHostContainer() != graph.get()) {
                ofxOceanodeNodeModel* played = nullptr;
                if(!track->noteGroups.empty())
                    for(const auto& binding : track->bindings)
                        if(binding.id == track->noteGroups.front().gateBindingId && !binding.parameterPath.empty())
                            if(auto* gate = container->findTimelineParameter(binding.parameterPath)) played = gate->getNodeModel();
                outward = played != nullptr && parameter->getNodeModel() == played &&
                          played->getHostContainer() == macro->getHostContainer();
                if(!outward) {
                    fail("\"" + parameter->getName() + "\" is not in this track's macro.");
                    continue;
                }
            }
            // Its router: a list keeps its labels through a Dropdown router.
            const bool list = parameter->valueType() == typeid(int).name() && !parameter->getDropdownOptions().empty();
            const std::string routerModel = list ? std::string("Router Dropdown")
                                                 : "Router " + container->getTypesRegistry()->getTypeNameFromTypeDescription(parameter->valueType());
            // Its name: the parameter's, or with its node's in front when that is
            // taken or means something else here ("Filter Cutoff").
            auto taken = [&](const std::string& name) {
                if(reservedControlName(name) || pinOf(*macro, name) != nullptr) return true;
                for(auto* node : graph->getAllModules())
                    if(auto* router = dynamic_cast<abstractRouter*>(&node->getNodeModel()))
                        if(router->getNameParam().get() == name) return true;
                return false;
            };
            std::string name = parameter->getName();
            if(taken(name)) {
                // (Its type, as the pads show it: "Analog", not "SC Analog* 2".)
                std::string node = parameter->getNodeModel()->nodeName();
                if(node.rfind("SC ", 0) == 0) node = node.substr(3);
                if(!node.empty() && node.back() == '*') node.pop_back();
                name = node + " " + parameter->getName();
            }
            for(int n = 2; taken(name); ++n) name = parameter->getName() + " " + std::to_string(n);

            // In a canvas edit of the macro; but in a macro the wrap just made,
            // none: its content then belongs to the wrap's step (undoing the
            // wrap deletes the macro and its history; redo makes it again as
            // it was, router included).
            if(!wrapped) graph->beginCanvasEdit();
            auto* routerNode = graph->createNodeFromName(routerModel);
            auto* router = routerNode == nullptr ? nullptr : dynamic_cast<abstractRouter*>(&routerNode->getNodeModel());
            auto* value = router == nullptr ? nullptr : routerValueOf(*router);
            if(value == nullptr) {
                if(routerNode != nullptr) routerNode->deleteSelf();
                if(!wrapped) graph->endCanvasEdit();
                fail("No \"" + routerModel + "\" in this app.");
                continue;
            }
            // In a column left of the graph, under the routers already there.
            float left = 0.0f, below = 330.0f;
            bool anyNode = false;
            for(auto* node : graph->getAllModules())
                if(dynamic_cast<abstractRouter*>(&node->getNodeModel()) == nullptr) {
                    left = anyNode ? std::min(left, node->getNodeGui().getPosition().x) : node->getNodeGui().getPosition().x;
                    anyNode = true;
                }
            for(auto* node : graph->getAllModules())
                if(node != routerNode && dynamic_cast<abstractRouter*>(&node->getNodeModel()) != nullptr &&
                   node->getNodeGui().getPosition().x < left - 100.0f)
                    below = std::max(below, node->getNodeGui().getPosition().y + 70.0f);
            routerNode->getNodeGui().setPosition(glm::vec2(left - 260.0f, below));
            router->getNameParam().set(name);
            // A list keeps its labels (the router can't read them through its pin).
            if(list && router->getParameterGroup().contains("Options"))
                router->getParameter<std::vector<std::string>>("Options").set(parameter->getDropdownOptions());
            copyIntoRouter(*router, *parameter);
            bool cabled = false;
            ofxOceanodeAbstractParameter* pin = nullptr;
            if(!outward) {
                cabled = graph->createConnection(*value, *parameter) != nullptr;
                pin = cabled ? pinOf(*macro, router->getNameParam().get()) : nullptr;
                if(!cabled) routerNode->deleteSelf();
                if(!wrapped) graph->endCanvasEdit();
            } else {
                // The router's edit first, then the cable's outside: undone the
                // other way round (the cable needs the pin).
                pin = pinOf(*macro, router->getNameParam().get());
                if(pin == nullptr) routerNode->deleteSelf();
                if(!wrapped) graph->endCanvasEdit();
                if(auto* outer = macro->getHostContainer(); outer != nullptr && pin != nullptr) {
                    outer->beginCanvasEdit();
                    cabled = outer->createConnection(*pin, *parameter) != nullptr;
                    outer->endCanvasEdit();
                }
                if(!cabled && pin != nullptr) {
                    if(!wrapped) graph->beginCanvasEdit();
                    routerNode->deleteSelf();
                    if(!wrapped) graph->endCanvasEdit();
                    pin = nullptr;
                }
            }
            if(pin == nullptr) { fail("\"" + parameter->getName() + "\" could not be cabled to a macro control."); continue; }
            // Its automation moves to the control (from where it is now: inside
            // the macro, when the graph was just wrapped).
            retargetEditedPaths({{container->getTimelineParameterPath(*parameter), container->getTimelineParameterPath(*pin)}});
            linkChannelAction(*sequence, canvasBefore);
            continue;
        }

        // Rename or remove: by its pin.
        auto* pin = container->findTimelineParameter(edit.path);
        auto* macro = pin == nullptr ? nullptr : dynamic_cast<ofxOceanodeNodeMacro*>(pin->getNodeModel());
        MacroControl control;
        if(macro != nullptr)
            for(const auto& candidate : macroControls(*macro)) if(candidate.pin == pin) control = candidate;
        if(control.router == nullptr) { fail("That macro control is gone."); continue; }
        if(edit.kind == Kind::Rename) {
            if(edit.text == pin->getName()) continue;
            if(pin->hasOutConnections()) {
                fail("\"" + pin->getName() + "\" keeps its parameter's name: a saved track macro cables it to the Piano Roll again by that name.");
                continue;
            }
            bool clash = reservedControlName(edit.text) || pinOf(*macro, edit.text) != nullptr;
            if(auto inside = macro->getContainer())
                for(auto* node : inside->getAllModules())
                    if(auto* router = dynamic_cast<abstractRouter*>(&node->getNodeModel()))
                        if(router->getNameParam().get() == edit.text) clash = true;
            if(clash) { fail("\"" + edit.text + "\" is taken, or names the notes, the channels or the audio."); continue; }
            const std::string oldName = control.router->getNameParam().get();
            control.router->getNameParam().set(edit.text);
            if(auto* renamed = pinOf(*macro, control.router->getNameParam().get()))
                retargetEditedPaths({{edit.path, container->getTimelineParameterPath(*renamed)}});
            // Undone with the timelines that play from it (a router's name is
            // no canvas edit).
            if(auto inside = macro->getContainer()) {
                const std::string canvasId = inside->getCanvasID();
                const std::string newName = control.router->getNameParam().get();
                for(auto& [ref, sequence] : allTimelineSequences())
                    for(const auto& track : sequence->tracks)
                        if(auto* node = channelNode(track); node != nullptr && node->getHostContainer() == inside.get()) {
                            beginTimelineEdit(*sequence);
                            if(auto& pending = sequenceHistories[sequence].pending)
                                pending->routerRenames.push_back({canvasId, oldName, newName});
                            break;
                        }
            }
            continue;
        }
        // Remove: what it drove keeps its value, and its automation when it
        // drove one parameter.
        std::map<std::string, std::string> back;
        if(control.drives.size() == 1) back[edit.path] = container->getTimelineParameterPath(*control.drives.front());
        auto inside = macro->getContainer();
        ofxOceanodeNode* routerNode = nullptr;
        if(inside != nullptr)
            for(auto* node : inside->getAllModules()) if(&node->getNodeModel() == control.router) routerNode = node;
        if(routerNode == nullptr) { fail("That macro control is gone."); continue; }
        // (A cable taken away gives its sink back the value it had before the
        // cable: each keeps the one it has now instead.)
        std::vector<std::function<void()>> keep;
        for(auto* driven : control.drives) {
            const std::string type = driven->valueType();
            if(type == typeid(float).name()) {
                auto& p = driven->cast<float>().getParameter(); const auto v = p.get(); keep.push_back([&p, v] { p.set(v); });
            } else if(type == typeid(int).name()) {
                auto& p = driven->cast<int>().getParameter(); const auto v = p.get(); keep.push_back([&p, v] { p.set(v); });
            } else if(type == typeid(bool).name()) {
                auto& p = driven->cast<bool>().getParameter(); const auto v = p.get(); keep.push_back([&p, v] { p.set(v); });
            } else if(type == typeid(std::vector<float>).name()) {
                auto& p = driven->cast<std::vector<float>>().getParameter(); const auto v = p.get(); keep.push_back([&p, v] { p.set(v); });
            } else if(type == typeid(std::vector<int>).name()) {
                auto& p = driven->cast<std::vector<int>>().getParameter(); const auto v = p.get(); keep.push_back([&p, v] { p.set(v); });
            }
        }
        // A pin cabled out: the cable's removal is an edit of the canvas
        // outside, recorded before the router's (undone after it: the cable
        // needs the pin back first).
        auto* outer = pin->hasOutConnections() ? macro->getHostContainer() : nullptr;
        if(outer != nullptr) outer->beginCanvasEdit();
        inside->beginCanvasEdit();
        if(outer != nullptr) {
            for(auto* cable : std::vector<ofxOceanodeAbstractConnection*>(pin->getOutConnections())) cable->deleteSelf();
            outer->endCanvasEdit();
        }
        routerNode->deleteSelf();
        inside->endCanvasEdit();
        for(auto& restore : keep) restore();
        retargetEditedPaths(back);
        linkChannelActionFor(inside.get(), canvasBefore);
    }
}

// ---- Combined undo of channel actions; Delete and Duplicate track ----

uint64_t ofxOceanodeTimelineManager::canvasSerial() const {
    return container == nullptr ? 0 : container->getCanvasHistorySerial();
}

ofxOceanodeNodeModel* ofxOceanodeTimelineManager::nodeAt(const std::string& canvas, const std::string& name) const {
    auto* host = container == nullptr ? nullptr : container->getContainerForCanvasID(canvas);
    if(host == nullptr) return nullptr;
    const auto& nodes = host->getParameterGroupNodesMap();
    const auto found = nodes.find(name);
    return found == nodes.end() || found->second == nullptr ? nullptr : &found->second->getNodeModel();
}

void ofxOceanodeTimelineManager::linkChannelAction(ofxOceanodeTimelineSequence& sequence, uint64_t canvasBefore,
                                                   const std::vector<SequenceSnapshot::StripOp>& strips) {
    if(replayingTimelineEdit) return;
    const uint64_t now = canvasSerial();
    if(now <= canvasBefore && strips.empty()) return;
    beginTimelineEdit(sequence);   // (closed and recorded by the editor, with the click)
    auto& history = sequenceHistories[&sequence];
    if(!history.pending) return;
    auto& pending = *history.pending;
    if(now > canvasBefore) {
        if(pending.canvasTo == 0) pending.canvasFrom = canvasBefore;
        pending.canvasTo = std::max(pending.canvasTo, now);
    }
    pending.stripOps.insert(pending.stripOps.end(), strips.begin(), strips.end());
}

void ofxOceanodeTimelineManager::linkChannelActionFor(const ofxOceanodeContainer* host, uint64_t canvasBefore) {
    if(host == nullptr || canvasSerial() <= canvasBefore) return;
    for(auto& [ref, sequence] : allTimelineSequences())
        for(const auto& track : sequence->tracks)
            if(auto* node = channelNode(track); node != nullptr && node->getHostContainer() == host) {
                linkChannelAction(*sequence, canvasBefore);
                break;
            }
}

bool ofxOceanodeTimelineManager::stepLinkedPatch(const SequenceSnapshot& entry, bool undo) {
    if(container == nullptr || (entry.canvasTo == 0 && entry.stripOps.empty() && entry.routerRenames.empty())) return true;
    // Macro controls renamed: their routers take the name back (or again).
    auto renames = entry.routerRenames;
    if(undo) std::reverse(renames.begin(), renames.end());
    for(const auto& rename : renames) {
        auto* inside = container->getContainerForCanvasID(rename[0]);
        if(inside == nullptr) continue;
        const std::string& from = undo ? rename[2] : rename[1];
        const std::string& to = undo ? rename[1] : rename[2];
        for(auto* node : inside->getAllModules())
            if(auto* router = dynamic_cast<abstractRouter*>(&node->getNodeModel()); router != nullptr && router->getNameParam().get() == from) {
                router->getNameParam().set(to);
                break;
            }
    }
    if(entry.canvasTo == 0 && entry.stripOps.empty()) return true;
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    // Its canvas edits must be the next ones to step, else the patch moved on.
    const auto inRange = [&](uint64_t serial) { return serial > entry.canvasFrom && serial <= entry.canvasTo; };
    if(entry.canvasTo > 0) {
        const uint64_t next = undo ? container->nextCanvasUndoSerial() : container->nextCanvasRedoSerial();
        if(!inRange(next)) {
            ofLogNotice("ofxOceanodeTimeline") << "Undo: the patch changed since this step; only the timeline steps.";
            return false;
        }
    }
    auto strip = [&](const SequenceSnapshot::StripOp& op, bool insert) {
        auto* mixer = provider == nullptr ? nullptr : nodeAt(op.canvas, op.mixer);
        if(mixer == nullptr) return;
        // (A bus or a return: always the last one.)
        if(op.kind != 0) {
            if(insert) provider->appendMixerStrip(*mixer, op.kind, op.state);
            // Only while it is still the last one: another added since (by
            // another timeline, or in the mixer's window) is not this step's.
            else if(op.index < 0 || op.index == provider->mixerStripCount(*mixer, op.kind) - 1)
                provider->removeLastMixerStrip(*mixer, op.kind);
            else ofLogNotice("ofxOceanodeTimeline") << "Undo: a bus or return was added after this one; it stays in the mixer.";
            return;
        }
        if(insert) provider->insertStrip(*mixer, op.index, op.state);
        else provider->removeStrip(*mixer, op.index);
    };
    // A strip the canvas edits cable into is there before they step; one
    // they leave unused goes after. Undo walks the action backwards.
    const auto& ops = entry.stripOps;
    if(undo) {
        for(auto it = ops.rbegin(); it != ops.rend(); ++it) if(!it->present) strip(*it, true);
    } else {
        for(const auto& op : ops) if(op.present) strip(op, true);
    }
    if(entry.canvasTo > 0)
        for(int guard = 0; guard < 64; ++guard) {
            const uint64_t next = undo ? container->nextCanvasUndoSerial() : container->nextCanvasRedoSerial();
            if(!inRange(next)) break;
            if(!(undo ? container->undoCanvasEdit() : container->redoCanvasEdit())) break;
        }
    if(undo) {
        for(auto it = ops.rbegin(); it != ops.rend(); ++it) if(it->present) strip(*it, false);
    } else {
        for(const auto& op : ops) if(!op.present) strip(op, false);
    }
    forgetChannelMemo();   // (strips moved: what the frame found is stale)
    return true;
}

void ofxOceanodeTimelineManager::requestDeleteChannelTrack(const TimelineRef& ref, const std::string& trackId) {
    pendingTrackRequests.push_back({normalizedRef(ref), trackId, false});
}

void ofxOceanodeTimelineManager::requestDuplicateChannelTrack(const TimelineRef& ref, const std::string& trackId) {
    pendingTrackRequests.push_back({normalizedRef(ref), trackId, true});
}

void ofxOceanodeTimelineManager::serviceTrackRequests() {
    if(pendingTrackRequests.empty() || container == nullptr) return;
    auto requests = std::move(pendingTrackRequests);
    pendingTrackRequests.clear();
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    for(const auto& request : requests) {
        auto* sequence = timelineFor(request.ref);
        auto* track = sequence == nullptr ? nullptr : getTrack(*sequence, request.trackId);
        if(track == nullptr) continue;
        auto* source = provider == nullptr ? nullptr : channelNode(*track);
        auto* mixer = source == nullptr ? nullptr : provider->channelMixer(*source);
        auto* mixerHost = mixer == nullptr ? nullptr : mixer->getHostContainer();
        const uint64_t before = canvasSerial();
        if(!request.duplicate && track->isMixerTrack()) {
            // A return track: its return goes too when it is the last one
            // (the strips' sends point at returns by place).
            std::vector<SequenceSnapshot::StripOp> strips;
            auto* shown = provider == nullptr ? nullptr : mixerOf(*track);
            const int kind = mixerKind(*track);
            if(shown != nullptr && kind == 2) {
                if(mixerIndexOf(*track) == provider->mixerStripCount(*shown, 2) - 1) {
                    SequenceSnapshot::StripOp op;
                    op.canvas = track->mixerCanvas;
                    op.mixer = track->mixerNode;
                    op.kind = 2;
                    op.index = mixerIndexOf(*track);
                    op.present = false;
                    provider->mixerStripState(*shown, 2, mixerIndexOf(*track), op.state);
                    if(provider->removeLastMixerStrip(*shown, 2)) strips.push_back(std::move(op));
                } else channelErrors.push_back("\"" + track->name + "\": its return stays in the mixer (only the last return can go).");
            }
            beginTimelineEdit(*sequence);
            removeTrack(*sequence, request.trackId);
            linkChannelAction(*sequence, before, strips);
            continue;
        }
        if(!request.duplicate) {
            // Delete: its graph, then its strip, then the track.
            std::vector<SequenceSnapshot::StripOp> strips;
            std::string error;
            if(source != nullptr && mixer != nullptr && mixerHost != nullptr) {
                const int index = provider->channelStrip(*source);
                SequenceSnapshot::StripOp op;
                op.canvas = mixerHost->getCanvasID();
                op.mixer = mixer->getParameterGroup().getEscapedName();
                op.index = index;
                op.present = false;
                provider->stripState(*mixer, index, op.state);
                if(provider->removeChannel(*source, error)) {
                    if(index >= 0 && provider->removeStrip(*mixer, index)) strips.push_back(std::move(op));
                } else channelErrors.push_back(error);
            } else if(source != nullptr || track->isChannelTrack()) {
                channelErrors.push_back("\"" + track->name + "\": its graph reaches no mixer, so only the track was deleted.");
            }
            beginTimelineEdit(*sequence);
            removeTrack(*sequence, request.trackId);
            linkChannelAction(*sequence, before, strips);
            continue;
        }
        // Duplicate: the track first (its name), then its graph.
        beginTimelineEdit(*sequence);
        const std::string copyId = duplicateTrack(*sequence, request.trackId);
        auto* copy = copyId.empty() ? nullptr : getTrack(*sequence, copyId);
        if(copy == nullptr) continue;
        if(source == nullptr || mixer == nullptr) {
            channelErrors.push_back("\"" + copy->name + "\" plays the same nodes: its graph reaches no mixer to copy.");
            continue;
        }
        const auto countsBefore = mixerStrips(*this);
        std::vector<std::pair<ofxOceanodeNodeModel*, ofxOceanodeNodeModel*>> copies;
        std::string error;
        auto* fresh = provider->duplicateChannel(*source, copy->name, copy->color, copies, error);
        copy = getTrack(*sequence, copyId);
        if(fresh == nullptr || copy == nullptr) {
            if(!error.empty()) channelErrors.push_back(error);
            linkChannelAction(*sequence, before);
            continue;
        }
        // The copy's paths: each copied node's (and inside a copied macro, its canvas's).
        auto prefix = [](const std::string& canvas) {
            return canvas.empty() || canvas == "Canvas" || canvas == "0" ? std::string() : canvas + "::";
        };
        std::vector<std::pair<std::string, std::string>> moves;   // old prefix -> new prefix
        for(const auto& [old, made] : copies) {
            auto* oldHost = old->getHostContainer();
            auto* newHost = made->getHostContainer();
            if(oldHost == nullptr || newHost == nullptr) continue;
            moves.emplace_back(prefix(oldHost->getCanvasID()) + old->getParameterGroup().getEscapedName() + "/",
                               prefix(newHost->getCanvasID()) + made->getParameterGroup().getEscapedName() + "/");
            auto* oldMacro = dynamic_cast<ofxOceanodeNodeMacro*>(old);
            auto* newMacro = dynamic_cast<ofxOceanodeNodeMacro*>(made);
            if(oldMacro != nullptr && newMacro != nullptr && oldMacro->getContainer() && newMacro->getContainer()) {
                const std::string from = oldMacro->getContainer()->getCanvasID(), to = newMacro->getContainer()->getCanvasID();
                moves.emplace_back(from + "::", to + "::");
                moves.emplace_back(from + " / ", to + " / ");
            }
        }
        auto moved = [&](const std::string& path) {
            for(const auto& [from, to] : moves)
                if(path.compare(0, from.size(), from) == 0) return to + path.substr(from.size());
            return path;
        };
        for(auto& binding : copy->bindings) binding.parameterPath = moved(binding.parameterPath);
        for(auto& clip : copy->clips)
            for(auto& lane : clip.lanes) {
                std::decay_t<decltype(lane.targetProbability)> renamed;
                for(const auto& [path, chance] : lane.targetProbability) renamed[moved(path)] = chance;
                lane.targetProbability = std::move(renamed);
            }
        copy->channelSource = fresh->getParameterGroup().getEscapedName();
        copy->channelCanvas = fresh->getHostContainer() != nullptr ? fresh->getHostContainer()->getCanvasID() : std::string();
        invalidateEvaluationIndexes();
        invalidateSchedule();
        // A strip it added: taken out again by undo.
        const auto strips = appendedStripsOf(countsBefore, mixerStrips(*this));
        linkChannelAction(*sequence, before, strips);
        CreatedChannel created;
        created.ref = request.ref;
        created.trackId = copyId;
        createdChannels.push_back(std::move(created));
    }
}

// ---- Channel tracks from tracks and nodes made by hand ----

namespace {
// The node whose sound a played node makes (a Piano Roll's synth), when it
// reaches a mixer strip; nullptr when not.
ofxOceanodeNodeModel* soundReachingMixer(ofxOceanodeNodeModel& played) {
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    if(provider == nullptr) return nullptr;
    auto* sound = provider->soundSource(played);
    if(sound == nullptr) sound = &played;
    return provider->channelMixer(*sound) != nullptr && provider->channelStrip(*sound) >= 0 ? sound : nullptr;
}
}

bool ofxOceanodeTimelineManager::canAdoptChannel(ofxOceanodeNodeModel& node) const {
    return soundReachingMixer(node) != nullptr;
}

void ofxOceanodeTimelineManager::requestAdoptChannel(const TimelineRef& ref, ofxOceanodeNodeModel& node, bool route) {
    auto* host = node.getHostContainer();
    if(host == nullptr) return;
    pendingAdoptions.push_back({normalizedRef(ref), host->getCanvasID(), node.getParameterGroup().getEscapedName(), route});
}

bool ofxOceanodeTimelineManager::canRouteChannel(ofxOceanodeNodeModel& node) const {
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    ofxOceanodeTimelineInstrument instrument;
    if(provider == nullptr || !node.getTimelineInstrument(instrument) || soundReachingMixer(node) != nullptr) return false;
    auto* sound = provider->soundSource(node);
    if(sound == nullptr) sound = &node;
    return sound->getHostContainer() != nullptr;
}

std::string ofxOceanodeTimelineManager::adoptChannel(const TimelineRef& ref, ofxOceanodeNodeModel& node, std::string& error, bool route) {
    auto* sequence = timelineFor(ref);
    ofxOceanodeTimelineInstrument instrument;
    if(sequence == nullptr) { error = "The timeline is gone."; return {}; }
    if(!node.getTimelineInstrument(instrument)) { error = "It takes no notes."; return {}; }
    auto* sound = soundReachingMixer(node);
    const uint64_t canvasBefore = canvasSerial();
    const auto stripsBefore = mixerStrips(*this);
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    if(sound == nullptr && route && provider != nullptr) {
        auto* source = provider->soundSource(node);
        if(source == nullptr) source = &node;
        beginTimelineEdit(*sequence);
        if(!provider->routeToMixer(*source, node.getParameterGroup().getName(), ofColor(160), projectChannels, error)) return {};
        sound = soundReachingMixer(node);
    }
    if(sound == nullptr) {
        if(error.empty()) error = "Its sound reaches no mixer strip: patch it into a Mixer Pro first.";
        return {};
    }
    beginTimelineEdit(*sequence);
    const std::string trackId = createInstrumentTrack(*sequence, node.getParameterGroup().getName(), instrument, 0.0,
                                                      beatsPerBarOf(*sequence));
    auto* track = trackId.empty() ? nullptr : getTrack(*sequence, trackId);
    if(track == nullptr) { error = "Its track could not be made."; return {}; }
    track->channelSource = sound->getParameterGroup().getEscapedName();
    track->channelCanvas = sound->getHostContainer() != nullptr ? sound->getHostContainer()->getCanvasID() : std::string();
    syncChannelStrip(*track);
    linkChannelAction(*sequence, canvasBefore, appendedStripsOf(stripsBefore, mixerStrips(*this)));   // (the routing: the same step)
    return trackId;
}

bool ofxOceanodeTimelineManager::setChannelTrack(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, bool channel,
                                                 std::string& error) {
    auto* track = getTrack(sequence, trackId);
    if(track == nullptr) { error = "The track is gone."; return false; }
    if(!channel) {
        if(!track->isChannelTrack()) return true;
        beginTimelineEdit(sequence);
        track = getTrack(sequence, trackId);
        track->channelSource.clear();
        track->channelCanvas.clear();
        return true;
    }
    if(track->isChannelTrack()) return true;
    // Its instrument: the node its notes' gate (or pitch) drives.
    ofxOceanodeNodeModel* played = nullptr;
    if(!track->noteGroups.empty() && container != nullptr)
        for(const auto* id : {&track->noteGroups.front().gateBindingId, &track->noteGroups.front().pitchBindingId})
            for(const auto& binding : track->bindings)
                if(played == nullptr && binding.id == *id && !binding.parameterPath.empty())
                    if(auto* parameter = container->findTimelineParameter(binding.parameterPath)) played = parameter->getNodeModel();
    if(played == nullptr) { error = "It plays no instrument."; return false; }
    auto* sound = soundReachingMixer(*played);
    if(sound == nullptr) { error = "Its instrument's sound reaches no mixer strip: patch it into a Mixer Pro first."; return false; }
    beginTimelineEdit(sequence);
    track = getTrack(sequence, trackId);
    track->channelSource = sound->getParameterGroup().getEscapedName();
    track->channelCanvas = sound->getHostContainer() != nullptr ? sound->getHostContainer()->getCanvasID() : std::string();
    syncChannelStrip(*track);
    return true;
}

std::string ofxOceanodeTimelineManager::syncStripSelection(ofxOceanodeTimelineSequence& sequence, const std::string& selected,
                                                          bool highlight) {
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    if(provider == nullptr) return {};
    // The mixers its channel tracks play into (by their sound node: cheap).
    std::set<ofxOceanodeNodeModel*> mixers;
    ofxOceanodeNodeModel* selectedMixer = nullptr;
    int selectedStrip = -1;
    for(const auto& track : sequence.tracks) {
        auto* node = channelNode(track);
        auto* mixer = node == nullptr ? nullptr : channelMixerOf(*node);
        if(mixer == nullptr) continue;
        mixers.insert(mixer);
        if(track.id == selected) { selectedMixer = mixer; selectedStrip = channelStripOf(*node); }
    }
    std::string clicked;
    for(auto* mixer : mixers) {
        if(highlight) {
            const int strip = mixer == selectedMixer ? selectedStrip : -1;
            auto& sent = highlightedStrips[mixer];
            if(sent != strip + 1) { provider->setHighlightedStrip(*mixer, strip); sent = strip + 1; }
        }
        const int taken = provider->takeClickedStrip(*mixer);
        if(taken < 0 || !clicked.empty()) continue;
        for(const auto& track : sequence.tracks)
            if(auto* node = channelNode(track); node != nullptr && channelMixerOf(*node) == mixer &&
               channelStripOf(*node) == taken) { clicked = track.id; break; }
    }
    return clicked;
}
