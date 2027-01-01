//
//  ofxOceanodeTimelineMixerTracks.inl
//  ofxOceanodeTimeline
//
//  Mixer tracks: returns, groups and the master; the Song macro's controls
//  and a track's chance controls, serviced with them.
//  Part of ofxOceanodeTimelineMacroSequences.cpp (it uses that file's
//  includes and helpers), included from it. Not compiled on its own.
//

// ---- Mixer tracks: returns, groups, the master ----

ofxOceanodeNodeModel* ofxOceanodeTimelineManager::mixerOf(const ofxOceanodeTimelineTrack& track) const {
    if(!track.isMixerTrack()) return nullptr;
    return nodeAt(track.mixerCanvas, track.mixerNode);
}

std::vector<std::pair<int, std::string>> ofxOceanodeTimelineManager::returnsFor(const ofxOceanodeTimelineTrack& track) const {
    std::vector<std::pair<int, std::string>> returns;
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    auto* source = provider == nullptr ? nullptr : channelNode(track);
    auto* mixer = source == nullptr ? nullptr : channelMixerOf(*source);
    if(mixer == nullptr) return returns;
    const int count = provider->mixerStripCount(*mixer, 2);
    for(int index = 0; index < count; ++index) {
        std::string name = "Aux " + std::to_string(index + 1);
        for(const auto& entry : allTimelineSequences())
            for(const auto& other : entry.second->tracks)
                if(other.mixerRole == "return" && mixerIndexOf(other) == index && mixerOf(other) == mixer) name = other.name;
        returns.emplace_back(index, name);
    }
    return returns;
}

bool ofxOceanodeTimelineManager::isChanceControlName(const std::string& name) {
    namespace chance = ofxOceanodeTimelineChanceControls;
    return name == chance::kChance || name == chance::kLevelChance || name == chance::kRelation || name == chance::kClipChance;
}

void ofxOceanodeTimelineManager::requestChanceControls(const TimelineRef& ref, const std::string& trackId) {
    if(container == nullptr) return;
    MacroControlEdit edit;
    edit.kind = MacroControlEdit::Kind::Chance;
    edit.ref = normalizedRef(ref);
    edit.trackId = trackId;
    pendingMacroControlEdits.push_back(std::move(edit));
}

static const std::string* chanceControlPath(const std::string& name, const std::string& chance, const std::string& level,
                                            const std::string& relation, const std::string& clip) {
    namespace controls = ofxOceanodeTimelineChanceControls;
    return name == controls::kChance ? &chance : name == controls::kLevelChance ? &level : name == controls::kRelation ? &relation
         : name == controls::kClipChance ? &clip : nullptr;
}

bool ofxOceanodeTimelineManager::trackChanceControl(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                    const char* name, float& value) const {
    const auto& owner = primary != nullptr ? *primary : *this;
    for(const auto& paths : owner.chanceControlPaths) {
        if(paths.sequence != &sequence || paths.trackId != trackId) continue;
        const auto* path = chanceControlPath(name, paths.chance, paths.level, paths.relation, paths.clip);
        auto* parameter = path == nullptr || path->empty() ? nullptr : owner.findParameterCached(*path);
        if(parameter == nullptr || parameter->valueType() != typeid(float).name()) return false;
        value = ofxOceanodeTimelineChanceControls::unit(parameter->cast<float>().getParameter().get());
        return true;
    }
    return false;
}

ofxOceanodeAbstractParameter* ofxOceanodeTimelineManager::trackChanceParameter(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                                               const char* name) const {
    const auto& owner = primary != nullptr ? *primary : *this;
    for(const auto& paths : owner.chanceControlPaths) {
        if(paths.sequence != &sequence || paths.trackId != trackId) continue;
        const auto* path = chanceControlPath(name, paths.chance, paths.level, paths.relation, paths.clip);
        return path == nullptr || path->empty() ? nullptr : owner.findParameterCached(*path);
    }
    return nullptr;
}

ofxOceanodeAbstractParameter* ofxOceanodeTimelineManager::dialogueKnob(const ofxOceanodeTimelineSequence& sequence, const char* name) const {
    const auto& owner = primary != nullptr ? *primary : *this;
    const auto& routers = std::string(name) == "Silence" ? owner.silenceRouterPaths : owner.densityRouterPaths;
    for(const auto& router : routers)
        if(router.first == &sequence) return router.second.empty() ? nullptr : owner.findParameterCached(router.second);
    return nullptr;
}

void ofxOceanodeTimelineManager::requestDialogueKnob(const TimelineRef& ref, const char* name) {
    auto& owner = primary != nullptr ? *primary : *this;
    owner.pendingDialogueKnobs.emplace_back(normalizedRef(ref), name);
}

bool ofxOceanodeTimelineManager::setTrackChanceControl(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                       const char* name, float value) {
    auto& owner = primary != nullptr ? *primary : *this;
    for(const auto& paths : owner.chanceControlPaths) {
        if(paths.sequence != &sequence || paths.trackId != trackId) continue;
        const auto* path = chanceControlPath(name, paths.chance, paths.level, paths.relation, paths.clip);
        auto* parameter = path == nullptr || path->empty() ? nullptr : owner.findParameterCached(*path);
        if(parameter == nullptr || parameter->valueType() != typeid(float).name()) return false;
        parameter->cast<float>().getParameter() = ofClamp(value, 0.0f, 1.0f);
        return true;
    }
    return false;
}

void ofxOceanodeTimelineManager::serviceChanceControls() {
    namespace chance = ofxOceanodeTimelineChanceControls;
    if(container == nullptr || primary != nullptr) return;   // (the primary publishes; its engines read)
    // Which pins: found again when the patch changes, or the channel tracks.
    const auto sequences = allTimelineSequences();
    uint64_t signature = 1469598103934665603ULL;
    auto mix = [&signature](const std::string& text) { for(unsigned char c : text) { signature ^= c; signature *= 1099511628211ULL; } signature ^= 0xff; signature *= 1099511628211ULL; };
    for(const auto& entry : sequences)
        for(const auto& track : entry.second->tracks)
            if(track.isChannelTrack()) { mix(track.id); mix(track.channelCanvas); mix(track.channelSource); }
    // Every channel track that has a macro carries the chance controls: a track made before
    // they existed, or by a preset, gets them here (the track's menu made them on request only).
    // Asked once per track, and only after the patch stood still for two looks, so nothing is
    // added while a preset is still loading. A track with no macro keeps its graph as it is:
    // "Add chance controls" in its pad's menu wraps it.
    if(ofGetFrameNum() % 120 == 0) {
        const uint64_t now = nodeGraphGeneration();
        if(now == chanceAutoGeneration && !isEditLocked()) {
            for(const auto& entry : sequences)
                for(const auto& track : entry.second->tracks) {
                    if(!track.isChannelTrack()) continue;
                    auto* macro = trackMacro(track);
                    if(macro == nullptr || channelNode(track) == nullptr) continue;
                    bool all = true;
                    for(const char* name : {chance::kChance, chance::kLevelChance, chance::kRelation, chance::kClipChance})
                        all = all && pinOf(*macro, name) != nullptr;
                    if(all) continue;
                    if(!chanceAutoAsked.insert(track.channelCanvas + "|" + track.channelSource + "|" + track.id).second) continue;
                    requestChanceControls(entry.first, track.id);
                }
        }
        chanceAutoGeneration = now;
    }
    // A Dialogue knob asked for from the panel: a float router in the timeline's canvas, at 1.
    if(!pendingDialogueKnobs.empty()) {
        const auto asked = std::move(pendingDialogueKnobs);
        pendingDialogueKnobs.clear();
        for(const auto& [ref, name] : asked) {
            auto* canvas = canvasContainer(ref.canvas);
            if(canvas == nullptr || isEditLocked() || (name != "Density" && name != "Silence")) continue;
            bool there = false;
            float left = 0.0f, top = 0.0f;
            bool any = false;
            for(auto* node : canvas->getAllModules()) {
                const auto at = node->getNodeGui().getPosition();
                left = any ? std::min(left, at.x) : at.x;
                top = any ? std::min(top, at.y) : at.y;
                any = true;
                if(auto* knob = dynamic_cast<::router<float>*>(&node->getNodeModel())) there = there || knob->getNameParam().get() == name;
            }
            if(there) continue;
            canvas->beginCanvasEdit();
            auto* node = canvas->createNodeFromName("Router f");
            auto* made = node == nullptr ? nullptr : dynamic_cast<::router<float>*>(&node->getNodeModel());
            if(made == nullptr) {
                if(node != nullptr) node->deleteSelf();
            } else {
                // Left of everything, Silence under Density.
                node->getNodeGui().setPosition(glm::vec2(left - 320.0f, top + (name == "Silence" ? 130.0f : 0.0f)));
                made->getNameParam().set(name);
                made->getMin().set(0.0f);
                made->getMax().set(name == "Density" ? 2.0f : 1.0f);
                made->getValue().set(1.0f);
            }
            canvas->endCanvasEdit();
            chanceControlsGeneration = 0;   // (found at this update)
        }
    }
    const uint64_t generation = nodeGraphGeneration();
    if(generation != chanceControlsGeneration || signature != chanceControlsSignature || ofGetFrameNum() % 120 == 0) {
        chanceControlsGeneration = generation;
        chanceControlsSignature = signature;
        chanceControlPaths.clear();
        for(const auto& entry : sequences)
            for(const auto& track : entry.second->tracks) {
                if(!track.isChannelTrack()) continue;
                auto* macro = trackMacro(track);
                if(macro == nullptr) continue;
                ChanceControlPaths paths;
                auto pathOf = [&](const char* name) {
                    auto* pin = pinOf(*macro, name);
                    return pin == nullptr || pin->valueType() != typeid(float).name() ? std::string() : container->getTimelineParameterPath(*pin);
                };
                paths.chance = pathOf(chance::kChance);
                paths.level = pathOf(chance::kLevelChance);
                paths.relation = pathOf(chance::kRelation);
                paths.clip = pathOf(chance::kClipChance);
                if(paths.chance.empty() && paths.level.empty() && paths.relation.empty() && paths.clip.empty()) continue;
                paths.key = chance::trackKey(track.channelCanvas, track.channelSource);
                paths.trackId = track.id;
                paths.sequence = entry.second;
                chanceControlPaths.push_back(std::move(paths));
            }
        // Each timeline's Density router: a float router named "Density" in the canvas the timeline lives in.
        // (and its Silence router, which multiplies the Silence's Chance)
        densityRouterPaths.clear();
        silenceRouterPaths.clear();
        for(const auto& entry : sequences) {
            auto* canvas = canvasContainer(entry.first.canvas);
            if(canvas == nullptr) continue;
            bool density = false, silence = false;
            for(auto* node : canvas->getAllModules()) {
                auto* knob = dynamic_cast<::router<float>*>(&node->getNodeModel());
                if(knob == nullptr) continue;
                const std::string name = knob->getNameParam().get();
                const bool isDensity = name == "Density" && !density, isSilence = name == "Silence" && !silence;
                if(!isDensity && !isSilence) continue;
                auto* value = routerValueOf(*knob);
                if(value == nullptr || value->valueType() != typeid(float).name()) continue;
                if(isDensity) { densityRouterPaths.emplace_back(entry.second, container->getTimelineParameterPath(*value)); density = true; }
                else { silenceRouterPaths.emplace_back(entry.second, container->getTimelineParameterPath(*value)); silence = true; }
            }
        }
    }
    // The live Density of each timeline (1 without a router): it multiplies the Dialogue's Amount.
    {
        bool moved = false;
        for(const auto& entry : sequences) {
            float live = 1.0f;
            for(const auto& router : densityRouterPaths) {
                if(router.first != entry.second) continue;
                auto* parameter = router.second.empty() ? nullptr : findParameterCached(router.second);
                if(parameter != nullptr && parameter->valueType() == typeid(float).name()) {
                    const float value = parameter->cast<float>().getParameter().get();
                    live = std::isfinite(value) ? ofClamp(value, 0.0f, 2.0f) : 1.0f;
                }
            }
            float quiet = 1.0f;
            for(const auto& router : silenceRouterPaths) {
                if(router.first != entry.second) continue;
                auto* parameter = router.second.empty() ? nullptr : findParameterCached(router.second);
                if(parameter != nullptr && parameter->valueType() == typeid(float).name()) {
                    const float value = parameter->cast<float>().getParameter().get();
                    quiet = std::isfinite(value) ? ofClamp(value, 0.0f, 1.0f) : 1.0f;
                }
            }
            if(entry.second->turns.density.live == live && entry.second->turns.silence.live == quiet) continue;
            entry.second->turns.density.live = live;
            entry.second->turns.silence.live = quiet;
            moved = true;
        }
        // (Every roll remembered is of the old value; the players' copies take it in syncPlayer.)
        if(moved) {
            playback.clearRolls();
            ++rollRevision;
            invalidateSchedule();
        }
    }
    std::unordered_map<std::string, chance::Values> tracks;
    std::unordered_map<std::string, float> valueLanes, noteLanes, clipChances;
    for(const auto& paths : chanceControlPaths) {
        auto read = [&](const std::string& path) {
            auto* parameter = path.empty() ? nullptr : findParameterCached(path);
            return parameter == nullptr || parameter->valueType() != typeid(float).name() ? 1.0f : chance::unit(parameter->cast<float>().getParameter().get());
        };
        chance::Values values;
        values.chance = read(paths.chance);
        values.level = read(paths.level);
        values.relation = read(paths.relation);
        values.clip = read(paths.clip);
        if(values.neutral()) continue;
        tracks[paths.key] = values;
        if(values.level >= 1.0f && values.clip >= 1.0f) continue;
        // Its lanes: the level lanes by their own chance, the rolls by their generator's shape.
        const ofxOceanodeTimelineTrack* track = nullptr;
        for(const auto& entry : sequences)
            if(entry.second == paths.sequence) track = getTrack(*entry.second, paths.trackId);
        if(track == nullptr) continue;
        auto add = [&](const std::vector<ofxOceanodeTimelineClip>& clips) {
            for(const auto& clip : clips) {
                // (Where the track cuts phrases of its own, the knob scales the phrase's chance instead: pianoClipHeldBack.)
                if(values.clip < 1.0f && !track->ownPhrases()) clipChances[clip.id] = values.clip;
                if(values.level >= 1.0f) continue;
                for(const auto& lane : clip.lanes) {
                    if(lane.type == ofxOceanodeTimelineLaneType::PianoRoll) noteLanes[lane.id] = values.level;
                    else if(lane.type != ofxOceanodeTimelineLaneType::DrumGrid) valueLanes[lane.id] = values.level;
                }
            }
        };
        add(track->clips);
        for(const auto& stored : track->patternClips) add(stored.second);
    }
    if(chance::publish(std::move(tracks), std::move(valueLanes), std::move(noteLanes), std::move(clipChances))) {
        playback.clearRolls();
        playback.chanceSerial = chance::serial();
        invalidateSchedule();
    }
}

void ofxOceanodeTimelineManager::serviceSongControls() {
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    if(provider == nullptr) {
        switchedOffTracks.clear();
        return;
    }
    // Each canvas with timelines: its Song's controls, and the timelines on
    // it in order (the first with channel tracks is the Song's: its tempo).
    std::map<std::string, std::vector<std::pair<TimelineRef, ofxOceanodeTimelineSequence*>>> byCanvas;
    for(const auto& entry : allTimelineSequences()) byCanvas[entry.first.canvas].push_back(entry);
    std::set<std::string> off;
    std::set<std::string> songs, patternSongs;
    for(const auto& [canvasId, timelines] : byCanvas) {
        auto* canvas = canvasContainer(canvasId);
        if(canvas == nullptr) continue;
        const auto controls = provider->songControls(*canvas);
        if(controls.bpm == nullptr && controls.trackSwitch == nullptr && controls.pattern == nullptr) continue;
        // Track Switch: index i is the i-th channel track of these timelines,
        // in track order (folders, buses, returns and plain tracks not counted).
        if(controls.trackSwitch != nullptr && controls.trackSwitch->valueType() == typeid(std::vector<int>).name()) {
            const auto& switches = controls.trackSwitch->cast<std::vector<int>>().getParameter().get();
            size_t index = 0;
            for(const auto& [ref, sequence] : timelines)
                for(const auto& track : sequence->tracks) {
                    if(!track.isChannelTrack()) continue;
                    if(index < switches.size() && switches[index] == 0) off.insert(channelKey(track));
                    ++index;
                }
        }
        // Pattern: the pattern of the Song's timeline (the first with channel
        // tracks), shown from 1. A change of the control switches it; a switch
        // elsewhere (the toolbar, an undo) is shown on it.
        if(controls.pattern != nullptr && controls.pattern->valueType() == typeid(int).name()) {
            ofxOceanodeTimelineSequence* songSequence = nullptr;
            for(const auto& [ref, sequence] : timelines)
                if(std::any_of(sequence->tracks.begin(), sequence->tracks.end(), [](const auto& t) { return t.isChannelTrack(); })) {
                    songSequence = sequence;
                    break;
                }
            if(songSequence == nullptr) songSequence = timelines.front().second;
            auto& control = controls.pattern->cast<int>().getParameter();
            patternSongs.insert(canvasId);
            auto show = [&]() {
                control.set(std::clamp(songSequence->pattern + 1, control.getMin(), control.getMax()));
                songPatternSeen[canvasId] = {control.get(), songSequence->pattern};
            };
            const auto seen = songPatternSeen.find(canvasId);
            if(seen == songPatternSeen.end()) show();   // first sight: the timeline's pattern stands
            else if(control.get() != seen->second.control) {
                setPattern(*songSequence, control.get() - 1);
                songPatternSeen[canvasId] = {control.get(), songSequence->pattern};
            } else if(songSequence->pattern != seen->second.pattern) show();
        }
        if(controls.bpm == nullptr || controls.bpm->valueType() != typeid(float).name()) continue;
        // BPM: the tempo of the Song's timeline.
        const TimelineRef* songRef = nullptr;
        for(const auto& [ref, sequence] : timelines)
            if(std::any_of(sequence->tracks.begin(), sequence->tracks.end(), [](const auto& t) { return t.isChannelTrack(); })) {
                songRef = &ref;
                break;
            }
        if(songRef == nullptr) songRef = &timelines.front().first;
        auto* sequence = timelineFor(*songRef);
        if(sequence == nullptr) continue;
        // Where its tempo is set, and whether it is set by hand at all (not a
        // dependent timeline's host, a BPM lane, an external clock or a ratio
        // of the clock's): then the control only shows it.
        const auto source = clockSourceOf(*songRef);
        auto* root = ofxOceanodeShared::getRootContainer();
        float tempo = 0.0f;
        bool settable = false;
        if(source == ClockSource::Free) {
            const auto& play = sequence->play;
            const auto transport = transportFor(*songRef);
            tempo = transport != nullptr ? transport->getState().bpm : play.bpm;
            settable = !play.bpmAutomationEnabled && !play.followClockTempo;
            if(settable) tempo = play.bpm;
        } else if(source == ClockSource::Global && root != nullptr) {
            const auto transport = root->getTransport();
            tempo = root->getTransportState().bpm;
            settable = !(transport != nullptr && transport->hasExternalClock()) && !isBpmAutomationEnabled();
        } else {
            const auto transport = transportFor(*songRef);
            tempo = transport != nullptr ? transport->getState().bpm : 0.0f;
        }
        auto& bpm = controls.bpm->cast<float>().getParameter();
        songs.insert(canvasId);
        auto seen = songTempoSeen.find(canvasId);
        auto showTempo = [&]() {
            if(tempo > 0.0f) bpm.set(ofClamp(tempo, bpm.getMin(), bpm.getMax()));
            songTempoSeen[canvasId] = {bpm.get(), tempo};
        };
        // First sight (a project loaded, a Song made): the tempo stands.
        if(seen == songTempoSeen.end()) { showTempo(); continue; }
        constexpr float kSame = 1.0e-3f;
        if(std::abs(bpm.get() - seen->second.control) > kSame) {
            // The control moved (a cable, a hand on the pin): the tempo follows.
            const float wanted = ofClamp(bpm.get(), 1.0f, 999.0f);
            if(!settable) { showTempo(); continue; }
            if(source == ClockSource::Free) {
                auto settings = sequence->play;
                settings.bpm = wanted;
                setPlaySettings(*songRef, settings);
            } else if(root != nullptr) {
                // (Not retimed: a control may glide, every frame a new tempo.)
                root->setBpm(wanted, false);
            }
            seen->second = {bpm.get(), wanted};
        } else if(tempo > 0.0f && std::abs(tempo - seen->second.tempo) > kSame) {
            // The tempo moved elsewhere (the toolbar, a tap, a lane): shown.
            showTempo();
        }
    }
    // Songs gone: seen afresh when they come back.
    for(auto it = songTempoSeen.begin(); it != songTempoSeen.end();)
        it = songs.count(it->first) > 0 ? std::next(it) : songTempoSeen.erase(it);
    for(auto it = songPatternSeen.begin(); it != songPatternSeen.end();)
        it = patternSongs.count(it->first) > 0 ? std::next(it) : songPatternSeen.erase(it);
    switchedOffTracks = std::move(off);
}

void ofxOceanodeTimelineManager::requestMixerTrack(const TimelineRef& ref, const std::string& role) {
    pendingMixerTracks.push_back({normalizedRef(ref), role, std::string(), true});
}

void ofxOceanodeTimelineManager::requestGroupFolder(const TimelineRef& ref, const std::string& folderId, bool group) {
    pendingMixerTracks.push_back({normalizedRef(ref), "group", folderId, group});
}

void ofxOceanodeTimelineManager::serviceMixerTracks() {
    if(pendingMixerTracks.empty()) return;
    auto requests = std::move(pendingMixerTracks);
    pendingMixerTracks.clear();
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    for(const auto& request : requests) {
        auto* sequence = timelineFor(request.ref);
        auto* canvas = canvasContainer(request.ref.canvas);
        if(provider == nullptr || sequence == nullptr || canvas == nullptr) continue;
        const uint64_t before = canvasSerial();
        auto* mixer = provider->songMixer(*canvas, true, projectChannels);
        auto* host = mixer == nullptr ? nullptr : mixer->getHostContainer();
        if(mixer == nullptr || host == nullptr) { channelErrors.push_back("The Song's mixer could not be made."); continue; }
        auto point = [&](ofxOceanodeTimelineTrack& track, const std::string& role, int index) {
            track.mixerRole = role;
            track.mixerIndex = index;
            track.mixerCanvas = host->getCanvasID();
            track.mixerNode = mixer->getParameterGroup().getEscapedName();
            mixerIndexMoves.erase(mixerMoveKey(track));   // (a strip made now is where it says)
        };
        std::vector<SequenceSnapshot::StripOp> strips;
        auto added = [&](int kind, int index) {
            SequenceSnapshot::StripOp op;
            op.canvas = host->getCanvasID();
            op.mixer = mixer->getParameterGroup().getEscapedName();
            op.kind = kind;
            op.index = index;
            op.present = true;
            provider->mixerStripState(*mixer, kind, index, op.state);
            strips.push_back(std::move(op));
        };
        if(!request.folderId.empty()) {
            auto* folder = getTrack(*sequence, request.folderId);
            if(folder == nullptr || !folder->isFolder) continue;
            beginTimelineEdit(*sequence);
            if(request.group && !folder->isMixerTrack()) {
                const int index = provider->addMixerStrip(*mixer, 1, folder->name, folder->color);
                if(index < 0) { channelErrors.push_back("The mixer has no room for another group."); continue; }
                added(1, index);
                point(*getTrack(*sequence, request.folderId), "group", index);
            } else if(!request.group && folder->mixerRole == "group") {
                // Its bus goes when it is the last; its tracks play into the master again.
                if(mixerIndexOf(*folder) == provider->mixerStripCount(*mixer, 1) - 1) {
                    SequenceSnapshot::StripOp op;
                    op.canvas = host->getCanvasID();
                    op.mixer = mixer->getParameterGroup().getEscapedName();
                    op.kind = 1;
                    op.index = mixerIndexOf(*folder);
                    op.present = false;
                    provider->mixerStripState(*mixer, 1, mixerIndexOf(*folder), op.state);
                    // (Its tracks first back to the master: no strip points past the last bus.)
                    mixerSyncFrame = 0;
                    folder->mixerRole.clear();
                    syncMixerTracks();
                    if(provider->removeLastMixerStrip(*mixer, 1)) strips.push_back(std::move(op));
                } else channelErrors.push_back("\"" + folder->name + "\": its bus stays in the mixer (only the last bus can go); "
                                               "its tracks play into the master again.");
                auto* again = getTrack(*sequence, request.folderId);
                again->mixerRole.clear();
                again->mixerIndex = -1;
                again->mixerCanvas.clear();
                again->mixerNode.clear();
            }
            linkChannelAction(*sequence, before, strips);
            mixerSyncFrame = 0;
            continue;
        }
        if(request.role == "master") {
            for(const auto& track : sequence->tracks)
                if(track.mixerRole == "master") { mixer = nullptr; break; }
            if(mixer == nullptr) continue;   // one per timeline
            beginTimelineEdit(*sequence);
            const auto id = createTrack(*sequence, "Master");
            if(auto* track = getTrack(*sequence, id)) {
                point(*track, "master", 0);
                track->color = ofColor(200, 200, 205);
            }
            linkChannelAction(*sequence, before);
            CreatedChannel created; created.ref = request.ref; created.trackId = id;
            createdChannels.push_back(std::move(created));
            continue;
        }
        if(request.role == "return") {
            const int count = provider->mixerStripCount(*mixer, 2);
            const std::string name = "Reverb" + (count > 0 ? " " + std::to_string(count + 1) : std::string());
            const ofColor color(90, 170, 220);
            const int index = provider->addMixerStrip(*mixer, 2, name, color);
            if(index < 0) { channelErrors.push_back("The mixer has no room for another return (4 at most)."); continue; }
            added(2, index);
            beginTimelineEdit(*sequence);
            const auto id = createTrack(*sequence, name);
            if(auto* track = getTrack(*sequence, id)) {
                point(*track, "return", index);
                track->color = color;
            }
            linkChannelAction(*sequence, before, strips);
            CreatedChannel created; created.ref = request.ref; created.trackId = id;
            createdChannels.push_back(std::move(created));
        }
    }
}

int ofxOceanodeTimelineManager::mixerStripByName(ofxOceanodeNodeModel& mixer, int kind, int index, const std::string& name,
                                                 const std::string& previous) const {
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    if(provider == nullptr || name.empty()) return -1;
    auto nameAt = [&](int at) {
        ofJson state;
        return provider->mixerStripState(mixer, kind, at, state) && state.is_object() && state.contains("name") && state["name"].is_string()
            ? state["name"].get<std::string>() : std::string();
    };
    const int count = provider->mixerStripCount(mixer, kind);
    if(index >= 0 && index < count) {
        const std::string here = nameAt(index);
        // Its name, or the one it had (the track renamed: the strip follows).
        if(here == name || (!previous.empty() && here == previous)) return index;
    }
    // Elsewhere, when it is the only one so named (else: left as it is).
    int found = -1;
    for(int at = 0; at < count; ++at)
        if(nameAt(at) == name) {
            if(found >= 0) return -1;
            found = at;
        }
    return found;
}

void ofxOceanodeTimelineManager::syncMixerTracks() {
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    if(provider == nullptr || container == nullptr) return;
    // At once when a track changes (order, folder, mute, solo, name, colour:
    // a cheap signature), else every 15th update (each channel's strip is
    // found by following the patch).
    {
        // (A number, not a string built each frame: its name and colour too.)
        uint64_t hash = 1469598103934665603ULL;
        auto mix = [&hash](const std::string& text) { for(unsigned char ch : text) { hash ^= ch; hash *= 1099511628211ULL; } hash ^= 0xff; hash *= 1099511628211ULL; };
        for(const auto& entry : allTimelineSequences())
            for(const auto& track : entry.second->tracks)
                if(track.isChannelTrack() || track.isMixerTrack()) {
                    mix(track.id);
                    mix(track.parentId);
                    mix(track.name);
                    hash ^= static_cast<uint64_t>(track.color.getHex()) * 8 + (track.muted ? 1 : 0) + (track.solo ? 2 : 0) +
                            (isTrackSwitchedOff(track) ? 4 : 0);
                    hash *= 1099511628211ULL;
                }
        const std::string signature = std::to_string(hash);
        if(signature != mixerSyncSignature) { mixerSyncSignature = signature; mixerSyncFrame = 0; }
    }
    if(mixerSyncFrame > 0) { --mixerSyncFrame; return; }
    mixerSyncFrame = 14;
    std::map<ofxOceanodeNodeModel*, std::vector<int>> stripOrders;   // each mixer's strips, in track order
    for(const auto& [ref, sequence] : allTimelineSequences()) {
        for(const auto& track : sequence->tracks) {
            // A mixer track's strip takes its name, colour, mute and solo.
            if(track.isMixerTrack()) {
                auto* mixer = mixerOf(track);
                const int kind = mixerKind(track);
                if(mixer == nullptr || kind < 0) continue;
                if(kind == 1 || kind == 2) {
                    // Found again by its name when buses or returns were added
                    // or removed in the mixer's window (its index moved).
                    const int at = mixerIndexOf(track);
                    const std::string sentLook = mixerLooksSent[track.mixerCanvas + "|" + track.mixerNode + "|" + std::to_string(kind) + "|" +
                                                                std::to_string(at)];
                    const std::string previous = sentLook.substr(0, sentLook.rfind('|') == std::string::npos ? 0 : sentLook.rfind('|'));
                    const int found = mixerStripByName(*mixer, kind, at, track.name, previous);
                    // (Kept apart from the track's saved index: rewriting it
                    // outside an edit would break the undo of earlier steps.)
                    if(found >= 0 && found != at) {
                        const std::string moveKey = mixerMoveKey(track);
                        if(found == track.mixerIndex) mixerIndexMoves.erase(moveKey); else mixerIndexMoves[moveKey] = found;
                        mixerSyncSignature.clear();   // (its channels' routes again, next update: they read the new place)
                    }
                    const int index = mixerIndexOf(track);
                    const std::string key = track.mixerCanvas + "|" + track.mixerNode + "|" + std::to_string(kind) + "|" + std::to_string(index);
                    const std::string look = track.name + "|" + std::to_string(track.color.getHex());
                    if(mixerLooksSent[key] != look && provider->setMixerStripLook(*mixer, kind, index, track.name, track.color))
                        mixerLooksSent[key] = look;
                    // Only when the track's own state changes: a mute set in the mixer stays.
                    const std::string state = std::string(track.muted ? "M" : "-") + (track.solo ? "S" : "-");
                    auto& sent = mixerLooksSent[key + "|state"];
                    if(sent != state) {
                        provider->setStripControl(*mixer, kind, index, "Mute", track.muted ? 1.0f : 0.0f);
                        provider->setStripControl(*mixer, kind, index, "Solo", track.solo ? 1.0f : 0.0f);
                        sent = state;
                    }
                }
                continue;
            }
            if(!track.isChannelTrack()) continue;
            // A channel track plays into its nearest group folder's bus, else the master.
            auto* source = channelNode(track);
            auto* mixer = source == nullptr ? nullptr : channelMixerOf(*source);
            if(mixer == nullptr) continue;
            const int strip = channelStripOf(*source);
            if(strip < 0) continue;
            int output = 0;
            for(std::string parent = track.parentId; !parent.empty();) {
                const auto* folder = sequence->findTrack(parent);
                if(folder == nullptr) break;
                if(folder->mixerRole == "group" && mixerOf(*folder) == mixer) { output = mixerIndexOf(*folder) + 1; break; }
                parent = folder->parentId;
            }
            // Only when the grouping changes (a route set in the mixer by hand stays).
            const std::string outputKey = track.channelCanvas + "|" + track.channelSource + "|output";
            const std::string wanted = std::to_string(output);
            auto& sent = mixerLooksSent[outputKey];
            if(sent != wanted) {
                if(provider->stripOutput(*mixer, strip) != output) provider->setStripOutput(*mixer, strip, output);
                sent = wanted;
            }
            // Its mute and solo are its strip's (only when the track's change:
            // set in the mixer by hand, they stay). Switched off by its Song's
            // Track Switch, it is muted there too (its tail cut, as M does).
            const bool muted = track.muted || isTrackSwitchedOff(track);
            const std::string state = std::string(muted ? "M" : "-") + (track.solo ? "S" : "-");
            auto& sentState = mixerLooksSent[track.channelCanvas + "|" + track.channelSource + "|state"];
            if(sentState != state) {
                provider->setStripControl(*mixer, 0, strip, "Mute", muted ? 1.0f : 0.0f);
                provider->setStripControl(*mixer, 0, strip, "Solo", track.solo ? 1.0f : 0.0f);
                sentState = state;
            }
            stripOrders[mixer].push_back(strip);
        }
    }
    // The mixers' windows show their strips in the tracks' order.
    for(const auto& [mixer, order] : stripOrders) {
        std::string text;
        for(int strip : order) text += std::to_string(strip) + ",";
        auto& sent = mixerLooksSent["order|" + std::to_string(reinterpret_cast<uintptr_t>(mixer))];
        if(sent != text) { provider->setStripDisplayOrder(*mixer, order); sent = text; }
    }
}
