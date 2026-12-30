//
//  ofxOceanodeTimelineControllerPaste.inl
//  ofxOceanodeTimeline
//
//  Copy and paste of tracks and clips, clip and MIDI files, and the popups
//  that finish a new track.
//  Part of ofxOceanodeTimelineController.cpp (it uses that file's includes and
//  helpers), included from it. Not compiled on its own.
//

// ---- Copy and paste of tracks and clips ----

// A track's colour, from its swatch or its menu: on one of several selected
// tracks, every selected track of that timeline takes it.
void ofxOceanodeTimelineController::setTrackColor(ofxOceanodeTimelineManager& timeline, ofxOceanodeTimelineSequence& sequence,
                                                  const std::string& trackId, const ofColor& color) {
    std::vector<std::string> ids{trackId};
    if(&sequence == &scope(timeline)) {
        if(selectedTracks.size() > 1 && selectedTracks.count(trackId) > 0) ids.assign(selectedTracks.begin(), selectedTracks.end());
    } else if(innerSelectedTracks.count({&sequence, trackId}) > 0) {
        for(const auto& selected : innerSelectedTracks) if(selected.first == &sequence && selected.second != trackId) ids.push_back(selected.second);
    }
    for(const auto& id : ids) if(auto* track = timeline.getTrack(sequence, id)) {
        track->color = color;
        timeline.syncChannelStrip(*track);   // a channel's strip takes it too
    }
}

void ofxOceanodeTimelineController::copyTracksAt(ofxOceanodeTimelineManager& timeline, const std::string& trackId) {
    std::vector<std::string> ids{trackId};
    if(selectedTracks.size() > 1 && selectedTracks.count(trackId) > 0) ids.assign(selectedTracks.begin(), selectedTracks.end());
    timeline.copyTracks(scope(timeline), ids);
}

void ofxOceanodeTimelineController::copyClipsAt(ofxOceanodeTimelineManager& timeline, const std::string& trackId,
                                                const std::string& clipId) {
    std::vector<std::pair<std::string, std::string>> clips{{trackId, clipId}};
    if(selectedClips.size() > 1 && selectedClips.count({trackId, clipId}) > 0) clips.assign(selectedClips.begin(), selectedClips.end());
    timeline.copyClips(scope(timeline), clips);
}

std::string ofxOceanodeTimelineController::pasteLabel(const ofxOceanodeTimelineManager& timeline, bool clips, bool here) const {
    using Kind = ofxOceanodeTimelineManager::TrackClipboard::Kind;
    const auto& copied = timeline.trackClipboard();
    if(copied.kind != (clips ? Kind::Clips : Kind::Tracks) || copied.count <= 0) return std::string();
    const std::string noun = clips ? "clip" : "track";
    std::string label = copied.count == 1 ? "Paste " + noun : "Paste " + ofToString(copied.count) + " " + noun + "s";
    return here ? label + " here" : label;
}

void ofxOceanodeTimelineController::copySelection(ofxOceanodeTimelineManager& timeline) {
    if(!selectedClips.empty())
        timeline.copyClips(scope(timeline), {selectedClips.begin(), selectedClips.end()});
    else if(!selectedTracks.empty())
        timeline.copyTracks(scope(timeline), {selectedTracks.begin(), selectedTracks.end()});
}

void ofxOceanodeTimelineController::pasteAtSelection(ofxOceanodeTimelineManager& timeline, double playheadBeat) {
    using Kind = ofxOceanodeTimelineManager::TrackClipboard::Kind;
    const auto kind = timeline.trackClipboard().kind;
    if(kind == Kind::None || shownSequence == nullptr) return;
    const auto& tracks = scope(timeline).tracks;
    if(kind == Kind::Tracks) {
        // After the last selected track (at the end when none is).
        std::string after;
        for(const auto& track : tracks) if(selectedTracks.count(track.id) > 0) after = track.id;
        trackPaste = {true, false, after, 0.0};
        return;
    }
    // Onto the first selected track, else the first selected clip's; at the playhead.
    std::string onto;
    for(const auto& track : tracks)
        if(!track.isFolder && selectedTracks.count(track.id) > 0) { onto = track.id; break; }
    // Copied in another pattern of this timeline, with no track chosen: each
    // clip onto the track it was copied from, at the beat it was at.
    if(onto.empty() && timeline.clipboardFromOtherPattern(scope(timeline))) {
        trackPaste = {true, true, std::string(), timeline.trackClipboard().firstBeat, true};
        return;
    }
    if(onto.empty())
        for(const auto& track : tracks) {
            for(const auto& clip : track.clips)
                if(selectedClips.count({track.id, clip.id}) > 0) { onto = track.id; break; }
            if(!onto.empty()) break;
        }
    trackPaste = {true, true, onto, snapBeat(std::max(0.0, playheadBeat))};
}

void ofxOceanodeTimelineController::serviceTrackPaste(ofxOceanodeTimelineManager& timeline) {
    if(!trackPaste.pending) return;
    const auto request = trackPaste;
    trackPaste = {};
    if(shownSequence == nullptr) return;
    auto& sequence = scope(timeline);
    std::string skipped;
    if(request.clips) {
        const auto made = timeline.pasteClips(sequence, request.trackId, request.beat, &skipped, request.ownTracks);
        if(!made.empty()) {
            selectedTracks.clear();
            selectedClips = {made.begin(), made.end()};
        }
        if(!skipped.empty())
            pasteNotice = "Not pasted: " + skipped + ".\n\nAudio clips go on an audio track, automation clips on an "
                          "automation track; a macro's clips on a track playing the same macro, keyframes on "
                          "the Global Track of the timeline's own canvas.";
    } else {
        const auto made = timeline.pasteTracks(sequence, request.trackId, &skipped);
        if(!made.empty()) {
            selectedClips.clear();
            selectedTracks = {made.begin(), made.end()};
        }
        if(!skipped.empty())
            pasteNotice = "Not pasted: " + skipped + ".\n\nA timeline has one Global Track, of its own canvas; "
                          "a track playing a timeline stays in that timeline's canvas, and never plays the "
                          "timeline it is in (nor one that plays it).";
    }
    if(!skipped.empty()) requestPasteNoticePopup = true;
}

void ofxOceanodeTimelineController::drawPasteNoticePopup() {
    if(requestPasteNoticePopup) { ImGui::OpenPopup("Note##trackPasteNotice"); requestPasteNoticePopup = false; }
    centerNextModal();
    if(ImGui::BeginPopupModal("Note##trackPasteNotice", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 420.0f);
        ImGui::TextUnformatted(pasteNotice.c_str());
        ImGui::PopTextWrapPos();
        if(ImGui::Button("OK") || ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_Enter, false))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

void ofxOceanodeTimelineController::serviceClipFileRequest(ofxOceanodeTimelineManager& timeline) {
    const auto request = clipFileRequest;
    clipFileRequest = ClipFileRequest::None;
    if(request == ClipFileRequest::None) return;
    clipFileErrorMessage.clear();
    if(request == ClipFileRequest::Save) {
        const auto* clip = timeline.getClip(scope(timeline), clipFileTrackId, clipFileClipId);
        if(clip == nullptr) return;
        std::string name = clip->name;
        for(auto& c : name) if(c == '/' || c == '\\' || c == ':') c = '_';
        const auto result = ofSystemSaveDialog(name + ".oceanodeclip", "Save reusable clip");
        if(!result.bSuccess) return;
        std::string path = result.filePath;
        if(ofFilePath::getFileExt(path).empty()) path += ".oceanodeclip";
        if(!timeline.saveClipFile(scope(timeline), clipFileTrackId, clipFileClipId, path, &clipFileErrorMessage))
            requestClipFileErrorPopup = true;
    } else {
        const auto result = ofSystemLoadDialog("Load reusable Oceanode clip", false);
        if(!result.bSuccess) return;
        clipImportDocument = ofxOceanodeTimelineManager::readClipFile(result.filePath, &clipFileErrorMessage);
        if(clipImportDocument.is_null()) { requestClipFileErrorPopup = true; return; }
        clipImportTargetPaths.clear();
        clipTargetSearch[0] = '\0';
        const bool wave = clipImportDocument["track"].value("isWaveTrack", false);
        const auto* track = timeline.getTrack(scope(timeline), clipFileTrackId);
        if(track == nullptr || track->isWaveTrack != wave) clipFileTrackId.clear();
        requestClipImportPopup = true;
    }
}

void ofxOceanodeTimelineController::serviceMidiFileRequest(ofxOceanodeTimelineManager& timeline) {
    using Request = ofxOceanodeTimelineLaneEditorContext::MidiFile;
    if(midiFileRequest == Request::None) return;
    const auto request = midiFileRequest;
    auto* sequence = midiFileSequence;
    midiFileRequest = Request::None;
    midiFileSequence = nullptr;
    // (The timeline it was asked in may be gone by now: a macro's, deleted.)
    if(sequence == nullptr || !timeline.isLiveSequence(*sequence)) return;
    const auto* clip = timeline.getClip(*sequence, midiFileTrackId, midiFileClipId);
    const auto* lane = timeline.getLane(*sequence, midiFileTrackId, midiFileClipId, midiFileLaneId);
    if(clip == nullptr || lane == nullptr || lane->type != ofxOceanodeTimelineLaneType::PianoRoll) return;
    clipFileErrorMessage.clear();
    if(request == Request::Export) {
        std::string name = clip->name + (clip->lanes.size() > 1 ? " " + lane->name : std::string());
        for(auto& c : name) if(c == '/' || c == '\\' || c == ':') c = '_';
        const auto result = ofSystemSaveDialog(name + ".mid", "Export MIDI file");
        if(!result.bSuccess) return;
        std::string path = result.filePath;
        if(ofFilePath::getFileExt(path).empty()) path += ".mid";
        // (The dialog ran its own event loop: look the lane up again.)
        clip = timeline.isLiveSequence(*sequence) ? timeline.getClip(*sequence, midiFileTrackId, midiFileClipId) : nullptr;
        lane = clip != nullptr ? timeline.getLane(*sequence, midiFileTrackId, midiFileClipId, midiFileLaneId) : nullptr;
        if(lane == nullptr) return;
        // (No tempo in the file: a timeline may run on a clock of its own, and
        // the notes are on the beat grid whatever plays them.)
        if(!ofxOceanodeTimelineMidiFile::save(path, lane->pianoNotes, ofxOceanodeTimelineClipTime::sourceDuration(*clip),
                                              0.0, timeline.getTimeSignatureNumerator(),
                                              timeline.getTimeSignatureDenominator(), &clipFileErrorMessage))
            requestClipFileErrorPopup = true;
        return;
    }
    if(timeline.isEditLocked()) return;
    const auto result = ofSystemLoadDialog("Import MIDI file", false);
    if(!result.bSuccess) return;
    ofxOceanodeTimelineMidiFile::Contents file;
    if(!ofxOceanodeTimelineMidiFile::load(result.filePath, file, &clipFileErrorMessage)) {
        requestClipFileErrorPopup = true;
        return;
    }
    if(file.notes.empty()) {
        clipFileErrorMessage = "The MIDI file has no notes.";
        requestClipFileErrorPopup = true;
        return;
    }
    if(!timeline.isLiveSequence(*sequence)) return;
    // One undo step of its own (the click's gesture ended before the dialog).
    timeline.beginTimelineEdit(*sequence);
    // The notes' indices change: nothing selected or dragged outlives them.
    laneEditors.clearSelection();
    timeline.setPianoLaneNotes(*sequence, midiFileTrackId, midiFileClipId, midiFileLaneId, std::move(file.notes), file.lengthBeats);
    if(timeline.endTimelineEdit(*sequence)) {
        undoOrder.push_back(sequence);
        redoOrder.clear();
    }
}

void ofxOceanodeTimelineController::drawClipImportPopup(ofxOceanodeTimelineManager& timeline) {
    if(requestClipFileErrorPopup) {
        ImGui::OpenPopup("Clip file error"); requestClipFileErrorPopup = false;
    }
    centerNextModal();
    if(ImGui::BeginPopupModal("Clip file error", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 480.0f);
        ImGui::TextUnformatted(clipFileErrorMessage.c_str());
        ImGui::PopTextWrapPos();
        if(ImGui::Button("Close")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if(requestClipImportPopup) {
        ImGui::OpenPopup("Load reusable clip"); requestClipImportPopup = false;
    }
    ImGui::SetNextWindowSize(ImVec2(620, 0), ImGuiCond_Appearing);
    centerNextModal();
    if(!ImGui::BeginPopupModal("Load reusable clip", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    if(clipImportDocument.is_null()) { ImGui::CloseCurrentPopup(); ImGui::EndPopup(); return; }
    const auto& track = clipImportDocument["track"];
    const auto& clip = track["clips"][0];
    const std::string name = clip.value("name", std::string("Clip"));
    const bool wave = track.value("isWaveTrack", false);
    ImGui::TextWrapped("%s | %.3f beats | %zu lanes", name.c_str(), clip.value("durationBeats", 4.0),
        clip.contains("lanes") && clip["lanes"].is_array() ? clip["lanes"].size() : 0);
    const auto* destination = timeline.getTrack(scope(timeline), clipFileTrackId);
    if(ImGui::BeginCombo("Destination track", destination ? destination->name.c_str() : "New track")) {
        if(ImGui::Selectable("New track", clipFileTrackId.empty())) clipFileTrackId.clear();
        for(const auto& candidate : scope(timeline).tracks) {
            if(candidate.isWaveTrack != wave || candidate.isFolder || candidate.isMarkerTrack) continue;
            if(ImGui::Selectable((candidate.name + "##" + candidate.id).c_str(), clipFileTrackId == candidate.id))
                clipFileTrackId = candidate.id;
        }
        ImGui::EndCombo();
    }
    ImGui::InputDouble("Start beat", &clipImportBeat, 0.25, 1.0, "%.3f");
    if(!track["bindings"].empty()) {
        ImGui::TextWrapped("Choose a new target for each saved parameter. Unassigned lanes keep all their content; connect them later in the lane's Targets tab.");
        const auto& candidates = patchTargetPaths();
        ImGui::InputText("Filter targets", clipTargetSearch, sizeof(clipTargetSearch));
        ImGui::BeginChild("##savedClipTargets", ImVec2(0, 240), true);
        for(const auto& binding : track["bindings"]) {
            const auto id = binding.value("id", std::string());
            const auto label = binding.value("parameterPath", std::string("Target"));
            ImGui::PushID(id.c_str());
            ImGui::TextWrapped("%s", label.c_str());
            // Make the saved pitch/gate/velocity meaning visible even when node names change.
            std::set<std::string> uses;
            if(clip.contains("lanes")) for(const auto& lane : clip["lanes"]) {
                const auto laneName = lane.value("name", std::string("Lane"));
                if(lane.value("pianoPitchBindingId", std::string()) == id) uses.insert(laneName + ": pitch");
                if(lane.value("pianoGateBindingId", std::string()) == id) uses.insert(laneName + ": gate");
                if(lane.value("pianoVelocityBindingId", std::string()) == id) uses.insert(laneName + ": velocity");
            }
            for(const auto& use : uses) ImGui::TextDisabled("%s", use.c_str());
            auto& selected = clipImportTargetPaths[id];
            ImGui::SetNextItemWidth(-1);
            if(ImGui::BeginCombo("##target", selected.empty() ? "Unassigned" : selected.c_str())) {
                if(ImGui::Selectable("Unassigned", selected.empty())) selected.clear();
                for(const auto& path : candidates) {
                    if(clipTargetSearch[0] && asciiLower(path).find(asciiLower(std::string(clipTargetSearch))) == std::string::npos) continue;
                    if(ImGui::Selectable(path.c_str(), selected == path)) selected = path;
                }
                ImGui::EndCombo();
            }
            ImGui::Separator();
            ImGui::PopID();
        }
        ImGui::EndChild();
    }
    if(wave) {
        const auto media = clip.value("waveFilePath", std::string());
        if(!media.empty() && !ofFile::doesFileExist(media))
            ImGui::TextWrapped("Audio source is missing. You can load the clip and use Replace sample to relink it.");
    }
    if(!clipFileErrorMessage.empty()) ImGui::TextWrapped("%s", clipFileErrorMessage.c_str());
    if(ImGui::Button("Load clip")) {
        const auto imported = timeline.importClip(scope(timeline), clipImportDocument, clipFileTrackId, clipImportBeat,
            clipImportTargetPaths, &clipFileErrorMessage);
        if(!imported.second.empty()) {
            selectedTracks.clear(); selectedClips = {imported};
            editorState.editorTrackId = imported.first;
            editorState.editorClipId = imported.second;
            const auto* added = timeline.getClip(scope(timeline), imported.first, imported.second);
            editorState.editorLaneId = added == nullptr || added->lanes.empty() ? std::string() : added->lanes.front().id;
            editorRowScope = {};
            editorState.clipEditorOpen = true;
            clipImportDocument = ofJson();
            ImGui::CloseCurrentPopup();
        }
    }
    ImGui::SameLine();
    if(ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        clipImportDocument = ofJson(); ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void ofxOceanodeTimelineController::drawPendingTrackPopup() {
    // Deliberately independent of draw() and this editor's window: see the
    // declaration's comment in the header for why. This must work even on
    // a frame where this editor's ImGui::Begin() is never called at all.
    if(container == nullptr) return;
    auto& timeline = container->getTimelineManager();
    // If the timeline was hidden last frame, commit actions performed by
    // canvas parameter menus. Visible-window gestures finish after draw(),
    // including edits applied on mouse release.
    if(lastTimelineDrawFrame < ImGui::GetFrameCount() - 1)
        finishHistoryGesture(timeline);
    beginHistoryGesture(timeline);

    for(const auto& lane : timeline.consumePendingParameterLanes()) {
        // On the timeline the request names: shown first when another is.
        if(!lane.ref.timeline.empty() && !(ofxOceanodeTimelineManager::normalizedRef(scopeRef()) == lane.ref))
            enterTimelineScope(timeline, lane.ref);
        const std::pair<std::string, std::string> request{lane.trackId, lane.bindingId};
        const auto* track = timeline.getTrack(scope(timeline), request.first);
        const auto* binding = timeline.getBinding(scope(timeline), request.first, request.second);
        if(track == nullptr || track->isWaveTrack || binding == nullptr) continue;
        auto usable = [&](const std::string& id) {
            const auto* clip = timeline.getClip(scope(timeline), request.first, id);
            return clip != nullptr;
        };
        std::string clipId;
        // A selected clip takes priority over a different open editor.
        for(const auto& selected : selectedClips)
            if(selected.first == request.first && usable(selected.second)) { clipId = selected.second; break; }
        if(clipId.empty() && editorState.clipEditorOpen && editorState.editorTrackId == request.first && usable(editorState.editorClipId))
            clipId = editorState.editorClipId;
        const double beat = container->getTransportState().beatPosition;
        if(clipId.empty()) {
            const ofxOceanodeTimelineClip* atPlayhead = nullptr;
            const ofxOceanodeTimelineClip* onlyClip = nullptr;
            size_t count = 0;
            for(const auto& clip : track->clips) {
                onlyClip = &clip; ++count;
                if(beat >= clip.startBeat && beat < clip.startBeat + clip.durationBeats &&
                   (atPlayhead == nullptr || clip.startBeat >= atPlayhead->startBeat)) atPlayhead = &clip;
            }
            if(atPlayhead != nullptr) clipId = atPlayhead->id;
            else if(count == 1) clipId = onlyClip->id;
        }
        // A chord bank's gates: a Chords lane, four bars to write a progression in.
        ofxOceanodeTimelineInstrument chordBank;
        const bool chords = ofxOceanodeTimelineChordInstrument(container->findTimelineParameter(binding->parameterPath), &chordBank);
        if(clipId.empty()) clipId = timeline.createClip(scope(timeline), request.first, track->name, snapBeat(beat),
                                                        timeline.beatsPerBarOf(scope(timeline)) * (chords ? 4 : 1));
        auto* clip = timeline.getClip(scope(timeline), request.first, clipId);
        if(clip == nullptr) continue;
        std::string laneId;
        for(const auto& lane : clip->lanes)
            if(std::find(lane.bindingIds.begin(), lane.bindingIds.end(), request.second) != lane.bindingIds.end()) { laneId = lane.id; break; }
        if(laneId.empty()) {
            // Named by the parameter's whole path, as every lane made for a parameter.
            laneId = timeline.createLane(scope(timeline), request.first, clipId, binding->parameterPath, binding->laneType);
            timeline.addBindingToLane(scope(timeline), request.first, clipId, laneId, request.second);
            auto* lane = timeline.getLane(scope(timeline), request.first, clipId, laneId);
            if(lane != nullptr && binding->valueType == typeid(bool).name()) makeToggleLane(lane);
            if(lane != nullptr && chords) {
                timeline.setLaneMultiRowCount(scope(timeline), request.first, clipId, laneId, std::max(1, chordBank.voices));
                lane->name = "Chords";
                lane->beatsPerStep = 1.0;   // chords on beats; Division makes it finer
            }
            // (addBindingToLane gave the lane its parameter's range.)
        }
        editorState.editorTrackId = request.first; editorState.editorClipId = clipId; editorState.editorLaneId = laneId;
        editorRowScope = {};
        editorState.clipEditorOpen = true;
        editorState.collapsedLaneIds.erase(laneId);
        selectedClips = {{request.first, clipId}}; selectedTracks.clear();
        timeline.getTrack(scope(timeline), request.first)->collapsed = false;
        timeline.invalidateSchedule();
    }

    std::string requestedRename;
    bool isNewTrack = false;
    ofxOceanodeTimelineManager::TimelineRef renameRef;
    if(timeline.consumePendingTrackRename(requestedRename, &isNewTrack, &renameRef)) {
        if(!renameRef.timeline.empty() && !(ofxOceanodeTimelineManager::normalizedRef(scopeRef()) == renameRef))
            enterTimelineScope(timeline, renameRef);
        pendingTrackId = requestedRename;
        if(const auto* track = timeline.getTrack(scope(timeline), pendingTrackId)) {
            std::strncpy(pendingTrackName, track->name.c_str(), sizeof(pendingTrackName) - 1);
            pendingTrackName[sizeof(pendingTrackName) - 1] = '\0';
            pendingNewTrackDialog = isNewTrack;
            requestRenamePopup = true;
        }
    }
    if(requestRenamePopup) {
        // Pin it to the main viewport and center it, regardless of which
        // window/viewport happens to be focused when this fires -- see
        // drawRenamePopup for the SetNextWindowPos/SetNextWindowViewport
        // calls that actually do this.
        ImGui::OpenPopup(pendingNewTrackDialog ? "New Timeline Track" : "Rename Timeline Track");
        requestRenamePopup = false;
    }
    drawRenamePopup(timeline);

    // "Add to Timeline" from a parameter's right-click menu.
    ofxOceanodeTimelineManager::ParameterClipRequest parameterClipRequest;
    if(timeline.consumeParameterClipRequest(parameterClipRequest)) openParameterClipDialog(timeline, parameterClipRequest);
    if(requestParameterClipPopup) {
        ImGui::OpenPopup("Add to Timeline##parameterClip");
        requestParameterClipPopup = false;
    }
    drawParameterClipPopup(timeline);

    // "Add to Timeline as Piano Roll..." from a parameter's right-click menu.
    ofxOceanodeTimelineManager::TimelineRef noteRef;
    if(auto* noteSource = timeline.consumePendingNoteGroupSetup(&noteRef)) {
        if(!noteRef.timeline.empty() && !(ofxOceanodeTimelineManager::normalizedRef(scopeRef()) == noteRef))
            enterTimelineScope(timeline, noteRef);
        openNoteGroupSetup(timeline, noteSource, std::string(), std::string());
    }
    if(requestNoteSetupPopup) {
        ImGui::OpenPopup("Piano Roll##noteGroupSetup");
        requestNoteSetupPopup = false;
    }
    drawNoteGroupSetupPopup(timeline);
    // "+ Track > Instrument": the track the request made, or why not.
    serviceCreatedChannels(timeline);
}
