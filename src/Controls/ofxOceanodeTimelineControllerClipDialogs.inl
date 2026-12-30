//
//  ofxOceanodeTimelineControllerClipDialogs.inl
//  ofxOceanodeTimeline
//
//  Dialogs that make and name clips: note group setup, rename, the clip
//  popup, and the parameter clip, lane and target dialogs.
//  Part of ofxOceanodeTimelineController.cpp (it uses that file's includes and
//  helpers), included from it. Not compiled on its own.
//

namespace {
// How strongly a parameter name suggests a piano-roll role (0 pitch, 1 gate,
// 2 velocity): 2 for the plain names ("Gate", "Pitch", "Velocity"), 1 when the
// name contains one, 0 for none. Names of controls that only shape a note
// (an envelope's velocity, a key-tracking amount, a jitter) suggest nothing.
int noteRoleScore(const std::string& name, int role) {
    std::string lower = name;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return std::tolower(c); });
    auto has = [&](const char* word) { return lower.find(word) != std::string::npos; };
    static const std::vector<std::vector<std::string>> exact = {
        {"pitch", "note", "midi", "midi note", "notes", "pitches"},
        {"gate", "gates", "trigger/gate", "trigger", "trig", "on", "note on"},
        {"velocity", "vel", "velocities"}};
    if(std::find(exact[role].begin(), exact[role].end(), lower) != exact[role].end()) return 2;
    if(has("env") || has("track") || has("jit") || has("rand") || has("mod") || has("sens") ||
       has("glide") || has("time") || has("rate")) return 0;
    switch(role) {
        case 0: return has("pitch") || has("note") ? 1 : 0;
        case 1: return has("gate") || has("trig") ? 1 : 0;
        default: return has("velocity") ? 1 : 0;
    }
}

bool isNoteRoleType(const std::string& valueType) {
    return valueType == typeid(float).name() || valueType == typeid(int).name() || valueType == typeid(bool).name() ||
           valueType == typeid(std::vector<float>).name() || valueType == typeid(std::vector<int>).name();
}

bool containsCaseInsensitive(const std::string& text, const char* filter) {
    if(filter == nullptr || filter[0] == '\0') return true;
    std::string a = text, b = filter;
    std::transform(a.begin(), a.end(), a.begin(), [](unsigned char c) { return std::tolower(c); });
    std::transform(b.begin(), b.end(), b.begin(), [](unsigned char c) { return std::tolower(c); });
    return a.find(b) != std::string::npos;
}
}

void ofxOceanodeTimelineController::openNoteGroupSetup(ofxOceanodeTimelineManager& timeline,
                                                      ofxOceanodeAbstractParameter* source,
                                                      const std::string& trackId, const std::string& editGroupId,
                                                      double clipStart, double clipDuration) {
    // A note group of an unfolded macro timeline is set up in that timeline.
    if(rowScope != nullptr) {
        if(rowScope->container != nullptr) requestMacroScope(*rowScope->container);
        return;
    }
    noteSetupCandidates.clear();
    noteSetupInstruments.clear();
    noteSetupInstrument = -1;
    noteSetupVoices = 0;
    noteSetupEditor = -1;
    for(auto& path : noteSetupRolePaths) path.clear();
    noteSetupFilter[0] = '\0';
    noteSetupTrackId = trackId;
    noteSetupTrackColor.reset();
    noteSetupTrackFixed = !trackId.empty();
    noteSetupEditGroupId = editGroupId;
    const auto transportState = container->getTransportState();
    noteSetupClipStart = clipStart >= 0.0 ? clipStart : snapBeat(std::max(0.0, transportState.beatPosition));
    noteSetupClipDuration = clipDuration > 0.0 ? clipDuration : timeline.beatsPerBarOf(scope(timeline));

    // Parameters the roles can use: the source node's first, then every node in the patch.
    ofxOceanodeNodeModel* sourceModel = source == nullptr ? nullptr : source->getNodeModel();
    auto addFromGroup = [&](ofParameterGroup& group, bool sameNode) {
        for(auto& entry : group) {
            auto parameter = std::dynamic_pointer_cast<ofxOceanodeAbstractParameter>(entry);
            if(parameter == nullptr || !isNoteRoleType(parameter->valueType())) continue;
            if(parameter->getFlags() & ofxOceanodeParameterFlags_ReadOnly) continue;
            if(std::any_of(noteSetupCandidates.begin(), noteSetupCandidates.end(),
                           [&](const auto& c) { return c.parameter == parameter.get(); })) continue;
            NoteRoleCandidate candidate;
            candidate.parameter = parameter.get();
            candidate.path = container->getTimelineParameterPath(*parameter);
            candidate.label = candidate.path;
            candidate.sameNode = sameNode;
            noteSetupCandidates.push_back(candidate);
        }
    };
    // An instrument node: its note inputs as one choice.
    int sourceInstrument = -1;
    auto addInstrument = [&](ofxOceanodeNodeModel* model) {
        ofxOceanodeTimelineInstrument instrument;
        if(model == nullptr || !model->getTimelineInstrument(instrument)) return;
        NoteInstrumentCandidate candidate;
        candidate.label = model->getParameterGroup().getName();
        ofxOceanodeAbstractParameter* roles[3] = {instrument.pitch, instrument.gate, instrument.velocity};
        for(int role = 0; role < 3; ++role)
            if(roles[role] != nullptr) candidate.rolePaths[role] = container->getTimelineParameterPath(*roles[role]);
        if(candidate.rolePaths[0].empty() && candidate.rolePaths[1].empty()) return;
        candidate.voices = instrument.voices;
        candidate.kit = instrument.kit;
        if(instrument.duration != nullptr) candidate.durationPath = container->getTimelineParameterPath(*instrument.duration);
        if(instrument.filter != nullptr) candidate.filterPath = container->getTimelineParameterPath(*instrument.filter);
        if(instrument.stutter != nullptr) candidate.stutterPath = container->getTimelineParameterPath(*instrument.stutter);
        if(model == sourceModel) sourceInstrument = static_cast<int>(noteSetupInstruments.size());
        noteSetupInstruments.push_back(candidate);
    };
    if(sourceModel != nullptr) {
        addFromGroup(sourceModel->getParameterGroup(), true);
        addInstrument(sourceModel);
    }
    // Only what the timeline shown can drive: its own canvas (a timeline
    // never reaches above its canvas), else the parameter's.
    ofxOceanodeContainer* candidateContainer = container.get();
    if(inMacroScope() && scopes.back().container != nullptr) candidateContainer = scopes.back().container;
    else if(sourceModel != nullptr && sourceModel->getHostContainer() != nullptr)
        candidateContainer = sourceModel->getHostContainer();
    for(auto* node : candidateContainer->getAllModules()) {
        if(node == nullptr) continue;
        addFromGroup(node->getParameters(), false);
        if(&node->getNodeModel() != sourceModel) addInstrument(&node->getNodeModel());
    }
    // The instrument whose note inputs are exactly these roles, if any.
    auto matchInstrument = [&]() {
        for(size_t i = 0; i < noteSetupInstruments.size(); ++i) {
            const auto& candidate = noteSetupInstruments[i];
            if(std::equal(std::begin(candidate.rolePaths), std::end(candidate.rolePaths), std::begin(noteSetupRolePaths)))
                return static_cast<int>(i);
        }
        return -1;
    };

    if(!editGroupId.empty()) {
        // Retargeting: start from the group's current roles.
        if(const auto* group = timeline.getNoteGroup(scope(timeline), trackId, editGroupId)) {
            const std::string* roles[3] = {&group->pitchBindingId, &group->gateBindingId, &group->velocityBindingId};
            for(int role = 0; role < 3; ++role) {
                if(const auto* binding = roles[role]->empty() ? nullptr : timeline.getBinding(scope(timeline), trackId, *roles[role]))
                    noteSetupRolePaths[role] = binding->parameterPath;
            }
            std::strncpy(noteSetupName, group->name.c_str(), sizeof(noteSetupName) - 1);
            noteSetupName[sizeof(noteSetupName) - 1] = '\0';
            noteSetupVoices = group->voices;
            noteSetupInstrument = matchInstrument();
        }
    } else {
        if(sourceInstrument >= 0) {
            // Opened from an instrument: it is the target as a whole.
            noteSetupInstrument = sourceInstrument;
            for(int role = 0; role < 3; ++role)
                noteSetupRolePaths[role] = noteSetupInstruments[sourceInstrument].rolePaths[role];
        } else if(source != nullptr) {
            // The clicked parameter takes the role its name suggests (pitch if
            // none); its node's other parameters fill the rest, plain names first.
            const std::string sourcePath = container->getTimelineParameterPath(*source);
            int sourceRole = 0;
            for(int role = 2; role >= 0; --role)
                if(noteRoleScore(source->getName(), role) >= noteRoleScore(source->getName(), sourceRole)
                   && noteRoleScore(source->getName(), role) > 0) sourceRole = role;
            noteSetupRolePaths[sourceRole] = sourcePath;
            for(int role = 0; role < 3; ++role) {
                if(!noteSetupRolePaths[role].empty()) continue;
                int bestScore = 0;
                for(const auto& candidate : noteSetupCandidates) {
                    if(!candidate.sameNode || candidate.path == sourcePath) continue;
                    if(std::find(std::begin(noteSetupRolePaths), std::end(noteSetupRolePaths), candidate.path)
                       != std::end(noteSetupRolePaths)) continue;
                    const int score = noteRoleScore(candidate.parameter->getName(), role);
                    if(score > bestScore) { bestScore = score; noteSetupRolePaths[role] = candidate.path; }
                }
            }
            noteSetupInstrument = matchInstrument();
        }
        const std::string name = sourceModel != nullptr ? sourceModel->getParameterGroup().getName() : std::string("Notes");
        std::strncpy(noteSetupName, name.c_str(), sizeof(noteSetupName) - 1);
        noteSetupName[sizeof(noteSetupName) - 1] = '\0';
        // Default to a track where one of these parameters already is, else a new track.
        if(noteSetupTrackId.empty()) {
            for(const auto& track : scope(timeline).tracks) {
                if(track.isWaveTrack || track.isFolder || track.isMarkerTrack) continue;
                if(std::any_of(track.bindings.begin(), track.bindings.end(), [&](const auto& b) {
                       return !b.parameterPath.empty() && std::find(std::begin(noteSetupRolePaths), std::end(noteSetupRolePaths),
                                                                    b.parameterPath) != std::end(noteSetupRolePaths);
                   })) {
                    noteSetupTrackId = track.id;
                    break;
                }
            }
        }
    }
    requestNoteSetupPopup = true;
}

void ofxOceanodeTimelineController::drawNoteGroupSetupPopup(ofxOceanodeTimelineManager& timeline) {
    centerNextModal();
    if(!ImGui::BeginPopupModal("Piano Roll##noteGroupSetup", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    const bool editing = !noteSetupEditGroupId.empty();
    ImGui::TextDisabled(editing ? "What this piano roll plays"
                                : "One timeline row that plays an instrument's notes");
    ImGui::Spacing();
    ImGui::SetNextItemWidth(260.0f);
    ImGui::InputText("Name", noteSetupName, sizeof(noteSetupName));

    if(!editing && !noteSetupTrackFixed) {
        // Which timeline of this canvas it goes on (role paths stay valid within a canvas).
        const auto shown = scopeRef();
        const auto choices = timeline.timelinesOfCanvas(shown.canvas);
        if(choices.size() > 1) {
            ImGui::SetNextItemWidth(260.0f);
            if(ImGui::BeginCombo("Timeline##noteSetupTimeline", timeline.timelineName(shown).c_str())) {
                for(const auto& ref : choices)
                    if(ImGui::Selectable((timeline.timelineName(ref) + "##" + ofxOceanodeTimelineManager::timeSourceId(ref)).c_str(),
                                         ref == shown)) {
                        enterTimelineScope(timeline, ref);
                        noteSetupTrackId.clear();
                    }
                ImGui::EndCombo();
            }
        }
        const auto* currentTrack = noteSetupTrackId.empty() ? nullptr : timeline.getTrack(scope(timeline), noteSetupTrackId);
        ImGui::SetNextItemWidth(260.0f);
        if(ImGui::BeginCombo("Track", currentTrack == nullptr ? "New track" : currentTrack->name.c_str())) {
            if(ImGui::Selectable("New track", currentTrack == nullptr)) noteSetupTrackId.clear();
            for(const auto& track : scope(timeline).tracks) {
                if(track.isWaveTrack || track.isFolder || track.isMarkerTrack) continue;
                if(ImGui::Selectable((track.name + "##" + track.id).c_str(), track.id == noteSetupTrackId))
                    noteSetupTrackId = track.id;
            }
            ImGui::EndCombo();
        }
    }
    ImGui::Separator();

    // The instrument: its Gate, Pitch and Velocity in one choice.
    const bool hasInstrument = noteSetupInstrument >= 0 && noteSetupInstrument < static_cast<int>(noteSetupInstruments.size());
    {
        const char* none = "Parameters chosen by hand";
        ImGui::SetNextItemWidth(260.0f);
        if(ImGui::BeginCombo("Instrument", hasInstrument ? noteSetupInstruments[noteSetupInstrument].label.c_str() : none)) {
            if(ImGui::Selectable(none, !hasInstrument)) noteSetupInstrument = -1;
            for(size_t i = 0; i < noteSetupInstruments.size(); ++i) {
                const auto& candidate = noteSetupInstruments[i];
                const std::string label = candidate.label + (candidate.kit ? "  (kit)" : "") + "##instrument" + ofToString(i);
                if(ImGui::Selectable(label.c_str(), static_cast<int>(i) == noteSetupInstrument)) {
                    noteSetupInstrument = static_cast<int>(i);
                    for(int role = 0; role < 3; ++role) noteSetupRolePaths[role] = candidate.rolePaths[role];
                }
            }
            ImGui::EndCombo();
        }
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("Synths and samplers that take notes. Every note keeps its own voice.");
    }
    const auto* instrument = hasInstrument ? &noteSetupInstruments[noteSetupInstrument] : nullptr;
    // What the new clip edits with: a kit defaults to a Drum Grid.
    const bool kitInstrument = instrument != nullptr && instrument->kit;
    const int editorChoice = noteSetupEditor >= 0 ? noteSetupEditor : kitInstrument ? 0 : 1;
    if(!editing) {
        const char* editors[] = {"Drum Grid", "Piano Roll"};
        int choice = editorChoice;
        ImGui::SetNextItemWidth(260.0f);
        if(ImGui::Combo("Editor", &choice, editors, 2)) noteSetupEditor = choice;
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("Drum Grid: a step grid, one row per kit piece (row n plays slot n).\n"
                              "Piano Roll: notes on keys (a kit: C1 plays pad 1).");
    }
    if(kitInstrument && (editing || editorChoice == 1))
        ImGui::TextDisabled("A kit: C1 plays pad 1, C#1 pad 2...");
    else if(kitInstrument)
        ImGui::TextDisabled("A kit of %d pieces: one row each", std::max(1, instrument->voices));
    else {
        ImGui::SetNextItemWidth(120.0f);
        ImGui::InputInt("Voices", &noteSetupVoices);
        noteSetupVoices = ofClamp(noteSetupVoices, 0, 128);
        ImGui::SameLine();
        if(noteSetupVoices == 0)
            ImGui::TextDisabled(instrument != nullptr && instrument->voices > 0 ? "(%d, the instrument's)" : "(as many as overlap)",
                                instrument != nullptr ? instrument->voices : 0);
        if(ImGui::IsItemHovered() || ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("How many notes play at once. A note past that takes the voice of the oldest one.\n0: the instrument's own voice count, or as many as overlap when it has none.");
    }

    // The parameters, by hand (or to check what the instrument uses).
    ImGui::SetNextItemOpen(instrument == nullptr, ImGuiCond_Appearing);
    if(ImGui::TreeNode("Parameters")) {
        const char* roleLabels[3] = {"Pitch", "Gate", "Velocity"};
        for(int role = 0; role < 3; ++role) {
            std::string preview = "None";
            for(const auto& candidate : noteSetupCandidates)
                if(candidate.path == noteSetupRolePaths[role]) preview = candidate.label;
            if(preview == "None" && !noteSetupRolePaths[role].empty()) preview = noteSetupRolePaths[role];
            ImGui::SetNextItemWidth(260.0f);
            if(ImGui::BeginCombo(roleLabels[role], preview.c_str(), ImGuiComboFlags_HeightLarge)) {
                if(ImGui::IsWindowAppearing()) {
                    noteSetupFilter[0] = '\0';
                    ImGui::SetKeyboardFocusHere();
                }
                ImGui::SetNextItemWidth(-1.0f);
                ImGui::InputTextWithHint("##filter", "Search parameters", noteSetupFilter, sizeof(noteSetupFilter));
                if(ImGui::Selectable("None", noteSetupRolePaths[role].empty())) noteSetupRolePaths[role].clear();
                // Grouped by node, the node it was opened from first.
                std::string lastNode;
                for(const auto& candidate : noteSetupCandidates) {
                    if(!containsCaseInsensitive(candidate.label, noteSetupFilter)) continue;
                    const std::string node = candidate.label.substr(0, candidate.label.find(" / "));
                    if(node != lastNode) {
                        ImGui::SeparatorText(node.c_str());
                        lastNode = node;
                    }
                    const std::string name = candidate.label.substr(std::min(candidate.label.size(), node.size() + 3));
                    if(ImGui::Selectable((name + "##" + candidate.path).c_str(), candidate.path == noteSetupRolePaths[role])) {
                        // A parameter plays one role only.
                        for(auto& other : noteSetupRolePaths) if(other == candidate.path) other.clear();
                        noteSetupRolePaths[role] = candidate.path;
                    }
                }
                ImGui::EndCombo();
            }
        }
        ImGui::TreePop();
    }
    // Picking parameters by hand that are not exactly an instrument's: no instrument.
    if(hasInstrument && !std::equal(std::begin(noteSetupRolePaths), std::end(noteSetupRolePaths),
                                    std::begin(noteSetupInstruments[noteSetupInstrument].rolePaths)))
        noteSetupInstrument = -1;
    const bool valid = !noteSetupRolePaths[0].empty() || !noteSetupRolePaths[1].empty();
    if(!valid) ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.4f, 1.0f), "Choose an instrument, or at least a pitch or a gate parameter");
    ImGui::Spacing();

    ImGui::BeginDisabled(!valid);
    const bool confirmed = ImGui::Button(editing ? "Save" : "Create");
    ImGui::EndDisabled();
    ImGui::SameLine();
    if(ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) ImGui::CloseCurrentPopup();

    if(confirmed && valid) {
        const std::string name = noteSetupName[0] == '\0' ? std::string("Notes") : std::string(noteSetupName);
        std::string trackId = noteSetupTrackId;
        if(trackId.empty() || timeline.getTrack(scope(timeline), trackId) == nullptr) {
            trackId = timeline.createTrack(scope(timeline), name);
            if(noteSetupTrackColor)
                if(auto* track = timeline.getTrack(scope(timeline), trackId)) track->color = *noteSetupTrackColor;
        }
        // The binding for each role: the track's existing row for that
        // parameter, or a new one.
        std::string roleIds[3];
        for(int role = 0; role < 3; ++role) {
            const std::string& path = noteSetupRolePaths[role];
            if(path.empty()) continue;
            if(const auto* track = timeline.getTrack(scope(timeline), trackId)) {
                for(const auto& binding : track->bindings)
                    if(binding.parameterPath == path) roleIds[role] = binding.id;
            }
            if(!roleIds[role].empty()) continue;
            ofxOceanodeAbstractParameter* parameter = nullptr;
            for(const auto& candidate : noteSetupCandidates)
                if(candidate.path == path) parameter = candidate.parameter;
            if(parameter == nullptr) parameter = container->findTimelineParameter(path);
            if(parameter != nullptr) roleIds[role] = timeline.addBinding(scope(timeline), trackId, *parameter);
        }
        // A kit's Duration input joins the group (its Drum Grid lanes write it).
        const auto* chosen = noteSetupInstrument >= 0 && noteSetupInstrument < static_cast<int>(noteSetupInstruments.size())
            ? &noteSetupInstruments[noteSetupInstrument] : nullptr;
        // The binding of a kit input path (the track's own, or a new one).
        auto kitBinding = [&](const std::string& path) {
            std::string id;
            if(path.empty()) return id;
            if(const auto* track = timeline.getTrack(scope(timeline), trackId))
                for(const auto& binding : track->bindings)
                    if(binding.parameterPath == path) id = binding.id;
            if(id.empty())
                if(auto* parameter = container->findTimelineParameter(path)) id = timeline.addBinding(scope(timeline), trackId, *parameter);
            return id;
        };
        const std::string durationId = chosen == nullptr ? std::string() : kitBinding(chosen->durationPath);
        const std::string filterId = chosen == nullptr ? std::string() : kitBinding(chosen->filterPath);
        const std::string stutterId = chosen == nullptr ? std::string() : kitBinding(chosen->stutterPath);
        if(editing) {
            timeline.setNoteGroupRoles(scope(timeline), trackId, noteSetupEditGroupId, roleIds[0], roleIds[1], roleIds[2]);
            if(!durationId.empty()) timeline.setNoteGroupDuration(scope(timeline), trackId, noteSetupEditGroupId, durationId);
            if(!filterId.empty()) timeline.setNoteGroupFilter(scope(timeline), trackId, noteSetupEditGroupId, filterId);
            if(!stutterId.empty()) timeline.setNoteGroupStutter(scope(timeline), trackId, noteSetupEditGroupId, stutterId);
            timeline.renameNoteGroup(scope(timeline), trackId, noteSetupEditGroupId, name);
            timeline.setNoteGroupVoices(scope(timeline), trackId, noteSetupEditGroupId, noteSetupVoices);
        } else {
            const std::string groupId = timeline.createNoteGroup(scope(timeline), trackId, name, roleIds[0], roleIds[1], roleIds[2]);
            if(!groupId.empty()) {
                timeline.setNoteGroupVoices(scope(timeline), trackId, groupId, noteSetupVoices);
                if(!durationId.empty()) timeline.setNoteGroupDuration(scope(timeline), trackId, groupId, durationId);
                if(!filterId.empty()) timeline.setNoteGroupFilter(scope(timeline), trackId, groupId, filterId);
                if(!stutterId.empty()) timeline.setNoteGroupStutter(scope(timeline), trackId, groupId, stutterId);
                std::string laneId;
                const std::string clipId = timeline.createNoteGroupClip(scope(timeline), trackId, groupId, name, noteSetupClipStart,
                                                                        noteSetupClipDuration, &laneId,
                                                                        editorChoice == 0 ? ofxOceanodeTimelineLaneType::DrumGrid
                                                                                          : ofxOceanodeTimelineLaneType::PianoRoll);
                if(auto* track = timeline.getTrack(scope(timeline), trackId)) track->collapsed = false;
                if(!clipId.empty()) {
                    // Open the new clip's editor right under the group row.
                    const auto* group = timeline.getNoteGroup(scope(timeline), trackId, groupId);
                    const auto members = group == nullptr ? std::vector<std::string>() : group->members();
                    editorAnchorBindingId = members.empty() ? std::string() : members.front();
                    editorState.editorTrackId = trackId;
                    editorState.editorClipId = clipId;
                    editorState.editorLaneId = laneId;
                    editorRowScope = {};
                    editorState.clipEditorOpen = true;
                }
            }
        }
        noteSetupCandidates.clear();
        noteSetupInstruments.clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void ofxOceanodeTimelineController::requestClipRename(const std::string& trackId,
                                                       const ofxOceanodeTimelineClip& clip) {
    clipRenameTrackId = trackId;
    clipRenameClipId = clip.id;
    clipRenameSequence = &scope(container->getTimelineManager()); // a clip of an unfolded row: its macro's
    std::strncpy(pendingClipRenameName, clip.name.c_str(), sizeof(pendingClipRenameName) - 1);
    pendingClipRenameName[sizeof(pendingClipRenameName) - 1] = '\0';
    requestClipRenamePopup = true;
}

void ofxOceanodeTimelineController::drawClipRenamePopup(ofxOceanodeTimelineManager& timeline) {
    centerNextModal();
    if(!ImGui::BeginPopupModal("Rename Timeline Clip", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    if(ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    const bool nameEntered = ImGui::InputText(
        "Name", pendingClipRenameName, sizeof(pendingClipRenameName),
        ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
    const bool savePressed = ImGui::Button("Save");
    ImGui::SameLine();
    const bool cancelPressed = ImGui::Button("Cancel");
    if((nameEntered || savePressed) && pendingClipRenameName[0] != '\0') {
        auto& renamed = clipRenameSequence != nullptr && timeline.isLiveSequence(*clipRenameSequence)
            ? *clipRenameSequence : scope(timeline);
        timeline.renameClip(renamed, clipRenameTrackId, clipRenameClipId, pendingClipRenameName);
        ImGui::CloseCurrentPopup();
    } else if(cancelPressed) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void ofxOceanodeTimelineController::drawRenamePopup(ofxOceanodeTimelineManager& timeline) {
    const char* popupTitle = pendingNewTrackDialog ? "New Timeline Track" : "Rename Timeline Track";
    // This can be requested from a node's right-click menu on the main
    // canvas while this controller's own window is elsewhere (a background
    // docked tab, or a separate OS-level window under multi-viewport
    // docking) -- without an explicit position/viewport, ImGui would anchor
    // the popup to wherever it happened to be called from, which is exactly
    // the "shows up in the Timeline window instead of on the canvas" bug
    // this fixes. Force it onto the main viewport, centered, every time.
    centerNextModal();
    if(!ImGui::BeginPopupModal(popupTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    if(ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    const bool entered = ImGui::InputText("Name", pendingTrackName, sizeof(pendingTrackName),
                                          ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
    const bool nameValid = pendingTrackName[0] != '\0';
    ImGui::BeginDisabled(!nameValid);
    const bool confirmed = ImGui::Button(pendingNewTrackDialog ? "Create" : "Save");
    ImGui::EndDisabled();
    if((confirmed || entered) && nameValid) {
        timeline.renameTrack(scope(timeline), pendingTrackId, pendingTrackName);
        if(const auto* track = timeline.getTrack(scope(timeline), pendingTrackId)) timeline.syncChannelStrip(*track);
        pendingNewTrackDialog = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if(ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void ofxOceanodeTimelineController::centerNextModal() {
    ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
}

void ofxOceanodeTimelineController::drawClipPopup(ofxOceanodeTimelineManager& timeline) {
    centerNextModal();
    if(!ImGui::BeginPopupModal("New Timeline Clip", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    // Asked from a row of an unfolded macro track: a clip of that timeline
    // (its track, targets and beats), wherever the timeline shown is.
    if(pendingClipScope.sequence != nullptr && !timeline.isLiveSequence(*pendingClipScope.sequence)) {
        pendingClipScope = {};
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    const RowScopeGuard creating(*this, pendingClipScope.sequence != nullptr ? &pendingClipScope : nullptr);
    if(rowScope != nullptr) ImGui::TextDisabled("In the macro's timeline, in its own beats");
    ImGui::InputText("Name", pendingClipName, sizeof(pendingClipName));
    // One list of lane types, LFO included.
    ImGui::Combo("Start with", &pendingClipLaneType, kLaneTypeOptions, kLaneTypeOptionCount);
    const bool lfoChoice = pendingClipLaneType == kLfoOptionIndex;
    ImGui::TextWrapped("%s", contentDescription(pendingClipLaneType));
    ImGui::TextWrapped("Creates one content lane inside a clip. Add more lanes later; all share the clip timing.");
    if(const auto* track = timeline.getTrack(scope(timeline), pendingTrackId)) {
        const auto* selectedBinding = pendingClipBindingId.empty()
            ? nullptr : timeline.getBinding(scope(timeline), pendingTrackId, pendingClipBindingId);
        const std::string bindingPreview = selectedBinding == nullptr
            ? "No target" : compactParameterName(selectedBinding->parameterPath);
        if(ImGui::BeginCombo("Target", bindingPreview.c_str())) {
            for(const auto& binding : track->bindings) {
                const std::string label = compactParameterName(binding.parameterPath);
                if(ImGui::Selectable(label.c_str(), binding.id == pendingClipBindingId)) {
                    pendingClipBindingId = binding.id;
                    // Picking a parameter pre-selects the type it is bound
                    // with -- but never over an explicit LFO choice, which
                    // is not a lane type and must not be silently undone.
                    if(!lfoChoice) pendingClipLaneType = optionIndexForBinding(binding);
                }
                if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s", binding.parameterPath.c_str());
            }
            ImGui::EndCombo();
        }
    }
    ImGui::InputDouble("Start beat", &pendingStartBeat, editIncrement(), 1.0, "%.4f");
    ImGui::InputDouble("Duration", &pendingDurationBeats, editIncrement(), 1.0, "%.4f");
    const bool drumGridClip = !lfoChoice && pendingClipLaneType == kDrumGridOptionIndex;
    const bool pianoRollClip = !lfoChoice && (drumGridClip ||
        laneTypeFromOptionIndex(pendingClipLaneType) == ofxOceanodeTimelineLaneType::PianoRoll);
    if(pianoRollClip) ImGui::TextDisabled(drumGridClip ? "Next: choose the instrument (its gate and pitch)"
                                                       : "Next: choose the pitch, gate and velocity parameters");
    if(ImGui::Button(pianoRollClip ? "Next..." : "Create Clip")) {
        const auto created = createNewClip(timeline, pendingTrackId, pendingClipBindingId, pendingClipLaneType, pendingClipName,
                                           snapBeat(pendingStartBeat), std::max(1.0 / kPPQ, snapBeat(pendingDurationBeats)));
        if(created.kind == NewClip::NoteGroupClip && !created.clipId.empty()) {
            // The row already plays in a note group: its new clip opens in the editor.
            if(rowScope != nullptr) {
                openInnerClipEditor(pendingClipScope, pendingTrackId, created.clipId, created.laneId);
                editorRowGroup = pendingClipGroup;
            } else {
                editorAnchorBindingId = pendingClipBindingId;
                editorState.editorTrackId = pendingTrackId;
                editorState.editorClipId = created.clipId;
                editorState.editorLaneId = created.laneId;
                editorRowScope = {};
                editorState.clipEditorOpen = true;
            }
        }
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if(ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

ofxOceanodeTimelineController::NewClip ofxOceanodeTimelineController::createNewClip(
    ofxOceanodeTimelineManager& timeline, const std::string& trackId, const std::string& bindingId,
    int typeIndex, const std::string& name, double startBeat, double durationBeats) {
    NewClip created;
    auto& sequence = scope(timeline);
    const bool drumGridClip = typeIndex == kDrumGridOptionIndex;
    const bool pianoRollClip = (drumGridClip ||
        laneTypeFromOptionIndex(typeIndex) == ofxOceanodeTimelineLaneType::PianoRoll);
    const auto* binding = timeline.getBinding(sequence, trackId, bindingId);
    if(pianoRollClip) {
        const auto* track = timeline.getTrack(sequence, trackId);
        if(const auto* group = track == nullptr ? nullptr : ofxOceanodeTimelineManager::findNoteGroupForBinding(*track, bindingId)) {
            // The row already plays in a note group: a new clip for that group.
            created.kind = NewClip::NoteGroupClip;
            created.clipId = timeline.createNoteGroupClip(sequence, trackId, group->id, name, startBeat, durationBeats, &created.laneId,
                                                          drumGridClip ? ofxOceanodeTimelineLaneType::DrumGrid
                                                                       : ofxOceanodeTimelineLaneType::PianoRoll);
            return created;
        }
        // A piano roll plays several parameters: pick them (this row's
        // parameter is the starting point), then the group row is made.
        created.kind = NewClip::NoteSetup;
        auto* source = binding == nullptr ? nullptr : timeline.resolverFor(sequence).find(binding->parameterPath);
        openNoteGroupSetup(timeline, source, trackId, std::string(), startBeat, durationBeats);
        noteSetupEditor = drumGridClip ? 0 : 1;
        if(source == nullptr && binding != nullptr) noteSetupRolePaths[drumGridClip ? 1 : 0] = binding->parameterPath;
        if(!name.empty()) {
            std::strncpy(noteSetupName, name.c_str(), sizeof(noteSetupName) - 1);
            noteSetupName[sizeof(noteSetupName) - 1] = '\0';
        }
        return created;
    }
    created.clipId = timeline.createClip(sequence, trackId, name.empty() ? "Clip" : name, startBeat, durationBeats);
    if(binding == nullptr || created.clipId.empty()) return created;
    created.laneId = addBoundLane(timeline, trackId, created.clipId, *binding, typeIndex, binding->parameterPath);
    return created;
}

std::string ofxOceanodeTimelineController::addBoundLane(ofxOceanodeTimelineManager& timeline, const std::string& trackId,
                                                        const std::string& clipId, const ofxOceanodeTimelineParameterBinding& binding,
                                                        int typeIndex, const std::string& name) {
    auto& sequence = scope(timeline);
    const auto laneType = laneTypeFromOptionIndex(typeIndex);
    const auto laneId = timeline.createLane(sequence, trackId, clipId, name, laneType);
    if(laneId.empty()) return laneId;
    if(typeIndex == kToggleOptionIndex) makeToggleLane(timeline.getLane(sequence, trackId, clipId, laneId));
    timeline.addBindingToLane(sequence, trackId, clipId, laneId, binding.id);
    auto* lane = timeline.getLane(sequence, trackId, clipId, laneId);
    // A Colour lane starts on its target's colour.
    if(lane != nullptr && laneType == ofxOceanodeTimelineLaneType::Color && !lane->colors.empty()) {
        if(auto* parameter = timeline.resolverFor(sequence).find(binding.parameterPath)) {
            if(binding.valueType == typeid(ofFloatColor).name()) lane->colors.front() = parameter->cast<ofFloatColor>().getParameter().get();
            else if(binding.valueType == typeid(ofColor).name()) lane->colors.front() = ofFloatColor(parameter->cast<ofColor>().getParameter().get());
        }
    }
    // (addBindingToLane gave a value lane its target's range.) One curve per
    // element the vector has now.
    if(lane != nullptr && laneType == ofxOceanodeTimelineLaneType::MultiCurve)
        timeline.fitMultiCurvesToTarget(sequence, trackId, clipId, laneId);
    return laneId;
}

void ofxOceanodeTimelineController::openParameterClipDialog(ofxOceanodeTimelineManager& timeline,
                                                            const ofxOceanodeTimelineManager::ParameterClipRequest& request) {
    auto* sequence = timeline.timelineFor(request.timeline);
    auto* parameter = sequence == nullptr ? nullptr : timeline.resolverFor(*sequence).find(request.parameterPath);
    if(parameter == nullptr) return;
    parameterClip = request;
    const ofFloatColor color = timeline.defaultTrackColor(sequence->tracks.size());
    parameterClipTrackColor[0] = color.r;
    parameterClipTrackColor[1] = color.g;
    parameterClipTrackColor[2] = color.b;
    parameterClipTrackColor[3] = color.a;
    const std::string name = parameter->getName();
    std::strncpy(parameterClipTrackName, name.c_str(), sizeof(parameterClipTrackName) - 1);
    parameterClipTrackName[sizeof(parameterClipTrackName) - 1] = '\0';
    std::strncpy(parameterClipName, name.c_str(), sizeof(parameterClipName) - 1);
    parameterClipName[sizeof(parameterClipName) - 1] = '\0';
    // The type it already has on that track, else the one a new row of it gets.
    const ofxOceanodeTimelineParameterBinding* existing = nullptr;
    if(const auto* track = request.trackId.empty() ? nullptr : timeline.getTrack(*sequence, request.trackId))
        for(const auto& binding : track->bindings)
            if(binding.parameterPath == request.parameterPath) existing = &binding;
    ofxOceanodeTimelineParameterBinding fresh;
    fresh.valueType = parameter->valueType();
    if(fresh.valueType == typeid(bool).name() || ofxOceanodeTimelineChordInstrument(parameter))
        fresh.laneType = ofxOceanodeTimelineLaneType::MultiGate;
    if(!ofxOceanodeTimelineDropdownOptions(*parameter).empty()) fresh.laneType = ofxOceanodeTimelineLaneType::Dropdown;
    if(ofxOceanodeTimelineIsColorType(fresh.valueType)) fresh.laneType = ofxOceanodeTimelineLaneType::Color;
    parameterClipType = optionIndexForBinding(existing != nullptr ? *existing : fresh);
    if(request.kind != ofxOceanodeTimelineManager::ParameterClipRequest::Kind::Clip) {
        // The name field is the new lane's here: the parameter's whole path
        // (node included), as the lane a new clip is made with.
        std::strncpy(parameterClipName, request.parameterPath.c_str(), sizeof(parameterClipName) - 1);
        parameterClipName[sizeof(parameterClipName) - 1] = '\0';
        // The clip it goes in: the track's selected one, else the one being
        // edited, else the one at the playhead, else its first.
        const auto* track = timeline.getTrack(*sequence, request.trackId);
        if(track == nullptr) return;
        auto usable = [&](const ofxOceanodeTimelineClip&) { return true; };
        parameterLaneClipId.clear();
        for(const auto& clip : track->clips)
            if(parameterLaneClipId.empty() && usable(clip) && selectedClips.count({track->id, clip.id})) parameterLaneClipId = clip.id;
        for(const auto& clip : track->clips)
            if(parameterLaneClipId.empty() && usable(clip) && editorState.clipEditorOpen &&
               editorState.editorTrackId == track->id && editorState.editorClipId == clip.id) parameterLaneClipId = clip.id;
        const double beat = container->getTransportState().beatPosition;
        for(const auto& clip : track->clips)
            if(parameterLaneClipId.empty() && usable(clip) && beat >= clip.startBeat && beat < clip.startBeat + clip.durationBeats)
                parameterLaneClipId = clip.id;
        for(const auto& clip : track->clips)
            if(parameterLaneClipId.empty() && usable(clip)) parameterLaneClipId = clip.id;
        if(parameterLaneClipId.empty()) return;   // nothing to add a lane to
        parameterClipType = std::min(parameterClipType, kLaneTypeOptionCount - 1);
        // New Target: the lane being edited when it is in that clip, else the clip's first.
        parameterTargetLaneId.clear();
        if(const auto* clip = timeline.getClip(*sequence, request.trackId, parameterLaneClipId)) {
            for(const auto& lane : clip->lanes)
                if(editorState.clipEditorOpen && editorState.editorClipId == clip->id && lane.id == editorState.editorLaneId)
                    parameterTargetLaneId = lane.id;
            if(parameterTargetLaneId.empty() && !clip->lanes.empty()) parameterTargetLaneId = clip->lanes.front().id;
        }
    }
    // At that timeline's playhead (0 while it has none).
    double playhead = 0.0;
    ofxOceanodeTimelineManager::TimelineRef ref;
    if(sequence != nullptr && timeline.refOf(*sequence, ref) && timeline.timelinePlayheadBeat(ref, playhead)) playhead = std::max(0.0, playhead);
    else playhead = 0.0;
    parameterClipStart = snapBeat(playhead);
    parameterClipDuration = timeline.beatsPerBarOf(scope(timeline));
    requestParameterClipPopup = true;
}

void ofxOceanodeTimelineController::drawParameterClipPopup(ofxOceanodeTimelineManager& timeline) {
    centerNextModal();
    if(!ImGui::BeginPopupModal("Add to Timeline##parameterClip", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    // Looked up again every frame: the node may go while the dialog is open.
    auto* sequence = timeline.timelineFor(parameterClip.timeline);
    auto* parameter = sequence == nullptr ? nullptr : timeline.resolverFor(*sequence).find(parameterClip.parameterPath);
    const bool newTrack = parameterClip.trackId.empty();
    const auto* track = sequence == nullptr || newTrack ? nullptr : timeline.getTrack(*sequence, parameterClip.trackId);
    if(parameter == nullptr || (!newTrack && track == nullptr)) {
        ImGui::TextDisabled("This parameter or track is gone.");
        if(ImGui::Button("Close") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    ImGui::TextDisabled("%s > %s", timeline.timelineName(parameterClip.timeline).c_str(), newTrack ? "New track" : track->name.c_str());
    if(parameterClip.kind != ofxOceanodeTimelineManager::ParameterClipRequest::Kind::Clip) {
        if(parameterClip.kind == ofxOceanodeTimelineManager::ParameterClipRequest::Kind::Lane)
            drawParameterLanePopup(timeline, *parameter, *track);
        else drawParameterTargetPopup(timeline, *parameter, *track);
        ImGui::EndPopup();
        return;
    }
    // Labels on the left, fields lined up in one column.
    const float column = ImGui::CalcTextSize("New Track Name").x + ImGui::GetStyle().ItemSpacing.x * 2.0f;
    auto field = [&](const char* label) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label);
        ImGui::SameLine(column);
        ImGui::SetNextItemWidth(260.0f);
    };
    if(ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere(0);
    if(newTrack) {
        field("New Track Name");
        ImGui::SetNextItemWidth(260.0f - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x);
        ImGui::InputText("##parameterClipTrackName", parameterClipTrackName, sizeof(parameterClipTrackName), ImGuiInputTextFlags_AutoSelectAll);
        ImGui::SameLine();
        ImGui::ColorEdit4("##parameterClipTrackColor", parameterClipTrackColor,
                          ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaBar);
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Track color");
    }
    field("New Clip Name");
    ImGui::InputText("##parameterClipName", parameterClipName, sizeof(parameterClipName), ImGuiInputTextFlags_AutoSelectAll);
    field("Clip Type");
    ImGui::Combo("##parameterClipType", &parameterClipType, kLaneTypeOptions, kLaneTypeOptionCount);
    ImGui::Separator();
    const bool drumGridClip = parameterClipType == kDrumGridOptionIndex;
    const bool pianoRollClip = (drumGridClip ||
        laneTypeFromOptionIndex(parameterClipType) == ofxOceanodeTimelineLaneType::PianoRoll);
    ImGui::PushTextWrapPos(column + 260.0f);
    ImGui::TextWrapped("%s", contentDescription(parameterClipType));
    ImGui::PopTextWrapPos();
    field("Start beat");
    ImGui::InputDouble("##parameterClipStart", &parameterClipStart, editIncrement(), 1.0, "%.4f");
    field("Duration");
    ImGui::InputDouble("##parameterClipDuration", &parameterClipDuration, editIncrement(), 1.0, "%.4f");
    if(pianoRollClip) ImGui::TextDisabled(drumGridClip ? "Next: choose the instrument (its gate and pitch)"
                                                       : "Next: choose the pitch, gate and velocity parameters");
    const bool trackNamed = !newTrack || parameterClipTrackName[0] != '\0';
    ImGui::BeginDisabled(!trackNamed);
    const bool confirmed = ImGui::Button(pianoRollClip ? "Next..." : (newTrack ? "Create Track and Clip" : "Create Clip"));
    ImGui::EndDisabled();
    if(confirmed && trackNamed) {
        // Shown in the editor, where it is made.
        enterTimelineScope(timeline, parameterClip.timeline);
        auto& shown = scope(timeline);
        const double startBeat = snapBeat(std::max(0.0, parameterClipStart));
        const double durationBeats = std::max(1.0 / kPPQ, snapBeat(parameterClipDuration));
        std::string trackId = parameterClip.trackId;
        std::string bindingId;
        if(const auto* target = trackId.empty() ? nullptr : timeline.getTrack(shown, trackId))
            for(const auto& binding : target->bindings)
                if(binding.parameterPath == parameterClip.parameterPath) bindingId = binding.id;
        if(pianoRollClip && bindingId.empty()) {
            // Its note roles are picked next; the track and its rows are only
            // made when that is confirmed (a new track takes this name).
            openNoteGroupSetup(timeline, parameter, trackId, std::string(), startBeat, durationBeats);
            if(newTrack) noteSetupTrackColor = ofColor(ofFloatColor(parameterClipTrackColor[0], parameterClipTrackColor[1],
                                                                   parameterClipTrackColor[2], parameterClipTrackColor[3]));
            noteSetupEditor = drumGridClip ? 0 : 1;
            const char* name = newTrack ? parameterClipTrackName : parameterClipName;
            std::strncpy(noteSetupName, name, sizeof(noteSetupName) - 1);
            noteSetupName[sizeof(noteSetupName) - 1] = '\0';
        } else {
            if(newTrack) {
                trackId = timeline.createTrack(shown, parameterClipTrackName);
                if(auto* track = timeline.getTrack(shown, trackId))
                    track->color = ofColor(ofFloatColor(parameterClipTrackColor[0], parameterClipTrackColor[1],
                                                       parameterClipTrackColor[2], parameterClipTrackColor[3]));
            }
            if(bindingId.empty() && !trackId.empty()) bindingId = timeline.addBinding(shown, trackId, *parameter);
            const auto created = createNewClip(timeline, trackId, bindingId, parameterClipType, parameterClipName, startBeat, durationBeats);
            if(created.kind != NewClip::NoteSetup && !created.clipId.empty()) {
                editorAnchorBindingId.clear();
                editorState.editorTrackId = trackId;
                editorState.editorClipId = created.clipId;
                editorState.editorLaneId = created.laneId;
                editorRowScope = {};
                editorState.clipEditorOpen = true;
                editorState.collapsedLaneIds.erase(created.laneId);
                selectedClips = {{trackId, created.clipId}};
                selectedTracks.clear();
            }
        }
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if(ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void ofxOceanodeTimelineController::drawParameterLanePopup(ofxOceanodeTimelineManager& timeline,
                                                           ofxOceanodeAbstractParameter& parameter,
                                                           const ofxOceanodeTimelineTrack& track) {
    const float column = ImGui::CalcTextSize("New Lane Name").x + ImGui::GetStyle().ItemSpacing.x * 2.0f;
    auto field = [&](const char* label) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label);
        ImGui::SameLine(column);
        ImGui::SetNextItemWidth(260.0f);
    };
    field("Clip");
    const auto* chosen = timeline.getClip(*timeline.timelineFor(parameterClip.timeline), track.id, parameterLaneClipId);
    if(ImGui::BeginCombo("##parameterLaneClip", chosen == nullptr ? "" : chosen->name.c_str())) {
        for(const auto& clip : track.clips) {
            if(ImGui::Selectable((clip.name + "##" + clip.id).c_str(), clip.id == parameterLaneClipId)) parameterLaneClipId = clip.id;
        }
        ImGui::EndCombo();
    }
    if(ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere(0);
    field("New Lane Name");
    ImGui::InputText("##parameterLaneName", parameterClipName, sizeof(parameterClipName), ImGuiInputTextFlags_AutoSelectAll);
    field("Lane Type");
    ImGui::Combo("##parameterLaneType", &parameterClipType, kLaneTypeOptions, kLaneTypeOptionCount);
    ImGui::Separator();
    ImGui::PushTextWrapPos(column + 260.0f);
    ImGui::TextWrapped("%s", contentDescription(parameterClipType));
    if(laneTypeFromOptionIndex(parameterClipType) == ofxOceanodeTimelineLaneType::PianoRoll)
        ImGui::TextDisabled("Assign pitch, gate and velocity in the lane's Targets tab after creating it.");
    ImGui::PopTextWrapPos();
    ImGui::BeginDisabled(chosen == nullptr);
    const bool confirmed = ImGui::Button("Create Lane");
    ImGui::EndDisabled();
    if(confirmed && chosen != nullptr) {
        // Shown in the editor, where it is made; the track's row for this
        // parameter, or a new one.
        enterTimelineScope(timeline, parameterClip.timeline);
        auto& shown = scope(timeline);
        std::string bindingId;
        for(const auto& binding : track.bindings)
            if(binding.parameterPath == parameterClip.parameterPath) bindingId = binding.id;
        if(bindingId.empty()) bindingId = timeline.addBinding(shown, track.id, parameter);
        const auto* binding = timeline.getBinding(shown, track.id, bindingId);
        const std::string clipId = parameterLaneClipId;
        const auto laneId = binding == nullptr ? std::string()
            : addBoundLane(timeline, track.id, clipId, *binding, parameterClipType,
                           parameterClipName[0] == '\0' ? binding->parameterPath : std::string(parameterClipName));
        if(!laneId.empty()) {
            editorAnchorBindingId.clear();
            editorState.editorTrackId = track.id;
            editorState.editorClipId = clipId;
            editorState.editorLaneId = laneId;
            editorRowScope = {};
            editorState.clipEditorOpen = true;
            editorState.collapsedLaneIds.erase(laneId);
            selectedClips = {{track.id, clipId}};
            selectedTracks.clear();
        }
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if(ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) ImGui::CloseCurrentPopup();
}

void ofxOceanodeTimelineController::drawParameterTargetPopup(ofxOceanodeTimelineManager& timeline,
                                                             ofxOceanodeAbstractParameter& parameter,
                                                             const ofxOceanodeTimelineTrack& track) {
    const float column = ImGui::CalcTextSize("Clip").x + ImGui::GetStyle().ItemSpacing.x * 6.0f;
    auto field = [&](const char* label) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label);
        ImGui::SameLine(column);
        ImGui::SetNextItemWidth(260.0f);
    };
    // The track's row for this parameter, when it has one: a lane it
    // already drives is shown as such and cannot be picked again.
    std::string boundId;
    for(const auto& binding : track.bindings)
        if(binding.parameterPath == parameterClip.parameterPath) boundId = binding.id;
    auto drives = [&](const ofxOceanodeTimelineLane& lane) {
        return !boundId.empty() && std::find(lane.bindingIds.begin(), lane.bindingIds.end(), boundId) != lane.bindingIds.end();
    };
    auto laneLabel = [&](const ofxOceanodeTimelineLane& lane) {
        return (lane.name.empty() ? std::string(laneDisplayName(lane)) : lane.name) + "  [" + laneDisplayName(lane) + "]" +
               (drives(lane) ? "  (already a target)" : "");
    };
    field("Clip");
    const auto* clip = timeline.getClip(*timeline.timelineFor(parameterClip.timeline), track.id, parameterLaneClipId);
    if(ImGui::BeginCombo("##parameterTargetClip", clip == nullptr ? "" : clip->name.c_str())) {
        for(const auto& candidate : track.clips) {
            if(ImGui::Selectable((candidate.name + "##" + candidate.id).c_str(), candidate.id == parameterLaneClipId)) {
                parameterLaneClipId = candidate.id;
                parameterTargetLaneId = candidate.lanes.empty() ? std::string() : candidate.lanes.front().id;
            }
        }
        ImGui::EndCombo();
    }
    field("Lane");
    const ofxOceanodeTimelineLane* lane = nullptr;
    if(clip != nullptr)
        for(const auto& candidate : clip->lanes) if(candidate.id == parameterTargetLaneId) lane = &candidate;
    if(ImGui::BeginCombo("##parameterTargetLane", lane == nullptr ? "" : laneLabel(*lane).c_str())) {
        if(clip != nullptr)
            for(const auto& candidate : clip->lanes) {
                ImGui::BeginDisabled(drives(candidate));
                if(ImGui::Selectable((laneLabel(candidate) + "##" + candidate.id).c_str(), candidate.id == parameterTargetLaneId))
                    parameterTargetLaneId = candidate.id;
                ImGui::EndDisabled();
            }
        ImGui::EndCombo();
    }
    ImGui::Separator();
    ImGui::PushTextWrapPos(column + 260.0f);
    ImGui::TextWrapped(lane != nullptr && (lane->type == ofxOceanodeTimelineLaneType::PianoRoll || lane->type == ofxOceanodeTimelineLaneType::DrumGrid)
        ? "The lane plays this parameter in its next free role (pitch, gate, velocity...); change it in the lane's Targets tab."
        : "The lane drives this parameter too, alongside its other targets.");
    ImGui::PopTextWrapPos();
    const bool valid = lane != nullptr && !drives(*lane);
    ImGui::BeginDisabled(!valid);
    const bool confirmed = ImGui::Button("Add Target");
    ImGui::EndDisabled();
    if(confirmed && valid) {
        // Shown in the editor, where it is made; the track's row for this
        // parameter, or a new one.
        enterTimelineScope(timeline, parameterClip.timeline);
        auto& shown = scope(timeline);
        const std::string clipId = parameterLaneClipId, laneId = parameterTargetLaneId;
        std::string bindingId = boundId;
        if(bindingId.empty()) bindingId = timeline.addBinding(shown, track.id, parameter);
        if(!bindingId.empty() && timeline.addBindingToLane(shown, track.id, clipId, laneId, bindingId)) {
            editorAnchorBindingId.clear();
            editorState.editorTrackId = track.id;
            editorState.editorClipId = clipId;
            editorState.editorLaneId = laneId;
            editorRowScope = {};
            editorState.clipEditorOpen = true;
            editorState.collapsedLaneIds.erase(laneId);
            selectedClips = {{track.id, clipId}};
            selectedTracks.clear();
        }
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if(ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) ImGui::CloseCurrentPopup();
}
