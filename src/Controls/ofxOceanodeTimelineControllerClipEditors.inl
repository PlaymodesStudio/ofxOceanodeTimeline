//
//  ofxOceanodeTimelineControllerClipEditors.inl
//  ofxOceanodeTimeline
//
//  What edits a clip: the piano roll window, the clip settings window, the
//  target inspector, Wave clip properties and filter, and the lane editors.
//  Part of ofxOceanodeTimelineController.cpp (it uses that file's includes and
//  helpers), included from it. Not compiled on its own.
//

void ofxOceanodeTimelineController::openPianoRollWindow(const std::string& trackId, const std::string& clipId,
                                                        const std::string& laneId) {
    const bool same = pianoWindowOpen && pianoWindowLaneId == laneId && pianoWindowClipId == clipId && pianoWindowRef == scopeRef();
    pianoWindowOpen = true;
    pianoWindowFocus = true;
    pianoWindowTrackId = trackId;
    pianoWindowClipId = clipId;
    pianoWindowLaneId = laneId;
    pianoWindowRef = scopeRef();
    if(!same) { pianoWindowZoom = 1.0f; pianoWindowScrollX = 0.0f; }
}

// The side panels' controls stop short of their right edge, clear of the
// panel's scrollbar and of the section ending there: widgets that fill the
// width (GetContentRegionAvail) end this many pixels earlier.
static void reservePanelRightMargin(float margin = 8.0f) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    window->ContentRegionRect.Max.x = std::max(window->DC.CursorPos.x + 40.0f, window->ContentRegionRect.Max.x - margin);
    window->WorkRect.Max.x = std::max(window->DC.CursorPos.x + 40.0f, window->WorkRect.Max.x - margin);
}

void ofxOceanodeTimelineController::drawPianoRollWindow(ofxOceanodeTimelineManager& timeline, double endBeat, double beatPosition) {
    if(!pianoWindowOpen) return;
    // The loop Space replaced with the clip's range, back as it was.
    auto restoreLoop = [&]() {
        if(!pianoWindowLoopSaved) return;
        pianoWindowLoopSaved = false;
        const auto* current = timeline.playSettings(pianoWindowRef);
        if(current == nullptr) return;
        // (A loop changed by hand since is the user's: it stays.)
        if(!current->loopEnabled || current->loopStartBeat != pianoWindowSetLoopStart ||
           current->loopEndBeat != pianoWindowSetLoopEnd) return;
        auto settings = *current;
        settings.loopEnabled = pianoWindowPrevLoopEnabled;
        settings.loopStartBeat = pianoWindowPrevLoopStart;
        settings.loopEndBeat = pianoWindowPrevLoopEnd;
        timeline.setPlaySettings(pianoWindowRef, settings);
    };
    auto close = [&]() { restoreLoop(); pianoWindowOpen = false; };
    if(!(pianoWindowRef == scopeRef())) { close(); return; }
    const RowScopeGuard outer(*this, nullptr);
    auto* track = timeline.getTrack(scope(timeline), pianoWindowTrackId);
    auto* clip = track == nullptr ? nullptr : timeline.getClip(scope(timeline), track->id, pianoWindowClipId);
    auto* lane = clip == nullptr ? nullptr : timeline.getLane(scope(timeline), track->id, clip->id, pianoWindowLaneId);
    if(lane == nullptr || !ofxOceanodeTimelineLaneUsesNoteRoles(lane->type)) { close(); return; }
    const bool drumGrid = lane->type == ofxOceanodeTimelineLaneType::DrumGrid;
    // What the window shows and Space loops: the whole clip, or of a clip that
    // repeats its content, one pass of it (the content every repeat plays).
    // A consolidated clip has its repeats written out: it shows them all.
    const double shownLength = ofxOceanodeTimelineClipTime::showsRepeats(*clip)
        ? std::min(clip->durationBeats, ofxOceanodeTimelineClipTime::cycleDuration(*clip))
        : clip->durationBeats;

    // Big, in the middle, the first time; then where and as large as it was left.
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowSize(ImVec2(viewport->WorkSize.x * 0.8f, viewport->WorkSize.y * 0.75f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + viewport->WorkSize.y * 0.5f),
                            ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    if(pianoWindowFocus) { ImGui::SetNextWindowFocus(); pianoWindowFocus = false; }
    const std::string title = std::string(drumGrid ? "Drum grid - " : "Piano roll - ") + track->name + " / " + clip->name +
        (clip->lanes.size() > 1 ? " / " + lane->name : std::string()) + "###timelinePianoRoll" + ofToString(windowId);
    bool open = true;
    // Floating, always in front, as the morph windows are: an OS window of its
    // own kept above the application's, so a click on the canvas or the
    // timeline does not send it behind them. Only closing it hides it. It also
    // docks, like any other window: dragged by its title onto a dock target,
    // it joins that dock node (the class's flags then no longer apply), and
    // dragged out again it floats on top as before.
    static ImGuiWindowClass floating;
    floating.ViewportFlagsOverrideSet = ImGuiViewportFlags_TopMost | ImGuiViewportFlags_NoAutoMerge;
    ImGui::SetNextWindowClass(&floating);
    const ImVec2 windowMouse = ImGui::GetIO().MousePos;
    const bool overHeaders = drumGrid && windowMouse.x >= pianoWindowHeaderMin.x && windowMouse.x < pianoWindowHeaderMax.x &&
                             windowMouse.y >= pianoWindowHeaderMin.y && windowMouse.y < pianoWindowHeaderMax.y;
    // Cmd+Z / Shift+Cmd+Z in this window: the timeline window's keys only
    // reach it while that one has focus, which a docked roll takes from it.
    // Stepped after End: undo replaces the clip and lane drawn here.
    bool historyRequested = false;
    bool historyRedo = false;
    if(ImGui::Begin(title.c_str(), &open, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                                          (overHeaders ? ImGuiWindowFlags_NoMove : ImGuiWindowFlags_None))) {
        const auto& historyIO = ImGui::GetIO();
        if(!timeline.isEditLocked() && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
           !historyIO.WantTextInput && !ImGui::IsAnyItemActive() &&
           !ImGui::IsMouseDown(0) && !ImGui::IsMouseDown(1) && !historyIO.KeyAlt &&
           !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) &&
           (historyIO.KeyCtrl || historyIO.KeySuper) && ImGui::IsKeyPressed(ImGuiKey_Z, false)) {
            historyRequested = true;
            historyRedo = historyIO.KeyShift;
        }
        // Space plays the clip's range in a loop, from its start; again, it
        // pauses and the timeline's loop is back as it was. (Before the edit
        // lock's guard, which hides the keys: a locked timeline still plays.)
        if(ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
           !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive() &&
           ImGui::IsKeyPressed(ImGuiKey_Space, false)) {
            const auto shown = scopeRef();
            const auto shownTransport = timeline.transportFor(shown);
            const auto globalTransport = container->getTransport();
            const bool playing = shownTransport != nullptr ? shownTransport->getState().isPlaying
                                                           : container->getTransportState().isPlaying;
            if(playing) {
                if(shownTransport != nullptr) timeline.stopTimeline(shown, false);
                else if(globalTransport != nullptr) globalTransport->pause();
                restoreLoop();
            } else if(const auto* current = timeline.playSettings(shown)) {
                // (A loop still the one set here is not the one to put back.)
                if(pianoWindowLoopSaved && (!current->loopEnabled || current->loopStartBeat != pianoWindowSetLoopStart ||
                                            current->loopEndBeat != pianoWindowSetLoopEnd)) pianoWindowLoopSaved = false;
                if(!pianoWindowLoopSaved) {
                    pianoWindowLoopSaved = true;
                    pianoWindowPrevLoopEnabled = current->loopEnabled;
                    pianoWindowPrevLoopStart = current->loopStartBeat;
                    pianoWindowPrevLoopEnd = current->loopEndBeat;
                }
                pianoWindowSetLoopStart = clip->startBeat;
                pianoWindowSetLoopEnd = clip->startBeat + std::max(1.0 / kPPQ, shownLength);
                setShownLoop(timeline, pianoWindowSetLoopStart, pianoWindowSetLoopEnd);
                seekShownTimeline(timeline, clip->startBeat);
                if(shownTransport != nullptr) timeline.playTimeline(shown);
                else if(globalTransport != nullptr) globalTransport->play();
            }
        }

        const ReadOnlyInputGuard readOnly(timeline.isEditLocked());
        const ScheduledContentEditGuard scheduledEdits(timeline, scope(timeline), track->id, clip->id);
        const float fallbackBpm = container->getTransportState().bpm;
        auto& laneEditor = laneEditors.forType(lane->type);

        // Zoom: 1 fits the clip in the window.
        ImGui::SetNextItemWidth(160.0f);
        ImGui::SliderFloat("##pianoWindowZoom", &pianoWindowZoom, 1.0f, 64.0f, "Zoom x%.1f", ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
        if(ImGui::IsItemHovered()) ImGui::SetTooltip(drumGrid ? "Horizontal zoom: x1 fits the clip (one pass of a repeating clip) in the window.\nThe wheel (or Cmd/Ctrl + wheel) zooms at the mouse; a sideways swipe or Shift + wheel scrolls."
                                                    : "Horizontal zoom: x1 fits the clip (one pass of a repeating clip) in the window.\nCmd/Ctrl + wheel zooms at the mouse, Shift + wheel scrolls.");
        ImGui::SameLine();
        if(ImGui::SmallButton("Fit##pianoWindow")) { pianoWindowZoom = 1.0f; pianoWindowScrollX = 0.0f; }
        ImGui::SameLine();
        ImGui::TextDisabled(drumGrid ? "Space: loop what is shown. Right-click a hit: edit it. Delete: remove the selection."
                                     : "Space: loop what is shown. Right-click a note: properties. Delete: remove the selection.");

        const ImVec2 available = ImGui::GetContentRegionAvail();
        // The properties pane: its default width, or as dragged; the roll keeps at least 160 px.
        const float splitterWidth = std::max(6.0f, ImGui::GetStyle().ItemSpacing.x);
        // A window shrunk to no content height still gives the pane and its handle 1 px:
        // InvisibleButton asserts on a zero size.
        const float paneHeight = std::max(1.0f, available.y);
        const float defaultPanelWidth = std::min(std::max(200.0f, kLabelWidth - 10.0f), std::max(120.0f, available.x * 0.4f));
        const float panelWidth = ofClamp(pianoWindowPanelWidth > 0.0f ? pianoWindowPanelWidth : defaultPanelWidth,
                                         120.0f, std::max(120.0f, available.x - splitterWidth - 160.0f));
        pianoWindowFocusedLaneId = lane->id;
        // The view comes with the canvas, further down: the tabs read its snap only.
        const float keyboardReserve = laneEditors.keyboardReserve(lane->type);
        const float scrollbarHeight = ImGui::GetStyle().ScrollbarSize;
        const float canvasWidth = std::max(40.0f, available.x - panelWidth - splitterWidth);
        const float rollWidth = std::max(20.0f, canvasWidth - keyboardReserve);
        const ofxOceanodeTimelineEditorView fitView(timeline, fallbackBpm, endBeat, snapEnabled, effectiveRulerSnapBeats);
        const double clipEnd = clip->startBeat + std::max(1e-6, shownLength);
        const float fitPixels = std::max(1.0f, fitView.beatToPixels(clipEnd) - fitView.beatToPixels(clip->startBeat));
        const double ratio = std::max(1e-6, static_cast<double>(rollWidth) * pianoWindowZoom / fitPixels);
        const ofxOceanodeTimelineEditorView view(timeline, fallbackBpm, endBeat, snapEnabled, effectiveRulerSnapBeats, 0.0, ratio);
        const auto& targets = patchTargets();
        ofxOceanodeTimelineLaneEditorContext context{timeline, *container, scope(timeline), *track, *clip, *lane,
                                                   view, pianoWindowFocusedLaneId, true, {}, targets.paths, targets.groups};
        laneEditor.drawToolWindows(context);

        // The lane's tabs, as in its inline editor (Lane first: the one it opens on).
        ImGui::BeginChild("##pianoWindowProperties", ImVec2(panelWidth, paneHeight), false);
        reservePanelRightMargin();
        if(ImGui::BeginTabBar("##pianoWindowTabs", ImGuiTabBarFlags_FittingPolicyResizeDown)) {
            if(ImGui::BeginTabItem("Lane")) {
                laneEditor.drawProperties(context);
                ImGui::EndTabItem();
            }
            // Pitch, gate and velocity, and the note handles (a strip each).
            if(ImGui::BeginTabItem("Targets")) {
                laneEditor.drawTargets(context);
                ImGui::EndTabItem();
            }
            if(laneEditor.hasMutation() && ImGui::BeginTabItem("Mutate")) {
                laneEditor.drawMutation(context);
                ImGui::EndTabItem();
            }
            if(laneEditor.hasRandomDeviation() && ImGui::BeginTabItem("Rndm")) {
                laneEditor.drawRandomDeviation(context);
                ImGui::EndTabItem();
            }
            if(const char* extraTab = laneEditor.extraTabLabel()) {
                if(ImGui::BeginTabItem(extraTab)) {
                    laneEditor.drawExtraTab(context);
                    ImGui::EndTabItem();
                }
            }
            if(const char* mixerTab = laneEditor.mixerTabLabel()) {
                if(ImGui::BeginTabItem(mixerTab)) {
                    laneEditor.drawMixerTab(context);
                    ImGui::EndTabItem();
                }
            }
            if(const char* toolTab = laneEditor.toolTabLabel()) {
                if(ImGui::BeginTabItem(toolTab)) {
                    laneEditor.drawToolTab(context);
                    ImGui::EndTabItem();
                }
            }
            ImGui::EndTabBar();
        }
        ImGui::EndChild();
        if(!context.requestedTargetPath.empty())
            pendingTargetAssignment = {track->id, clip->id, lane->id, context.requestedTargetPath, context.requestedTargetRole, &scope(timeline)};
        if(!context.noteGroupToEdit.empty()) openNoteGroupSetup(timeline, nullptr, track->id, context.noteGroupToEdit);
        if(context.midiFileRequest != ofxOceanodeTimelineLaneEditorContext::MidiFile::None) {
            midiFileRequest = context.midiFileRequest;
            midiFileTrackId = track->id;
            midiFileClipId = clip->id;
            midiFileLaneId = lane->id;
            midiFileSequence = &scope(timeline);
        }

        // Between the pane and the roll: a handle that drags the pane's width
        // (a double-click puts the default back).
        ImGui::SameLine(0.0f, 0.0f);
        {
            const ImVec2 at = ImGui::GetCursorScreenPos();
            ImGui::InvisibleButton("##pianoWindowPanelSplitter", ImVec2(splitterWidth, paneHeight));
            const bool hovered = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
            if(hovered || active) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            if(active && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f))
                pianoWindowPanelWidth = panelWidth + ImGui::GetIO().MouseDelta.x;
            if(hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) pianoWindowPanelWidth = 0.0f;
            if(hovered || active) {
                const float x = at.x + splitterWidth * 0.5f;
                ImGui::GetWindowDrawList()->AddLine(ImVec2(x, at.y), ImVec2(x, at.y + paneHeight),
                                                    ImGui::GetColorU32(active ? ImGuiCol_SeparatorActive : ImGuiCol_SeparatorHovered), 2.0f);
            }
            if(hovered && !active) ImGui::SetTooltip("Drag: the properties' width. Double-click: back to the default.");
        }
        ImGui::SameLine(0.0f, 0.0f);
        const ImVec2 canvasMin = ImGui::GetCursorScreenPos();
        const ImVec2 canvasMax(canvasMin.x + canvasWidth, canvasMin.y + std::max(60.0f, available.y - scrollbarHeight - 10.0f));   // (room under MUT for a zero's handle)
        const float zoneLeft = canvasMin.x + keyboardReserve;
        const float contentPixels = view.beatToPixels(clipEnd) - view.beatToPixels(clip->startBeat);
        const float maxScroll = std::max(0.0f, contentPixels - rollWidth);
        // A drum grid's row headers are left out of the canvas's button, as in
        // the inline editor: their M / S, length fields and menus are theirs.
        if(drumGrid) {
            pianoWindowHeaderMin = canvasMin;
            pianoWindowHeaderMax = ImVec2(zoneLeft, canvasMax.y);
            ImGui::Dummy(ImVec2(keyboardReserve, canvasMax.y - canvasMin.y));
            ImGui::SameLine(0.0f, 0.0f);
            ImGui::InvisibleButton("##pianoWindowCanvas", ImVec2(std::max(1.0f, canvasMax.x - zoneLeft), canvasMax.y - canvasMin.y));
        } else {
            pianoWindowHeaderMin = pianoWindowHeaderMax = ImVec2(0.0f, 0.0f);
            ImGui::InvisibleButton("##pianoWindowCanvas", ImVec2(canvasMax.x - canvasMin.x, canvasMax.y - canvasMin.y));
        }
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const bool canvasHovered = ImGui::IsItemHovered() && mouse.x >= zoneLeft;
        // (Over the keys, and with Alt over the notes, the wheel is the
        // roll's: up and down, Cmd/Ctrl to zoom the keys.)
        // A drum grid has no keys to scroll: its wheel is the timeline's
        // (vertical zooms at the mouse, horizontal or Shift scrolls).
        if(ImGui::IsItemHovered() && mouse.x >= zoneLeft && !ImGui::GetIO().KeyAlt) {
            const auto& io = ImGui::GetIO();
            const bool zoomKey = io.KeyCtrl || io.KeySuper;
            const bool verticalMostly = std::abs(io.MouseWheel) > std::abs(io.MouseWheelH);
            if(io.MouseWheel != 0.0f && !io.KeyShift && (zoomKey || (drumGrid && verticalMostly))) {
                // Zoom keeping the beat under the mouse where it is.
                const float before = pianoWindowZoom;
                pianoWindowZoom = ofClamp(pianoWindowZoom * std::pow(1.2f, io.MouseWheel), 1.0f, 64.0f);
                const float at = std::max(0.0f, mouse.x - zoneLeft);
                pianoWindowScrollX = (pianoWindowScrollX + at) * (pianoWindowZoom / before) - at;
            } else {
                const float wheel = io.MouseWheelH != 0.0f ? io.MouseWheelH : io.KeyShift ? io.MouseWheel : 0.0f;
                pianoWindowScrollX -= wheel * 60.0f;
            }
        }
        // (A zoom this frame scrolls against the last frame's width: clamped again next frame.)
        pianoWindowScrollX = ofClamp(pianoWindowScrollX, 0.0f, std::max(maxScroll, maxScroll * 64.0f));
        const float scrollX = std::min(pianoWindowScrollX, maxScroll);
        const ImVec2 timelineMin(zoneLeft - scrollX - view.beatToPixels(clip->startBeat), canvasMin.y);
        const float clipX1 = zoneLeft - scrollX, clipX2 = clipX1 + contentPixels;
        const float left = std::max(zoneLeft, clipX1), right = std::min(canvasMax.x, clipX2);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(canvasMin, canvasMax, mutedTrackColor(track->color, 0.13f, 0.26f));
        if(right > left) {
            dl->PushClipRect(canvasMin, ImVec2(canvasMax.x, canvasMax.y + 8.0f), true);
            ofxOceanodeTimelineLaneCanvas canvas{canvasMin, canvasMax, timelineMin, zoneLeft, left, right, canvasHovered, beatPosition};
            canvas.secondsScale = static_cast<float>(ratio);
            canvas.floatingWindow = true;
            laneEditor.drawCanvas(context, canvas);
            if(context.requestedSeekBeat >= 0.0) seekShownTimeline(timeline, snapBeat(context.requestedSeekBeat));
            const float playheadX = timelineMin.x + view.beatToPixels(beatPosition);
            if(beatPosition >= 0.0 && playheadX >= left && playheadX <= right)
                dl->AddLine(ImVec2(playheadX, canvasMin.y), ImVec2(playheadX, canvasMax.y), kPlayhead, 2);
            dl->PopClipRect();
        }
        // Its scrollbar, under the roll.
        if(maxScroll > 0.5f) {
            const ImRect bar(ImVec2(zoneLeft, canvasMax.y + 10.0f), ImVec2(canvasMax.x, canvasMax.y + 10.0f + scrollbarHeight));
            ImS64 scroll = static_cast<ImS64>(scrollX);
            if(ImGui::ScrollbarEx(bar, ImGui::GetID("##pianoWindowScroll"), ImGuiAxis_X, &scroll,
                                  static_cast<ImS64>(rollWidth), static_cast<ImS64>(contentPixels), ImDrawFlags_RoundCornersAll))
                pianoWindowScrollX = static_cast<float>(scroll);
        } else pianoWindowScrollX = 0.0f;
        ImGui::SetCursorScreenPos(ImVec2(canvasMin.x, canvasMax.y + 10.0f));
        ImGui::Dummy(ImVec2(canvasWidth, scrollbarHeight));
    }
    ImGui::End();
    if(historyRequested) restoreHistory(timeline, historyRedo);
    if(!open) close();
}

void ofxOceanodeTimelineController::drawClipSettingsWindow(ofxOceanodeTimelineManager& timeline, double endBeat) {
    if(!clipSettingsOpen) return;
    if(!(clipSettingsRef == scopeRef())) { clipSettingsOpen = false; return; }
    // A clip of an unfolded macro timeline: edited in that timeline, in its own beats.
    const bool innerClip = clipSettingsScope.sequence != nullptr;
    if(innerClip && !timeline.isLiveSequence(*clipSettingsScope.sequence)) { clipSettingsOpen = false; clipSettingsScope = {}; return; }
    const RowScopeGuard inner(*this, innerClip ? &clipSettingsScope : nullptr);
    if(innerClip) endBeat = clipSettingsScope.map.toSequence(endBeat);
    auto* track = timeline.getTrack(scope(timeline), clipSettingsTrackId);
    if(track == nullptr) { clipSettingsOpen = false; return; }
    if(clipSettingsFocus) {
        ImGui::SetNextWindowPos(clipSettingsAnchor, ImGuiCond_Always);
        ImGui::SetNextWindowFocus();
        clipSettingsFocus = false;
    }
    ImGui::SetNextWindowSize(ImVec2(360.0f, 0.0f), ImGuiCond_Always);
    const std::string title = "Clip settings - " + track->name + "###timelineClipSettings" + ofToString(windowId);
    if(ImGui::Begin(title.c_str(), &clipSettingsOpen, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking)) {
        const ReadOnlyInputGuard readOnly(timeline.isEditLocked());
        auto* clip = timeline.getClip(scope(timeline), track->id, clipSettingsClipId);
        if(clip == nullptr && !track->clips.empty()) {
            clipSettingsClipId = track->clips.front().id;
            clip = &track->clips.front();
        }
        if(clip == nullptr) ImGui::TextDisabled("No clips on this track");
        else {
            if(track->clips.size() > 1) {
                ImGui::SetNextItemWidth(-1.0f);
                if(ImGui::BeginCombo("##settingsClip", clip->name.c_str())) {
                    for(const auto& candidate : track->clips)
                        if(ImGui::Selectable((candidate.name + "##" + candidate.id).c_str(), candidate.id == clipSettingsClipId))
                            clipSettingsClipId = candidate.id;
                    ImGui::EndCombo();
                }
                clip = timeline.getClip(scope(timeline), track->id, clipSettingsClipId);
            } else ImGui::TextUnformatted(clip->name.c_str());
            ImGui::TextDisabled("Applies to every lane in this clip");
            ImGui::Separator();
            ofxOceanodeTimelinePresentation::drawClipTiming(timeline, scope(timeline), *track, *clip,
                editorView(timeline, container->getTransportState().bpm, endBeat),
                static_cast<ofxOceanodeTimelineEndEdit>(endEditTool), false);
        }
    }
    ImGui::End();
}

void ofxOceanodeTimelineController::drawTargetInspector(ofxOceanodeTimelineManager& timeline) {
    ImGui::PushID("targetInspector");
    if(ImGui::BeginChild("##panel", ImVec2(0, 280.0f), true)) {
        std::vector<std::string> paths;
        for(const auto& track : scope(timeline).tracks)
            for(const auto& binding : track.bindings)
                if(std::find(paths.begin(), paths.end(), binding.parameterPath) == paths.end())
                    paths.push_back(binding.parameterPath);
        if(std::find(paths.begin(), paths.end(), inspectedTargetPath) == paths.end())
            inspectedTargetPath = paths.empty() ? std::string() : paths.front();
        // Opened from a target's menu; closed here.
        if(ImGui::SmallButton("Close##targetInspectorClose")) targetInspectorOpen = false;
        ImGui::SameLine();
        ImGui::SetNextItemWidth(std::max(80.0f, ImGui::GetContentRegionAvail().x - 70.0f));
        if(ImGui::BeginCombo("Target", inspectedTargetPath.empty() ? "No targets published" : inspectedTargetPath.c_str())) {
            for(const auto& path : paths)
                if(ImGui::Selectable(path.c_str(), path == inspectedTargetPath)) inspectedTargetPath = path;
            ImGui::EndCombo();
        }
        if(!inspectedTargetPath.empty()) {
            const auto transport = container->getTransportState();
            const auto explanation = timeline.inspectTarget(scope(timeline), inspectedTargetPath, transport.beatPosition, transport.isPlaying);
            ImGui::Text("At beat %.3f", transport.beatPosition);
            ImGui::SameLine();
            if(ImGui::SmallButton("Show in Canvas"))
                if(auto* parameter = timeline.resolverFor(scope(timeline)).find(inspectedTargetPath)) container->showParameterInCanvas(*parameter);
            ImGui::TextWrapped("Lanes combine inside a clip; latest-starting contributing clip wins per target on a track (later clip order breaks ties). Track outputs then combine in track order.");
            bool hasBase = false;
            for(const auto& binding : explanation.bindings) {
                const auto* track = timeline.getTrack(scope(timeline), binding.trackId);
                if(track == nullptr) continue;
                ImGui::Separator();
                ImGui::TextWrapped("Track: %s | %s | %s", track->name.c_str(),
                    binding.bypass ? "Bypassed" : binding.liveOverride ? "Live override"
                    : binding.active ? "Contributing" : "No active contribution",
                    binding.active ? binding.value.c_str() : "");
                if(binding.active) {
                    ImGui::TextDisabled("%s: %s", hasBase ? "Combine with earlier tracks" : "First contribution",
                        hasBase ? ofxOceanodeTimelineManager::modeToString(binding.mode).c_str() : "Base value");
                    hasBase = true;
                }
                for(const auto& contribution : explanation.contributions) {
                    if(contribution.trackId != binding.trackId || contribution.bindingId != binding.bindingId) continue;
                    const auto* clip = timeline.getClip(scope(timeline), binding.trackId, contribution.clipId);
                    if(clip == nullptr) continue;
                    std::string sources;
                    for(const auto& laneId : contribution.laneIds) {
                        const auto* lane = timeline.getLane(scope(timeline), binding.trackId, contribution.clipId, laneId);
                        if(lane != nullptr) sources += (sources.empty() ? "" : " + ") + lane->name;
                    }
                    if(sources.empty()) sources = "LFO result";
                    ImGui::Bullet(); ImGui::SameLine();
                    ImGui::TextWrapped("%s / %s = %s [%s]", clip->name.c_str(), sources.c_str(), contribution.value.c_str(),
                        contribution.winningClip ? "winning clip" : binding.liveOverride ? "overridden live" : "overridden by another clip");
                }
                if(std::count_if(explanation.contributions.begin(), explanation.contributions.end(), [&](const auto& c) {
                    return c.bindingId == binding.bindingId && c.trackId == binding.trackId && c.winningClip;
                }) > 1) ImGui::TextDisabled("Lanes inside the winning clip: %s", ofxOceanodeTimelineManager::modeToString(binding.mode).c_str());
            }
            ImGui::Separator();
            if(explanation.missingTarget) ImGui::TextWrapped("Missing target: content and routing are retained. Reconnect the parameter to resume output.");
            else if(!explanation.writesValue) ImGui::TextWrapped("No timeline write at this beat. Ordinary values hold; gate-like outputs may contribute zero outside clips.");
            else {
                ImGui::TextWrapped("Final timeline output: %s", explanation.value.c_str());
                if(explanation.clamped) ImGui::TextWrapped("Before parameter range clamp: %s", explanation.unclampedValue.c_str());
                ImGui::TextDisabled("Parameter range clamp: %s", explanation.clampEnabled ? "On" : "Off");
            }
        } else ImGui::TextWrapped("Publish a node parameter to a timeline track to inspect its automation.");
    }
    ImGui::EndChild();
    ImGui::PopID();
}

// The playback rate of a Wave clip as a transposition, in semitones (tape
// speed: the pitch and the speed move together), fractions included. Alt
// drags it finer; a double-click sets it back to none.
void ofxOceanodeTimelineController::drawWaveClipTranspose(ofxOceanodeTimelineClip& clip, float width) {
    const float lowest = 12.0f * std::log2(kWavePlaybackRateMin), highest = 12.0f * std::log2(kWavePlaybackRateMax);
    const bool fine = ImGui::GetIO().KeyAlt;
    float semitones = 12.0f * std::log2(ofClamp(clip.wavePlaybackRate, kWavePlaybackRateMin, kWavePlaybackRateMax));
    // (A rate set by whole semitones comes back a hair off them.)
    if(std::abs(semitones - std::round(semitones)) < 0.001f) semitones = std::round(semitones);
    ImGui::SetNextItemWidth(width);
    if(ImGui::DragFloat("##waveTranspose", &semitones, fine ? 0.005f : 0.05f, lowest, highest,
                        "%+.2f st", ImGuiSliderFlags_AlwaysClamp))
        clip.wavePlaybackRate = ofClamp(std::pow(2.0f, semitones / 12.0f), kWavePlaybackRateMin, kWavePlaybackRateMax);
    if(ImGui::IsItemHovered()) {
        if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) clip.wavePlaybackRate = 1.0f;
        ImGui::SetTooltip("The playback rate in semitones: the pitch and the speed move together.\nAlt: finer. Ctrl-click: type a value. Double-click: none.");
    }
}

void ofxOceanodeTimelineController::drawWaveClipProperties(ofxOceanodeTimelineManager& timeline,
                                                            const ofxOceanodeTimelineTrack& track,
                                                            ofxOceanodeTimelineClip& clip) {
    if(!track.isWaveTrack) return;

    ImGui::SeparatorText("Audio clip properties");
    ImGui::Text("Name: %s", clip.name.c_str());
    if(ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Double-click to rename this clip");
        if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) requestClipRename(track.id, clip);
    }
    ImGui::Text("Channels: %d   Duration: %.3fs", clip.waveNumChannels,
                clip.waveFileDurationMs / 1000.0);
    const std::string sampleName = clip.waveFilePath.empty()
        ? "No file loaded" : ofFilePath::getFileName(clip.waveFilePath);
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - 4.0f);
    ImGui::TextWrapped("Sample: %s", sampleName.c_str());
    ImGui::PopTextWrapPos();
    if(!clip.waveFilePath.empty() && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", clip.waveFilePath.c_str());
    if(ImGui::Button("Replace sample", ImVec2(-1.0f, 0.0f))) {
        waveFileRequest = WaveFileRequest::ReplaceClip;
        waveFileRequestTrackId = track.id;
        waveFileRequestClipId = clip.id;
    }
    if(ImGui::Button("Reload waveform", ImVec2(-1.0f, 0.0f))) timeline.reloadWaveform(scope(timeline), track.id, clip.id);

    ImGui::TextUnformatted("Playback rate");
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::DragFloat("##wavePlaybackRate", &clip.wavePlaybackRate, 0.01f, kWavePlaybackRateMin, kWavePlaybackRateMax, "%.2fx");
    ImGui::TextUnformatted("Transpose");
    drawWaveClipTranspose(clip, -1.0f);
    ImGui::Checkbox("Reverse", &clip.waveReverse);
    ImGui::Checkbox("Timestretch (keep pitch)", &clip.waveTimestretch);
    if(ImGui::IsItemHovered())
        ImGui::SetTooltip("Stretching the clip changes its speed. Off: like tape, the pitch follows.\nOn: stretched in time (granular), the pitch stays.");
    ImGui::TextUnformatted("Clip gain");
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::DragFloat("##waveGain", &clip.waveGain, 0.01f, 0.0f, 4.0f, "%.2f");
    if(clip.waveNormalizeGain != 1.0f) {
        ImGui::Text("Normalized: %s", waveGainText(clip.waveNormalizeGain).c_str());
        ImGui::SameLine();
        if(ImGui::SmallButton("Remove##waveNormalize")) clip.waveNormalizeGain = 1.0f;
    }
    // Fades, also dragged by the handles in the clip's top corners.
    float fadeIn = static_cast<float>(clip.waveFadeInBeats), fadeOut = static_cast<float>(clip.waveFadeOutBeats);
    const float fadeMax = static_cast<float>(clip.durationBeats);
    ImGui::TextUnformatted("Fade in / out (beats)");
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f - 2.0f);
    const bool fadeInEdited = ImGui::DragFloat("##waveFadeIn", &fadeIn, 0.01f, 0.0f, fadeMax, "%.2f");
    ImGui::SameLine(0.0f, 4.0f);
    ImGui::SetNextItemWidth(-1.0f);
    const bool fadeOutEdited = ImGui::DragFloat("##waveFadeOut", &fadeOut, 0.01f, 0.0f, fadeMax, "%.2f");
    // The one not edited keeps its exact length.
    if(fadeInEdited || fadeOutEdited)
        timeline.setWaveClipFades(scope(timeline), track.id, clip.id, fadeInEdited ? fadeIn : clip.waveFadeInBeats,
                                  fadeOutEdited ? fadeOut : clip.waveFadeOutBeats);
    ImGui::TextWrapped("Clip gain affects this sample. Track volume affects all clips.");
    ImGui::Separator();
}

namespace {
std::string waveFilterCutoffText(float normalized) {
    const float hz = ofxOceanodeTimelineWaveFilter::cutoffHz(normalized);
    char text[32];
    if(hz >= 1000.0f) std::snprintf(text, sizeof(text), "%.2f kHz", hz / 1000.0f);
    else std::snprintf(text, sizeof(text), "%.0f Hz", hz);
    return text;
}
}

// The Filter tab of a Wave track's editor: the track's filter, and which of
// its curves the panel beside it shows.
void ofxOceanodeTimelineController::drawWaveFilterProperties(ofxOceanodeTimelineTrack& track, double endBeat) {
    ImGui::SeparatorText("Track filter");
    ImGui::SetNextItemWidth(-1.0f);
    if(ImGui::BeginCombo("##waveFilterType", ofxOceanodeTimelineWaveFilter::typeName(track.waveFilterType))) {
        for(int type = 0; type <= 3; ++type)
            if(ImGui::Selectable(ofxOceanodeTimelineWaveFilter::typeName(type), track.waveFilterType == type))
                track.waveFilterType = type;
        ImGui::EndCombo();
    }
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Filters every clip of this track. Off: the clips play as they are.");
    // A curve starts flat at the fixed value, over the timeline shown.
    auto seed = [&](std::vector<ofxOceanodeTimelineCurvePoint>& points, std::vector<ofxOceanodeTimelineCurveTension>& tensions, float value) {
        if(!points.empty()) return;
        points = {{0.0, value}, {std::max(1.0, endBeat), value}};
        tensions.assign(1, ofxOceanodeTimelineCurveTension{});
    };
    auto row = [&](const char* label, const char* id, float& value, bool& automation, int curve, const std::string& text,
                   std::vector<ofxOceanodeTimelineCurvePoint>& points, std::vector<ofxOceanodeTimelineCurveTension>& tensions) {
        ImGui::PushID(id);
        ImGui::TextUnformatted(label);
        ImGui::BeginDisabled(automation);
        ImGui::SetNextItemWidth(-1.0f);
        // (The text has no format specifier: it is shown as it is.)
        ImGui::SliderFloat("##value", &value, 0.0f, 1.0f, text.c_str());
        ImGui::EndDisabled();
        if(automation && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Its curve sets it while Curve is on.");
        if(ImGui::Checkbox("Curve", &automation) && automation) { seed(points, tensions, value); waveEditorCurve = curve; }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Follow a curve over the timeline instead of the fixed value.\nOff, the curve is kept as you left it.");
        ImGui::SameLine();
        const bool shown = waveEditorCurve == curve;
        if(ImGui::RadioButton("Edit", shown)) { seed(points, tensions, value); waveEditorCurve = shown ? 0 : curve; }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Show this curve in the panel beside (again: back to the track volume).");
        ImGui::PopID();
    };
    row("Cutoff", "cutoff", track.waveFilterCutoff, track.waveFilterCutoffAutomation, 1, waveFilterCutoffText(track.waveFilterCutoff),
        track.waveFilterCutoffPoints, track.waveFilterCutoffTensions);
    char resonanceText[16];
    std::snprintf(resonanceText, sizeof(resonanceText), "%d", static_cast<int>(std::lround(track.waveFilterResonance * 100.0f)));
    row("Resonance", "resonance", track.waveFilterResonance, track.waveFilterResonanceAutomation, 2, resonanceText,
        track.waveFilterResonancePoints, track.waveFilterResonanceTensions);
    if(ImGui::RadioButton("Edit volume", waveEditorCurve == 0)) waveEditorCurve = 0;
    ImGui::Separator();
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - 4.0f);
    ImGui::TextDisabled("Played by the Timeline Wave Track node. Its SynthDefs must be the ones with the filter: "
                        "compile the Wave Track SynthDefs again if nothing changes.");
    ImGui::PopTextWrapPos();
}

// A filter curve of a Wave track (its cutoff or its resonance), in timeline
// beats under the clips like the volume's: double-click adds a point, drag
// moves one, right-click removes it.
void ofxOceanodeTimelineController::drawWaveFilterCurve(
    ofxOceanodeTimelineManager& timeline, ofxOceanodeTimelineTrack& track,
    const ofxOceanodeTimelineEditorView& view, float width, float height,
    double beatPosition, float timelineOriginX, bool cutoff) {
    auto& points = cutoff ? track.waveFilterCutoffPoints : track.waveFilterResonancePoints;
    auto& tensions = cutoff ? track.waveFilterCutoffTensions : track.waveFilterResonanceTensions;
    bool& automation = cutoff ? track.waveFilterCutoffAutomation : track.waveFilterResonanceAutomation;
    const float fixedValue = cutoff ? track.waveFilterCutoff : track.waveFilterResonance;
    const double endBeat = view.endBeat;
    ImGui::Checkbox("Automate", &automation);
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Off plays the fixed value of the Filter tab; the curve stays as you left it");
    if(track.waveFilterType == 0) {
        ImGui::SameLine();
        ImGui::TextDisabled("(the filter is Off: choose a type in the Filter tab)");
    }
    if(points.empty()) {
        points = {{0.0, fixedValue}, {std::max(1.0, endBeat), fixedValue}};
        tensions.assign(1, ofxOceanodeTimelineCurveTension{});
    }
    std::stable_sort(points.begin(), points.end(), [](const auto& a, const auto& b) { return a.beat < b.beat; });
    tensions.resize(points.size() > 1 ? points.size() - 1 : 0);

    const float graphHeight = std::max(80.0f, height - 58.0f);
    ImGui::InvisibleButton("##waveTrackFilterCanvas", ImVec2(std::max(40.0f, width - 8.0f), graphHeight));
    const ImVec2 graphMin = ImGui::GetItemRectMin(), graphMax = ImGui::GetItemRectMax();
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 ink = cutoff ? IM_COL32(110, 215, 255, 235) : IM_COL32(255, 150, 200, 235);
    dl->AddRectFilled(graphMin, graphMax, IM_COL32(22, 24, 30, 220), 3.0f);
    dl->AddRect(graphMin, graphMax, IM_COL32(track.color.r, track.color.g, track.color.b, 180), 3.0f);
    const float usable = std::max(1.0f, graphMax.y - graphMin.y - 10.0f);
    auto xForBeat = [&](double beat) { return timelineOriginX + view.beatToPixels(beat); };
    auto beatForX = [&](float x) { return view.pixelsToBeat(x - timelineOriginX); };
    auto yForValue = [&](float value) { return graphMax.y - 5.0f - ofClamp(value, 0.0f, 1.0f) * usable; };
    auto valueForY = [&](float y) { return ofClamp((graphMax.y - 5.0f - y) / usable, 0.0f, 1.0f); };
    auto valueText = [&](float value) {
        if(cutoff) return waveFilterCutoffText(value);
        return std::to_string(static_cast<int>(std::lround(value * 100.0f))) + "%";
    };
    dl->PushClipRect(graphMin, graphMax, true);
    const double grid = view.displayGridBeats();
    const int firstLine = std::max(0, static_cast<int>(std::floor(beatForX(graphMin.x) / grid)));
    const int lastLine = static_cast<int>(std::ceil(std::min(endBeat, beatForX(graphMax.x)) / grid));
    for(int i = firstLine; i <= lastLine; ++i) {
        const double beat = i * grid;
        const bool bar = std::fmod(beat, timeline.beatsPerBarOf(scope(timeline))) < 0.001;
        const bool quarter = std::fmod(beat, 1.0) < 0.001;
        const float x = xForBeat(beat);
        if(!bar && !quarter && xForBeat(beat + grid) - x < 4.0f) continue;
        dl->AddLine(ImVec2(x, graphMin.y), ImVec2(x, graphMax.y),
                    bar ? IM_COL32(150, 155, 190, 125) : quarter ? IM_COL32(105, 110, 135, 100) : IM_COL32(75, 80, 100, 75),
                    bar ? 1.5f : 1.0f);
    }
    // Cutoff: a line per decade (20 Hz, 200 Hz, 2 kHz, 20 kHz); resonance: quarters.
    const int levels = cutoff ? 3 : 4;
    for(int level = 0; level <= levels; ++level) {
        const float value = static_cast<float>(level) / levels;
        const float y = yForValue(value);
        dl->AddLine(ImVec2(graphMin.x, y), ImVec2(graphMax.x, y), IM_COL32(90, 95, 110, 90));
        if(level < levels)
            dl->AddText(ImVec2(graphMin.x + 5.0f, y - 14.0f), IM_COL32(150, 155, 170, 190), valueText(value).c_str());
    }
    const float playheadX = xForBeat(beatPosition);
    if(playheadX >= graphMin.x && playheadX <= graphMax.x)
        dl->AddLine(ImVec2(playheadX, graphMin.y), ImVec2(playheadX, graphMax.y), kPlayhead, 1.5f);
    // Flat before the first point and after the last, straight between points.
    const ImU32 line = automation ? ink : ((ink & ~IM_COL32_A_MASK) | (static_cast<ImU32>(110) << IM_COL32_A_SHIFT));
    ImVec2 previous(graphMin.x, yForValue(points.front().value));
    for(const auto& point : points) {
        const ImVec2 next(xForBeat(point.beat), yForValue(point.value));
        dl->AddLine(previous, next, line, 2.0f);
        previous = next;
    }
    dl->AddLine(previous, ImVec2(graphMax.x, previous.y), line, 2.0f);
    for(const auto& point : points) dl->AddCircleFilled(ImVec2(xForBeat(point.beat), yForValue(point.value)), 4.0f, line);
    dl->PopClipRect();

    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool dragging = waveFilterDragTrackId == track.id && waveFilterDragPoint >= 0 &&
                          waveFilterDragPoint < static_cast<int>(points.size());
    if(hovered && !dragging) {
        int nearest = -1;
        float nearestDistance = 9.0f;
        for(size_t i = 0; i < points.size(); ++i) {
            const float distance = std::hypot(mouse.x - xForBeat(points[i].beat), mouse.y - yForValue(points[i].value));
            if(distance < nearestDistance) { nearest = static_cast<int>(i); nearestDistance = distance; }
        }
        if(nearest >= 0) ImGui::SetTooltip("%s\nDrag to move, right-click to remove.", valueText(points[nearest].value).c_str());
        else ImGui::SetTooltip("%s\nDouble-click to add a point.", valueText(valueForY(mouse.y)).c_str());
        if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && nearest < 0) {
            const ofxOceanodeTimelineCurvePoint point{view.snapBeat(ofClamp(beatForX(mouse.x), 0.0, endBeat)), valueForY(mouse.y)};
            points.insert(std::upper_bound(points.begin(), points.end(), point.beat,
                              [](double beat, const auto& existing) { return beat < existing.beat; }), point);
            tensions.assign(points.size() - 1, ofxOceanodeTimelineCurveTension{});
            automation = true;
        } else if(ImGui::IsMouseClicked(ImGuiMouseButton_Right) && nearest >= 0 && points.size() > 1) {
            points.erase(points.begin() + nearest);
            tensions.assign(points.size() - 1, ofxOceanodeTimelineCurveTension{});
        } else if(ImGui::IsMouseClicked(ImGuiMouseButton_Left) && nearest >= 0) {
            waveFilterDragPoint = nearest;
            waveFilterDragTrackId = track.id;
        }
    }
    if(dragging) {
        if(ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            // Between its neighbours: points never cross.
            const double minimum = waveFilterDragPoint > 0 ? points[waveFilterDragPoint - 1].beat : 0.0;
            const double maximum = waveFilterDragPoint + 1 < static_cast<int>(points.size())
                ? points[waveFilterDragPoint + 1].beat : std::max(minimum, endBeat);
            points[waveFilterDragPoint].beat = ofClamp(view.snapBeat(beatForX(mouse.x)), minimum, std::max(minimum, maximum));
            points[waveFilterDragPoint].value = valueForY(mouse.y);
            ImGui::SetTooltip("%s", valueText(points[waveFilterDragPoint].value).c_str());
        } else waveFilterDragPoint = -1;
    }
}

void ofxOceanodeTimelineController::drawWaveTrackEditor(
    ofxOceanodeTimelineManager& timeline, const ofxOceanodeTimelineTrack& track,
    float contentWidth, double endBeat, double beatPosition) {
    const float timelineScrollX = timeline.getViewState().scrollX;
    auto* editTrack = timeline.getTrack(scope(timeline), track.id);
    const auto remembered = editorState.lastClipForTrack.find(track.id);
    const std::string clipId = editorState.editorTrackId == track.id ? editorState.editorClipId
        : remembered == editorState.lastClipForTrack.end() ? std::string() : remembered->second;
    auto* clip = timeline.getClip(scope(timeline), track.id, clipId);
    if(clip == nullptr && !track.clips.empty()) clip = timeline.getClip(scope(timeline), track.id, track.clips.front().id);
    if(editTrack == nullptr || clip == nullptr) {
        closeTrackEditor(track.id);
        return;
    }

    if(ImGui::SmallButton(("Close editor##wave" + track.id).c_str())) closeTrackEditor(track.id);
    const float editorHeight = 300.0f;
    ImGui::Dummy(ImVec2(contentWidth, editorHeight));
    const ImVec2 editorMin = ImGui::GetItemRectMin();
    const float gap = 8.0f;
    const float propertiesWidth = std::min(kLabelWidth - 10.0f, contentWidth * 0.38f);
    const float automationWidth = std::max(40.0f, contentWidth - propertiesWidth - gap);

    ImGui::SetCursorScreenPos(editorMin);
    // Let the properties column scroll vertically if a narrow panel needs it;
    // the sample label and controls must never paint outside the column.
    ImGui::BeginChild(("##waveClipPropertiesPanel" + track.id).c_str(), ImVec2(propertiesWidth, editorHeight), true);
    if(ImGui::BeginTabBar(("##waveEditorTabs" + track.id).c_str())) {
        if(ImGui::BeginTabItem("Clip")) {
            drawWaveClipProperties(timeline, track, *clip);
            ImGui::EndTabItem();
        }
        const bool filterTab = ImGui::BeginTabItem("Filter");
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("A filter over every clip of this track, with cutoff and resonance curves.");
        if(filterTab) {
            drawWaveFilterProperties(*editTrack, endBeat);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::EndChild();

    ImGui::SetCursorScreenPos(ImVec2(editorMin.x + propertiesWidth + gap, editorMin.y));
    ImGui::BeginChild(("##waveTrackVolumePanel" + track.id).c_str(), ImVec2(automationWidth, editorHeight), true,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if(waveEditorCurve == 0) {
        ImGui::TextWrapped("Track: %s / Volume automation - applies to every audio clip", track.name.c_str());
        waveVolumeEditor.draw(timeline, scope(timeline), *editTrack,
                              editorView(timeline, container->getTransportState().bpm, endBeat),
                              automationWidth, std::max(40.0f, ImGui::GetContentRegionAvail().y), beatPosition,
                              editorMin.x + kLabelWidth - timelineScrollX);
    } else {
        ImGui::TextWrapped("Track: %s / Filter %s curve - applies to every audio clip", track.name.c_str(),
                           waveEditorCurve == 1 ? "cutoff" : "resonance");
        drawWaveFilterCurve(timeline, *editTrack, editorView(timeline, container->getTransportState().bpm, endBeat),
                            automationWidth, std::max(40.0f, ImGui::GetContentRegionAvail().y), beatPosition,
                            editorMin.x + kLabelWidth - timelineScrollX, waveEditorCurve == 1);
    }
    ImGui::EndChild();
    finishAbsoluteLayout(ImVec2(editorMin.x, editorMin.y + editorHeight));
}

void ofxOceanodeTimelineController::drawLaneEditor(ofxOceanodeTimelineManager& timeline,
                                                   const ofxOceanodeTimelineTrack& track,
                                                   float contentWidth, double endBeat,
                                                   double beatPosition) {
    if(editorState.editorTrackId == track.id && &editorSequence(timeline) == &scope(timeline) &&
       timeline.getClip(scope(timeline), track.id, editorState.editorClipId) == nullptr) {
        closeTrackEditor(track.id);
        return;
    }
    // Keep every clip's lanes visible. Selection changes the editing focus,
    // rather than replacing the other clips' rows.
    std::vector<ofxOceanodeTimelineClip*> clips;
    for(const auto& clip : track.clips)
        if(auto* editable = timeline.getClip(scope(timeline), track.id, clip.id)) clips.push_back(editable);
    std::stable_sort(clips.begin(), clips.end(), [](const auto* a, const auto* b) { return a->startBeat < b->startBeat; });
    for(auto* clip : clips) {
        if(clip->lanes.empty() && !track.isWaveTrack) continue;
        const auto focusedLaneBefore = editorState.editorLaneId;
        drawClipLaneEditor(timeline, track, *clip, contentWidth, endBeat, beatPosition);
        // Self-contained editors can change their focused lane internally.
        if(((editorState.editorTrackId == track.id && &editorSequence(timeline) == &scope(timeline)) ||
            focusedLaneBefore != editorState.editorLaneId) &&
           std::any_of(clip->lanes.begin(), clip->lanes.end(), [&](const auto& lane) {
            return lane.id == editorState.editorLaneId;
        })) {
            editorState.editorTrackId = track.id;
            editorState.editorClipId = clip->id;
            editorState.clipEditorOpen = true;
            if(rowScope == nullptr) {
                editorRowScope = {};
                editorState.lastClipForTrack[track.id] = clip->id;
            } else {
                editorRowScope = *rowScope;
                editorRowTrackId = track.id;
                editorRowClipId = clip->id;
            }
        }
    }
}

void ofxOceanodeTimelineController::drawClipLaneEditor(ofxOceanodeTimelineManager& timeline,
                                                       const ofxOceanodeTimelineTrack& track,
                                                       ofxOceanodeTimelineClip& shownClip,
                                                       float contentWidth, double endBeat,
                                                       double beatPosition) {
    const float timelineScrollX = timeline.getViewState().scrollX;
    auto* clip = &shownClip;
    const ScheduledContentEditGuard scheduledEdits(timeline, scope(timeline), track.id, clip->id);
    const bool focusedTrack = editorState.editorTrackId == track.id && &editorSequence(timeline) == &scope(timeline);
    if(focusedTrack && clip->id == editorState.editorClipId && !clip->lanes.empty() &&
       timeline.getLane(scope(timeline), track.id, clip->id, editorState.editorLaneId) == nullptr) {
        editorState.editorLaneId = clip->lanes.front().id;
    }
    const float fallbackBpm = container->getTransportState().bpm;
    auto beatOffset = [&](double beat) { return beatToPixels(timeline, beat, fallbackBpm); };
    auto beatAtOffset = [&](float pixels) { return pixelsToBeat(timeline, pixels, fallbackBpm, endBeat); };

    // A clip can hold more than one lane (e.g. a curve and a step pattern
    // combined together). The track header above opens / closes the editor
    // and adds lanes; each lane below is its own independently collapsible
    // block, stacked vertically and indented to read as nested under the
    // clip. Only the focused lane (editorState.editorLaneId) reacts to canvas
    // clicks/drags -- the drag/selection state further down (piano note
    // drag, curve point drag, step painting) is shared single-lane state,
    // so letting two expanded lanes both respond to the mouse in the same
    // frame would let them stomp on each other's notes/points. Click a
    // lane's header (or its canvas) to focus it before editing it.
    const float clipIndent = kClipEditorIndent + clipEditorExtraIndent;   // (tabbed in further under an unfolded row)
    // A lane's background: under a macro track, the same as its track's row
    // (the row's colour carries on down its lanes).
    const ImU32 laneBackground = rowScope != nullptr ? mutedTrackColor(track.color, 0.09f)
                                                     : mutedTrackColor(track.color, 0.13f, 0.26f);
    if(focusedTrack && clip->id == editorState.editorClipId) {
        if(requestAddLanePopup) {
            requestAddLanePopup = false;
            pendingAddLaneTarget.clear();
            pendingAddLaneChoice = 1;
            // The New Clip tab starts like the track menu's New clip, at the playhead.
            pendingClipName[0] = '\0';
            pendingClipBindingId = track.bindings.empty() ? std::string() : track.bindings.front().id;
            pendingClipLaneType = track.bindings.empty() ? 1 : optionIndexForBinding(track.bindings.front());
            pendingStartBeat = snapBeat(std::max(0.0, beatPosition));
            pendingDurationBeats = timeline.beatsPerBarOf(scope(timeline));
            ImGui::OpenPopup("##addLaneTypePopup");
        }
        // Beside the + that opened it, centred on it (also as switching tabs
        // resizes it). Its width is fixed and only its height fits: wrapped
        // text in a popup sized to its content would make it open narrow and
        // tall, then settle over a few frames.
        if(ImGui::IsPopupOpen("##addLaneTypePopup")) {
            ImGui::SetNextWindowPos(addLanePopupAnchor, ImGuiCond_Always, ImVec2(0.0f, 0.5f));
            ImGui::SetNextWindowSize(ImVec2(340.0f, 0.0f), ImGuiCond_Always);
        }
        if(ImGui::BeginPopup("##addLaneTypePopup")) {
            if(track.isWaveTrack) {
                if(ImGui::MenuItem("Edit track volume automation")) {
                    timeline.createWaveVolumeLane(scope(timeline), track.id, clip->id);
                    editorState.editorLaneId.clear();
                }
            } else if(ImGui::BeginTabBar("##addLaneOrClip")) {
                // New Lane (in the clip being edited) is picked each time it opens.
                if(ImGui::BeginTabItem("New Lane", nullptr, ImGui::IsWindowAppearing() ? ImGuiTabItemFlags_SetSelected : 0)) {
                    ImGui::TextUnformatted("New lane in this clip");
                    ImGui::Combo("Content", &pendingAddLaneChoice, kLaneTypeOptions, kLaneTypeOptionCount);
                    ImGui::TextWrapped("%s", contentDescription(pendingAddLaneChoice));
                    const auto* selected = timeline.getBinding(scope(timeline), track.id, pendingAddLaneTarget);
                    if(ImGui::BeginCombo(pendingAddLaneChoice == 2 ? "Pitch target" : "Target",
                                        selected == nullptr ? "No target (assign later)" : selected->parameterPath.c_str())) {
                        if(ImGui::Selectable("No target (assign later)", selected == nullptr)) pendingAddLaneTarget.clear();
                        for(const auto& binding : track.bindings)
                            if(ImGui::Selectable(binding.parameterPath.c_str(), binding.id == pendingAddLaneTarget)) pendingAddLaneTarget = binding.id;
                        ImGui::EndCombo();
                    }
                    if(pendingAddLaneChoice == 2) ImGui::TextWrapped("Assign pitch, gate and velocity in the lane's Targets tab after creating it.");
                    ImGui::TextWrapped("All lanes share this clip's timing, stretch and repeats.");
                    if(ImGui::Button("Add lane")) {
                        requestAddLane = true;
                        pendingAddLaneType = pendingAddLaneChoice;
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::EndTabItem();
                }
                if(ImGui::BeginTabItem("New Clip")) {
                    ImGui::TextUnformatted("New clip on this track");
                    ImGui::InputText("Name", pendingClipName, sizeof(pendingClipName));
                    ImGui::Combo("Start with", &pendingClipLaneType, kLaneTypeOptions, kLaneTypeOptionCount);
                    const bool lfoChoice = pendingClipLaneType == kLfoOptionIndex;
                    ImGui::TextWrapped("%s", contentDescription(pendingClipLaneType));
                    const auto* target = timeline.getBinding(scope(timeline), track.id, pendingClipBindingId);
                    if(ImGui::BeginCombo("Target", target == nullptr ? "No target" : compactParameterName(target->parameterPath).c_str())) {
                        for(const auto& binding : track.bindings) {
                            if(ImGui::Selectable(compactParameterName(binding.parameterPath).c_str(), binding.id == pendingClipBindingId)) {
                                pendingClipBindingId = binding.id;
                                // Its usual type, never over an explicit LFO choice.
                                if(!lfoChoice) pendingClipLaneType = optionIndexForBinding(binding);
                            }
                            if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s", binding.parameterPath.c_str());
                        }
                        ImGui::EndCombo();
                    }
                    ImGui::InputDouble("Start beat", &pendingStartBeat, editIncrement(), 1.0, "%.4f");
                    ImGui::InputDouble("Duration", &pendingDurationBeats, editIncrement(), 1.0, "%.4f");
                    const bool drumGridClip = !lfoChoice && pendingClipLaneType == kDrumGridOptionIndex;
                    const bool pianoRollClip = !lfoChoice && (drumGridClip ||
                        laneTypeFromOptionIndex(pendingClipLaneType) == ofxOceanodeTimelineLaneType::PianoRoll);
                    if(pianoRollClip) ImGui::TextDisabled(drumGridClip ? "Next: choose the instrument (its gate and pitch)"
                                                                       : "Next: choose the pitch, gate and velocity parameters");
                    if(ImGui::Button(pianoRollClip ? "Next..." : "Create Clip")) {
                        requestTrackNewClip = true;
                        trackNewClipTrackId = track.id;
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::EndTabItem();
                }
                ImGui::EndTabBar();
            }
            ImGui::EndPopup();
        }
    }

    if(track.isWaveTrack && clip != nullptr)
        drawWaveClipProperties(timeline, track, *clip);

    if(clip->lanes.empty()) return;

    // (A macro's timeline: the list's branches, one per canvas it reaches.)
    const auto& targets = patchTargets();
    const auto* targetBase = timeline.resolverFor(scope(timeline)).base;
    const std::string targetCanvas = targetBase == nullptr ? std::string() : targetBase->getCanvasID();
    for(size_t laneIndex = 0; laneIndex < clip->lanes.size(); ++laneIndex) {
    auto* lane = &clip->lanes[laneIndex];
    auto focusLane = [&]() {
        editorState.editorTrackId = track.id;
        editorState.editorClipId = clip->id;
        editorState.editorLaneId = lane->id;
        editorState.clipEditorOpen = true;
        if(rowScope == nullptr) {
            editorRowScope = {};
            editorState.openTrackIds.insert(track.id);
            editorState.lastClipForTrack[track.id] = clip->id;
        } else {
            editorRowScope = *rowScope;
            editorRowTrackId = track.id;
            editorRowClipId = clip->id;
        }
    };
    // A lane open in the floating window stays editable here too: a piano
    // roll or Drum Grid keeps its drags apart per place. Other kinds are
    // edited in the window only.
    const bool inPianoWindow = pianoRollWindowShows(lane->id);
    const bool editableBoth = lane->type == ofxOceanodeTimelineLaneType::PianoRoll ||
                              lane->type == ofxOceanodeTimelineLaneType::DrumGrid;
    const bool isFocused = focusedTrack && lane->id == editorState.editorLaneId && (!inPianoWindow || editableBoth);
    const auto view = editorView(timeline, fallbackBpm, endBeat);
    ofxOceanodeTimelineLaneEditorContext context{timeline, *container, scope(timeline), track, *clip, *lane,
                                               view, editorState.editorLaneId, isFocused, {}, targets.paths, targets.groups};
    auto& laneEditor = laneEditors.forType(lane->type);
    // (Here, not with the canvas: folded, or scrolled out of sight, the lane keeps its tool windows.)
    if(!inPianoWindow) laneEditor.drawToolWindows(context);
    auto drawLaneMenu = [&](bool propertiesPanel) {
        const std::string menuId = "##laneMenu" + lane->id;
        // The entire properties pad owns the menu, controls included, unless
        // the right-click opened a control's own menu (Range's direction,
        // "Same as A"). Collapsed lanes retain their header context menu.
        bool open = false;
        if(propertiesPanel) {
            if(ImGui::IsMouseReleased(ImGuiMouseButton_Right) &&
               ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup) &&
               !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
                ImGui::OpenPopup(menuId.c_str());
            open = ImGui::BeginPopup(menuId.c_str());
        } else open = ImGui::BeginPopupContextItem(menuId.c_str());
        if(open) {
            focusLane();
            if(ImGui::MenuItem("Duplicate lane")) {
                requestDuplicateLane = true;
                pendingDuplicateLaneId = lane->id;
            }
            const bool lastLane = clip->lanes.size() == 1;
            if(ImGui::MenuItem(lastLane ? "Delete lane and clip" : "Delete lane")) {
                requestRemoveLane = true;
                pendingRemoveLaneId = lane->id;
            }
            // The node a target belongs to, on its canvas (opening the macro
            // it is in) and centred there. One target: an item; several: a
            // submenu of them; none: disabled. Only for the lanes that pick
            // their targets by role (piano roll, drum grid): the others list
            // theirs in the Targets tab, where each has this in its own menu.
            std::vector<std::pair<std::string, ofxOceanodeAbstractParameter*>> laneTargets;
            const bool targetsByRole = ofxOceanodeTimelineLaneUsesNoteRoles(lane->type);
            if(targetsByRole) {
                ImGui::Separator();
                const auto resolver = timeline.resolverFor(scope(timeline));
                for(const auto& bindingId : lane->bindingIds)
                    if(const auto* binding = timeline.getBinding(scope(timeline), track.id, bindingId))
                        laneTargets.emplace_back(binding->parameterPath, resolver.find(binding->parameterPath));
            }
            if(targetsByRole && laneTargets.size() == 1) {
                if(ImGui::MenuItem("Show in canvas", nullptr, false, laneTargets.front().second != nullptr))
                    container->showParameterInCanvas(*laneTargets.front().second);
                if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip(laneTargets.front().second != nullptr ? "Show %s's node in its canvas"
                                                                            : "%s is not in the patch", laneTargets.front().first.c_str());
            } else if(targetsByRole && laneTargets.size() > 1) {
                if(ImGui::BeginMenu("Show in canvas")) {
                    for(size_t i = 0; i < laneTargets.size(); ++i) {
                        ImGui::PushID(static_cast<int>(i));
                        if(ImGui::MenuItem(compactParameterName(laneTargets[i].first).c_str(), nullptr, false, laneTargets[i].second != nullptr))
                            container->showParameterInCanvas(*laneTargets[i].second);
                        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", laneTargets[i].first.c_str());
                        ImGui::PopID();
                    }
                    ImGui::EndMenu();
                }
            } else if(targetsByRole) {
                ImGui::MenuItem("Show in canvas", nullptr, false, false);
                if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("This lane has no target yet");
            }
            ImGui::EndPopup();
        }
    };
    // A lane's top row: fold arrow and name from the left, then M and S
    // against its right edge, as on a track pad (and spaced as there,
    // whatever item spacing the row itself uses). right: where S ends.
    const float playbackSpacing = ImGui::GetStyle().ItemSpacing.x;
    auto laneNameWidth = [&](float right) {
        return std::max(1.0f, right - playbackPairWidth(playbackSpacing) - ImGui::GetStyle().ItemSpacing.x -
                              ImGui::GetCursorScreenPos().x);
    };
    auto drawLanePlayback = [&](float right) {
        sameLinePlaybackPair(right, playbackSpacing);
        if(playbackToggle("laneMute" + lane->id, "M", lane->muted, "Mute lane"))
            timeline.setLaneMuted(scope(timeline), track.id, clip->id, lane->id, !lane->muted);
        ImGui::SameLine(0.0f, playbackSpacing);
        if(playbackToggle("laneSolo" + lane->id, "S", lane->solo, "Solo lane within this clip (multiple solos allowed)"))
            timeline.setLaneSolo(scope(timeline), track.id, clip->id, lane->id, !lane->solo);
    };
    // An LFO lane's control sublanes, as rows under its own (hidden with it
    // when it is folded).
    auto drawLfoControls = [&]() {
        if(!ofxOceanodeTimelineIsLfoLane(lane->type)) return;
        laneEditors.lfoEditor().drawControls(context, editorState, contentWidth, beatPosition, focusLane);
    };
    const std::string laneLabel = (track.clips.size() > 1 ? clip->name + " / " : std::string()) +
                                 (lane->name.empty() ? laneDisplayName(*lane) : lane->name);
    if(editorState.collapsedLaneIds.count(lane->id) > 0) {
        ImGui::Dummy(ImVec2(contentWidth, 22.0f));
        const ImVec2 rowMin = ImGui::GetItemRectMin();
        const ImVec2 rowMax = ImGui::GetItemRectMax();
        const float rowZoneLeft = rowMin.x + kLabelWidth;
        ImDrawList* rowDl = ImGui::GetWindowDrawList();
        // (Its indentation: a strip per level it is inside, the track's last.)
        drawGutter(rowDl, rowMin, rowMax.y, clipIndent);
        // The lane's own background along the whole row, as when it is unfolded.
        rowDl->AddRectFilled(ImVec2(rowZoneLeft, rowMin.y), rowMax, laneBackground);
        rowDl->AddRectFilled(ImVec2(rowMin.x + clipIndent, rowMin.y), ImVec2(rowZoneLeft, rowMax.y), laneHeaderColor(track.color));
        ImGui::SetCursorScreenPos(ImVec2(rowMin.x + 5.0f + clipIndent, rowMin.y + 2.0f));
        if(foldButton(("##laneExpand" + lane->id).c_str(), false)) editorState.collapsedLaneIds.erase(lane->id);
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Expand lane");
        ImGui::SameLine();
        const float playbackRight = rowZoneLeft - kPadRightMargin;   // level with the track pads' S
        {
            const float nameWidth = laneNameWidth(playbackRight);
            laneNameSelectable(fitText(laneLabel, nameWidth - 8.0f) + "##laneHeaderCollapsed" + lane->id, isFocused,
                               ImVec2(nameWidth, 0));
        }
        if(ImGui::IsItemClicked()) focusLane();
        drawLaneMenu(false);   // on the name
        drawLanePlayback(playbackRight);
        // Reuse the clip miniature in the folded row, at the clip's own time.
        const float originX = rowZoneLeft - timelineScrollX;
        const float left = std::max(rowZoneLeft, originX + beatOffset(clip->startBeat));
        const float right = std::min({rowMax.x, rowDl->GetClipRectMax().x,
                                      originX + beatOffset(clip->startBeat + clip->durationBeats)});
        if(right > left) {
            const double cycle = ofxOceanodeTimelineClipTime::cycleDuration(*clip);
            const int first = clip->repeatContent ? std::max(0, static_cast<int>(std::floor(
                (beatAtOffset(left - originX) - clip->startBeat) / cycle))) : 0;
            const int last = clip->repeatContent ? std::max(first, static_cast<int>(std::floor(
                (beatAtOffset(right - originX) - clip->startBeat) / cycle))) : 0;
            rowDl->PushClipRect(ImVec2(rowZoneLeft, rowMin.y), rowMax, true);
            rowDl->AddRectFilled(ImVec2(left, rowMin.y), ImVec2(right, rowMax.y), laneBackground);
            const float lift = selectedClips.count({track.id, clip->id}) > 0 ? 0.45f : 0.0f;
            auto lit = [&](unsigned char c) { return static_cast<int>(c + (255 - c) * lift); };
            const ImU32 ink = IM_COL32(lit(track.color.r), lit(track.color.g), lit(track.color.b), 255);
            laneEditor.drawPreview({timeline, *container, scope(timeline), track, *clip, lane, view,
                                   ImVec2(originX, rowMin.y), rowMax, left, right, first, last, ink});
            const float playheadX = originX + beatOffset(beatPosition);
            if(playheadX >= rowZoneLeft && playheadX <= rowMax.x)
                rowDl->AddLine(ImVec2(playheadX, rowMin.y), ImVec2(playheadX, rowMax.y), kPlayhead, 2.0f);
            rowDl->PopClipRect();
            ImGui::SetCursorScreenPos(ImVec2(left, rowMin.y));
            const auto center = laneChanceCenter(rowMin, ImVec2(right, rowMax.y));
            const bool overChance = hoverRect(ImVec2(center.x - 8, center.y - 8), ImVec2(center.x + 8, center.y + 8));
            if(overChance) ImGui::Dummy(ImVec2(right - left, rowMax.y - rowMin.y));
            else ImGui::InvisibleButton(("##collapsedLanePreview" + lane->id).c_str(), ImVec2(right - left, rowMax.y - rowMin.y));
            if(!overChance && ImGui::IsItemClicked()) focusLane();
            if(!overChance && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                editorState.collapsedLaneIds.erase(lane->id);
        }
        if(right - left >= 44.0f)
            laneChanceControl(timeline, scope(timeline), track, *clip, *lane,
                              laneChanceCenter(rowMin, ImVec2(right, rowMax.y)));
        finishAbsoluteLayout(ImVec2(rowMin.x, rowMax.y));
        continue;
    }

    // A Chords lane (a chord bank's gates) gets the chords' header and room for them.
    ofxOceanodeTimelineInstrument chordBank;
    const bool chordLane = timeline.chordLaneInstrument(track, *lane, &chordBank);
    // A Multi Curve shown as lanes gets room for each of them.
    const bool stackedCurves = lane->type == ofxOceanodeTimelineLaneType::MultiCurve && lane->multiCurveStacked;
    const float defaultEditorHeight = stackedCurves
        ? std::max(laneEditors.defaultHeight(lane->type), 48.0f * static_cast<float>(lane->multiCurves.size()))
        : chordLane
        ? std::max(laneEditors.defaultHeight(lane->type), 16.0f + std::max(lane->multiRowCount, chordBank.voices) * (ImGui::GetTextLineHeight() + 7.0f))
        : laneEditors.defaultHeight(lane->type);
    const auto laneHeightIt = editorState.laneEditorHeights.find(lane->id);
    const float editorHeight = std::max(laneEditorMinHeight(),
        laneHeightIt != editorState.laneEditorHeights.end() ? laneHeightIt->second : defaultEditorHeight);
    const bool shallowProperties = compactLaneHeight(editorHeight);
    // Reserve the whole dock row first, then give only the timeline half an
    // input item. This leaves the left configuration zone interactive.
    ImGui::Dummy(ImVec2(contentWidth, editorHeight));
    const ImVec2 editorMin = ImGui::GetItemRectMin();
    const ImVec2 editorMax = ImGui::GetItemRectMax();
    const float zoneLeft = editorMin.x + kLabelWidth;
    const ImVec2 timelineMin(zoneLeft - timelineScrollX, editorMin.y);
    const float editorCanvasStartX = std::max(zoneLeft, timelineMin.x);
    ImGui::SetCursorScreenPos(ImVec2(editorCanvasStartX, timelineMin.y));
    const float chanceLeft = std::max(zoneLeft, timelineMin.x + beatOffset(clip->startBeat));
    const float chanceRight = std::min({editorMax.x, ImGui::GetWindowDrawList()->GetClipRectMax().x,
                                       timelineMin.x + beatOffset(clip->startBeat + clip->durationBeats)});
    const bool chanceVisible = chanceRight - chanceLeft >= 44.0f;
    const auto chanceCenter = laneChanceCenter(editorMin, ImVec2(chanceRight, editorMax.y));
    const bool overChance = chanceVisible && hoverRect(ImVec2(chanceCenter.x - 8, chanceCenter.y - 8),
                                     ImVec2(chanceCenter.x + 8, chanceCenter.y + 8));
    const ImVec2 canvasSize(std::max(1.0f, contentWidth - kLabelWidth - (editorCanvasStartX - timelineMin.x)),
                           std::max(1.0f, editorHeight - kLaneResizeHandleHeight));
    // In and out points, dragged from the lane's limits: at the clip's start
    // and end while the lane plays the whole clip, on their lines once set.
    // Tracked from their screen rectangles (as the resize grip below), and
    // ahead of the canvas, which must not also take the click.
    const double laneWindowLength = std::max(0.0, clip->durationBeats);
    auto setLaneWindow = [lane, laneWindowLength](double newIn, double newOut) {
        newIn = std::max(0.0, std::min(laneWindowLength, newIn));
        newOut = std::max(newIn, std::min(laneWindowLength, newOut));
        lane->windowInBeats = newIn;
        lane->windowOutBeats = newOut >= laneWindowLength - 1e-9 ? -1.0 : newOut;
    };
    bool windowInHot = false, windowOutHot = false;
    {
        double windowFrom = 0.0, windowTo = 0.0;
        ofxOceanodeTimelineLaneWindow(*clip, *lane, windowFrom, windowTo);
        const float inX = timelineMin.x + beatOffset(windowFrom), outX = timelineMin.x + beatOffset(windowTo);
        const bool inAtLimit = windowFrom <= clip->startBeat + 1e-9;
        const bool outAtLimit = windowTo >= clip->startBeat + laneWindowLength - 1e-9;
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const std::string windowKey = editorState.laneKeyTag + lane->id;   // (lane ids repeat between timelines)
        const bool dragging = editorState.windowDragLaneId == windowKey && ImGui::IsMouseDown(ImGuiMouseButton_Left);
        // Not while something else is being dragged across them. At the
        // clip's limit the grab zone leans outwards, off the content there.
        const bool grabbable = laneWindowLength > 0.0 && !overChance && mouse.x >= zoneLeft &&
                               (!ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Left));
        auto over = [&](float x, float before, float after) {
            return grabbable && hoverRect(ImVec2(x - before, editorMin.y), ImVec2(x + after, editorMax.y - kLaneResizeHandleHeight));
        };
        bool overIn = over(inX, inAtLimit ? 6.0f : 4.0f, inAtLimit ? 2.0f : 4.0f);
        bool overOut = over(outX, outAtLimit ? 2.0f : 4.0f, outAtLimit ? 6.0f : 4.0f);
        if(overIn && overOut) (mouse.x < 0.5f * (inX + outX) ? overOut : overIn) = false;   // together: by the side the mouse is on
        if((overIn || overOut) && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            editorState.windowDragLaneId = windowKey;
            editorState.windowDragOut = overOut;
            focusLane();
        }
        if(dragging) {
            const double in = windowFrom - clip->startBeat, out = windowTo - clip->startBeat;
            const double beat = view.snapBeat(beatAtOffset(mouse.x - timelineMin.x)) - clip->startBeat;
            if(editorState.windowDragOut) setLaneWindow(in, std::max(in, beat));
            else setLaneWindow(std::min(beat, out), out);
            ImGui::SetTooltip(editorState.windowDragOut ? "Out %.3f" : "In %.3f",
                              editorState.windowDragOut ? (lane->windowOutBeats < 0.0 ? laneWindowLength : lane->windowOutBeats)
                                                        : lane->windowInBeats);
        }
        if(editorState.windowDragLaneId == windowKey && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) editorState.windowDragLaneId.clear();
        windowInHot = dragging ? !editorState.windowDragOut : overIn;
        windowOutHot = dragging ? editorState.windowDragOut : overOut;
        if(windowInHot || windowOutHot) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    }
    const bool overWindowHandle = windowInHot || windowOutHot;
    if(overChance || overWindowHandle) ImGui::Dummy(canvasSize);
    else ImGui::InvisibleButton(("##clipEditorCanvas" + track.id + clip->id + lane->id).c_str(), canvasSize);
    const bool editorCanvasHovered = !overChance && !overWindowHandle && ImGui::IsItemHovered() && ImGui::GetIO().MousePos.x >= zoneLeft;
    if(!isFocused && editorCanvasHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) focusLane();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    // The lane's indentation, down the lane's height: a strip per level it
    // is inside, each in that level's header colour (the track's own last).
    // The editor and its properties panel sit tabbed in under the track's header.
    drawGutter(dl, editorMin, editorMax.y, clipIndent);
    dl->AddRectFilled(ImVec2(editorMin.x + clipIndent, editorMin.y), editorMax, laneBackground);
    // The lane's header: its track's header colour, 25% darker.
    dl->AddRectFilled(ImVec2(editorMin.x + clipIndent, editorMin.y), ImVec2(zoneLeft, editorMax.y),
                      laneHeaderColor(track.color));
    dl->AddLine(ImVec2(zoneLeft - 1.0f, editorMin.y), ImVec2(zoneLeft - 1.0f, editorMax.y), IM_COL32(track.color.r, track.color.g, track.color.b, isFocused ? 210 : 120));

    // The bottom strip is excluded from both the canvas item and properties
    // child. Track the drag directly from its rectangle so later editor
    // widgets cannot replace the handle's active ImGui id mid-drag.
    // (The canvas is not hovered under it either: a piano roll's MUT strip
    // reaches 4 px into the grip, and must not paint from a press there.)
    bool overLaneResize = false;
    {
        const ImVec2 handleMin(editorMin.x + clipIndent, editorMax.y - kLaneResizeHandleHeight);
        const ImVec2 handleMax(editorMax.x, editorMax.y);
        const bool resizeHovered = hoverRect(handleMin, handleMax);
        const std::string resizeKey = editorState.laneKeyTag + lane->id;   // (lane ids repeat between timelines)
        if(resizeHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            editorState.resizingLaneId = resizeKey;
            editorState.laneResizeStartMouseY = ImGui::GetIO().MousePos.y;
            editorState.laneResizeStartHeight = editorHeight;
            focusLane();
        }
        const bool resizeActive = editorState.resizingLaneId == resizeKey && ImGui::IsMouseDown(ImGuiMouseButton_Left);
        overLaneResize = resizeHovered || resizeActive;
        if(overLaneResize) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
        if(resizeActive) {
            editorState.laneEditorHeights[lane->id] = ofClamp(editorState.laneResizeStartHeight + ImGui::GetIO().MousePos.y - editorState.laneResizeStartMouseY,
                                                  laneEditorMinHeight(), kLaneEditorMaxHeight);
        }
        if(editorState.resizingLaneId == resizeKey && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) editorState.resizingLaneId.clear();
        const float separatorY = editorMax.y - kLaneResizeHandleHeight * 0.5f;
        dl->AddLine(ImVec2(handleMin.x, separatorY), ImVec2(handleMax.x, separatorY),
                    resizeActive ? IM_COL32(205, 205, 215, 235)
                                 : resizeHovered ? IM_COL32(190, 190, 200, 225)
                                                 : IM_COL32(110, 110, 118, 150),
                    resizeActive || resizeHovered ? 2.0f : 1.0f);
    }

    ImGui::SetCursorScreenPos(ImVec2(editorMin.x + 5.0f + clipIndent, editorMin.y + 4.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(5.0f, 4.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(5.0f, 4.0f));
    const float pianoKeyboardReserve = chordLane ? ofxOceanodeTimelineRegionEditor::chordHeaderWidth()
                                                 : laneEditors.keyboardReserve(lane->type);
    // At a shallow height keep the header in view, even if this pad was
    // scrolled while taller. The controls become accessible as it grows.
    if(shallowProperties) ImGui::SetNextWindowScroll(ImVec2(0, 0));
    ImGui::BeginChild(("##clipProperties" + track.id + clip->id + lane->id).c_str(),
                      ImVec2(kLabelWidth - 10.0f - clipIndent - pianoKeyboardReserve,
                             editorHeight - 8.0f - kLaneResizeHandleHeight), false,
                      shallowProperties ? ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse : ImGuiWindowFlags_None);
    // Header: fold and name, M/S at its right; the lane tabs follow directly below.
    if(foldButton(("##laneCollapse" + lane->id).c_str(), true)) editorState.collapsedLaneIds.insert(lane->id);
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Collapse lane");
    ImGui::SameLine();
    {
        // The pad ends a pixel past the track pads' S.
        const float playbackRight = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x - 1.0f;
        const float nameWidth = laneNameWidth(playbackRight);
        if(laneNameSelectable(fitText(laneLabel, nameWidth - 8.0f) + "##laneHeader" + lane->id, isFocused,
                              ImVec2(nameWidth, 0)))
            focusLane();
        drawLanePlayback(playbackRight);
    }
    reservePanelRightMargin();
    if(ImGui::BeginTabBar("##clipPropertyTabs", ImGuiTabBarFlags_FittingPolicyResizeDown)) {
        if(ImGui::BeginTabItem("Targets")) {
            if(ofxOceanodeTimelineLaneUsesNoteRoles(lane->type)) {
                laneEditor.drawTargets(context);
            } else {
                ImGui::SetNextItemWidth(-1.0f);
                // (A macro's timeline: a branch per canvas it reaches, with room to unfold one.)
                if(ImGui::BeginCombo("##addPatchTarget", "Add target...",
                                     context.targetGroups.empty() ? ImGuiComboFlags_None : ImGuiComboFlags_HeightLarge)) {
                    ImGui::InputText("Search parameters", laneTargetSearch, sizeof(laneTargetSearch));
                    ofxOceanodeTimelineTargetList(context.targetPaths, context.targetGroups, laneTargetSearch,
                                                  std::string(), context.requestedTargetPath);
                    ImGui::EndCombo();
                }
                const bool toggleLane = isToggleLane(*lane);
                const bool gateLane = lane->type == ofxOceanodeTimelineLaneType::MultiGate;
                constexpr float kChanceWidth = 64.0f;
                std::string removeTargetId;   // (applied after the list: it may take the target off the track)
                for(const auto& candidate : track.bindings) {
                    const bool assigned = std::find(lane->bindingIds.begin(), lane->bindingIds.end(), candidate.id) != lane->bindingIds.end();
                    // Taken off this lane's list with its "-".
                    if(!assigned && std::find(lane->hiddenBindingIds.begin(), lane->hiddenBindingIds.end(), candidate.id) !=
                                    lane->hiddenBindingIds.end()) continue;
                    bool enabled = assigned;
                    // One row each: checkbox and name, then (gates) the chance,
                    // Remove and Inspect pinned to the right (Inspect keeps
                    // its place on the rows that have none).
                    const float chanceReserve = assigned && gateLane ? kChanceWidth + ImGui::GetStyle().ItemSpacing.x : 0.0f;
                    const float inspectReserve = smallButtonReserve("?");
                    const float removeReserve = smallButtonReserve("-");
                    const float nameWidth = ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() -
                        ImGui::GetStyle().ItemInnerSpacing.x - inspectReserve - removeReserve - chanceReserve;
                    // A target outside the macro (a parameter of a canvas
                    // above it) says where it lives: "Canvas" for the main
                    // one, else that macro's name. The macro does not save it.
                    const bool outside = ofxOceanodeTimelineOutside::isOutside(candidate.parameterPath);
                    std::string outsideMark;
                    if(outside) {
                        const std::string absolute = ofxOceanodeTimelineOutside::absolutePath(targetCanvas, candidate.parameterPath);
                        const size_t canvasEnd = absolute.find("::");
                        std::string where = "Canvas";
                        if(canvasEnd != std::string::npos) {
                            // (The macro's title; its canvas's own name while the target is missing.)
                            const std::string canvasId = absolute.substr(0, canvasEnd);
                            const size_t last = canvasId.rfind(" / ");
                            where = last == std::string::npos ? canvasId : canvasId.substr(last + 3);
                            if(container->findTimelineParameter(absolute) != nullptr)
                                if(auto* home = container->getContainerForCanvasID(canvasId); home != nullptr && home != container.get())
                                    where = timeline.getMacroSequenceLabel(*home);
                        }
                        // (The parameter's own name keeps at least half of the row.)
                        outsideMark = " (" + fitText(where, std::max(0.0f, nameWidth * 0.5f - ImGui::CalcTextSize(" ()").x)) + ")";
                    }
                    const std::string name = fitText(compactParameterName(candidate.parameterPath),
                                                     nameWidth - (outside ? ImGui::CalcTextSize(outsideMark.c_str()).x : 0.0f)) +
                        outsideMark + (candidate.missingTarget ? " (!)" : "");
                    if(ImGui::Checkbox((name + "##target" + candidate.id).c_str(), &enabled)) {
                        if(enabled) timeline.addBindingToLane(scope(timeline), track.id, clip->id, lane->id, candidate.id);
                        else timeline.removeBindingFromLane(scope(timeline), track.id, clip->id, lane->id, candidate.id);
                    }
                    if(ImGui::IsItemHovered()) {
                        if(outside)
                            ImGui::SetTooltip("%s%s\nOutside this macro: saved with the canvas it lives in,\nnot with the macro.",
                                              ofxOceanodeTimelineOutside::absolutePath(targetCanvas, candidate.parameterPath).c_str(),
                                              candidate.missingTarget ? " (missing target)" : "");
                        else ImGui::SetTooltip("%s%s", candidate.parameterPath.c_str(), candidate.missingTarget ? " (missing target)" : "");
                    }
                    // The target's own menu, from a right-click anywhere on its
                    // row, checked or not (opened before the lane's, which
                    // then stays shut: see drawLaneMenu).
                    {
                        const std::string targetMenuId = "##targetMenu" + candidate.id;
                        const ImVec2 rowMin(ImGui::GetWindowPos().x, ImGui::GetItemRectMin().y);
                        const ImVec2 rowMax(ImGui::GetWindowPos().x + ImGui::GetWindowSize().x, ImGui::GetItemRectMax().y);
                        if(ImGui::IsMouseReleased(ImGuiMouseButton_Right) && ImGui::IsWindowHovered() &&
                           ImGui::IsMouseHoveringRect(rowMin, rowMax) &&
                           !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
                            ImGui::OpenPopup(targetMenuId.c_str());
                        if(ImGui::BeginPopup(targetMenuId.c_str())) {
                            ImGui::TextDisabled("%s", compactParameterName(candidate.parameterPath).c_str());
                            ImGui::Separator();
                            // Its node, on its canvas (opening the macro it is in) and centred there.
                            auto* shown = timeline.resolverFor(scope(timeline)).find(candidate.parameterPath);
                            if(ImGui::MenuItem("Show in Canvas", nullptr, false, shown != nullptr) && shown != nullptr)
                                container->showParameterInCanvas(*shown);
                            if(shown == nullptr && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                                ImGui::SetTooltip("%s is not in the patch", candidate.parameterPath.c_str());
                            ImGui::EndPopup();
                        }
                    }
                    if(assigned && gateLane) {
                        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - inspectReserve - removeReserve - chanceReserve +
                                        ImGui::GetStyle().ItemSpacing.x);
                        const auto found = lane->targetProbability.find(candidate.parameterPath);
                        float chance = (found == lane->targetProbability.end() ? 1.0f : found->second) * 100.0f;
                        ImGui::SetNextItemWidth(kChanceWidth);
                        if(ImGui::SliderFloat(("##targetChance" + candidate.id).c_str(), &chance, 0.0f, 100.0f, "%.0f%%"))
                            timeline.setLaneTargetProbability(scope(timeline), track.id, clip->id, lane->id, candidate.parameterPath, std::round(chance) / 100.0f);
                        if(ImGui::IsItemHovered())
                            ImGui::SetTooltip("Chance that each block reaches %s.\n"
                                              "Rolled per block and repeat (each row on its own);\n"
                                              "a block left out keeps it off.\n"
                                              "Ctrl/Cmd-click to type a value.", candidate.parameterPath.c_str());
                    }
                    ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - inspectReserve - removeReserve + ImGui::GetStyle().ItemSpacing.x);
                    if(ImGui::SmallButton(("-##removeTarget" + candidate.id).c_str())) removeTargetId = candidate.id;
                    if(ImGui::IsItemHovered())
                        ImGui::SetTooltip("Remove %s from this lane's targets.\n"
                                          "The track's other lanes keep it; once none of them\n"
                                          "lists it, the track lets go of it.",
                                          compactParameterName(candidate.parameterPath).c_str());
                    if(assigned) {
                        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - inspectReserve + ImGui::GetStyle().ItemSpacing.x);
                        if(ImGui::SmallButton(("?##inspect" + candidate.id).c_str())) {
                            inspectedTargetPath = candidate.parameterPath;
                            targetInspectorOpen = true;
                        }
                        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Inspect what drives %s", candidate.parameterPath.c_str());
                    }
                }
                if(!removeTargetId.empty())
                    timeline.removeTargetFromLaneList(scope(timeline), track.id, clip->id, lane->id, removeTargetId);
                if(toggleLane) {
                    ImGui::Separator();
                    bool drivesSolo = lane->drivesTrackSolo;
                    if(ImGui::Checkbox("Track solo##laneDrivesTrackSolo", &drivesSolo))
                        timeline.setLaneDrivesTrackSolo(scope(timeline), track.id, clip->id, lane->id, drivesSolo);
                    if(ImGui::IsItemHovered())
                        ImGui::SetTooltip("This toggle also drives %s's solo: on while a block plays,\n"
                                          "off between blocks. Outside the clip the solo holds.", track.name.c_str());
                }
            }
            if(!context.requestedTargetPath.empty())
                pendingTargetAssignment = {track.id, clip->id, lane->id, context.requestedTargetPath, context.requestedTargetRole, &scope(timeline)};
            if(!context.noteGroupToEdit.empty()) openNoteGroupSetup(timeline, nullptr, track.id, context.noteGroupToEdit);
            ImGui::EndTabItem();
        }

        if(ImGui::BeginTabItem("Lane")) {
            char laneName[256];
            std::snprintf(laneName, sizeof(laneName), "%s", lane->name.c_str());
            propertyLabel("Name");
            if(ImGui::InputText("##laneName", laneName, sizeof(laneName))) lane->name = laneName;
            int type = optionIndexForLane(*lane);
            propertyLabel("Type");
            if(ImGui::Combo("##laneType", &type, kLaneTypeOptions, kLaneTypeOptionCount)) {
                timeline.setClipLaneType(scope(timeline), track.id, clip->id, lane->id, laneTypeFromOptionIndex(type));
                if(type == kToggleOptionIndex) makeToggleLane(lane);
            }
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s", contentDescription(type));
            if(!ofxOceanodeTimelineLaneUsesNoteRoles(lane->type) &&
               lane->type != ofxOceanodeTimelineLaneType::MultiGate &&
               !ofxOceanodeTimelineIsHeldValueLane(lane->type)) {
                propertyLabel("Min");
                ImGui::DragFloat("##rangeMin", &lane->valueMin, 0.01f, -99999, 99999, "%.4g");
                if(ImGui::IsItemHovered()) ImGui::SetTooltip("Output range: the value at the bottom of the lane");
                propertyLabel("Max");
                ImGui::DragFloat("##rangeMax", &lane->valueMax, 0.01f, -99999, 99999, "%.4g");
                if(ImGui::IsItemHovered()) ImGui::SetTooltip("Output range: the value at the top of the lane");
            }
            // In and out points: the part of the clip this lane plays.
            {
                const double length = std::max(0.0, clip->durationBeats);
                double in = std::min(length, std::max(0.0, lane->windowInBeats));
                double out = lane->windowOutBeats < 0.0 ? length : std::min(length, std::max(in, lane->windowOutBeats));
                const double step = context.view.editIncrement();
                const auto& setWindow = setLaneWindow;
                propertyLabel("In");
                if(ImGui::InputDouble("##laneWindowIn", &in, step, step * 4.0, "%.3f") && std::isfinite(in))
                    setWindow(std::min(context.view.snapBeat(in), out), out);
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("In point, in beats from the clip's start: the lane starts playing there.\n"
                                      "Before it the lane is not there: gates, steps and notes rest, values hold.\n"
                                      "Its content does not move.");
                propertyLabel("Out");
                if(ImGui::InputDouble("##laneWindowOut", &out, step, step * 4.0, "%.3f") && std::isfinite(out))
                    setWindow(in, std::max(context.view.snapBeat(out), in));
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("Out point, in beats from the clip's start: the lane stops playing there.\n"
                                      "At the clip's length it follows the clip's end.");
                const double playheadInClip = beatPosition - clip->startBeat;
                const bool playheadInside = playheadInClip > 1e-6 && playheadInClip < length - 1e-6;
                ImGui::BeginDisabled(!playheadInside);
                if(ImGui::SmallButton("In here##laneWindow")) setWindow(context.view.snapBeat(playheadInClip), std::max(out, context.view.snapBeat(playheadInClip)));
                if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Set the in point at the playhead");
                ImGui::SameLine();
                if(ImGui::SmallButton("Out here##laneWindow")) setWindow(std::min(in, context.view.snapBeat(playheadInClip)), context.view.snapBeat(playheadInClip));
                if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Set the out point at the playhead");
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::BeginDisabled(!ofxOceanodeTimelineLaneHasWindow(*lane));
                if(ImGui::SmallButton("Whole clip##laneWindow")) { lane->windowInBeats = 0.0; lane->windowOutBeats = -1.0; }
                ImGui::EndDisabled();
            }
            ImGui::Separator();
            laneEditors.forType(lane->type).drawProperties(context);
            if(!context.noteGroupToEdit.empty())
                openNoteGroupSetup(timeline, nullptr, track.id, context.noteGroupToEdit);
            if(context.midiFileRequest != ofxOceanodeTimelineLaneEditorContext::MidiFile::None) {
                midiFileRequest = context.midiFileRequest;
                midiFileTrackId = track.id;
                midiFileClipId = clip->id;
                midiFileLaneId = lane->id;
                midiFileSequence = &scope(timeline);
            }

            ImGui::EndTabItem();
        }
        if(ofxOceanodeTimelineLaneUsesNoteRoles(lane->type)) {
            const bool chanceTab = ImGui::BeginTabItem("Chance");
            if(ImGui::IsItemHovered()) ImGui::SetTooltip(lane->type == ofxOceanodeTimelineLaneType::DrumGrid
                ? "How often this track plays: its phrases, its hits' chance, and the other tracks it waits for or follows."
                : "How often this track plays: its phrases, its notes' chance, and the other tracks it waits for or follows.");
            if(chanceTab) {
                const std::string chanceTrackId = track.id;
                drawTrackChance(timeline, scope(timeline), chanceTrackId);
                ImGui::EndTabItem();
            }
        }
        if(laneEditor.hasMutation()) {
            const bool mutateTab = ImGui::BeginTabItem("Mutate");
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Mutation rules: how notes with a MUT value change from repeat to repeat.");
            if(mutateTab) {
                laneEditor.drawMutation(context);
                ImGui::EndTabItem();
            }
        }
        if(laneEditor.hasRandomDeviation()) {
            const bool randomTab = ImGui::BeginTabItem("Rndm");
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Random deviation: every note may play octaves or semitones away, rolled each repeat.");
            if(randomTab) {
                laneEditor.drawRandomDeviation(context);
                ImGui::EndTabItem();
            }
        }
        if(const char* extraTab = laneEditor.extraTabLabel()) {
            if(ImGui::BeginTabItem(extraTab)) {
                laneEditor.drawExtraTab(context);
                ImGui::EndTabItem();
            }
        }
        if(const char* mixerTab = laneEditor.mixerTabLabel()) {
            if(ImGui::BeginTabItem(mixerTab)) {
                laneEditor.drawMixerTab(context);
                ImGui::EndTabItem();
            }
        }
        if(const char* toolTab = laneEditor.toolTabLabel()) {
            if(ImGui::BeginTabItem(toolTab)) {
                laneEditor.drawToolTab(context);
                ImGui::EndTabItem();
            }
        }
        // A chord bank's own panel (generate, style...), drawn by the node.
        if(chordLane && chordBank.panel) {
            if(ImGui::BeginTabItem(chordBank.panelLabel.empty() ? "Chords" : chordBank.panelLabel.c_str())) {
                chordBank.panel();
                ImGui::EndTabItem();
            }
        }
        ImGui::EndTabBar();
    }
    drawLaneMenu(true);
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    finishAbsoluteLayout(ImVec2(editorMin.x, editorMax.y));

    const float clipX1 = timelineMin.x + beatOffset(clip->startBeat);
    const float clipX2 = timelineMin.x + beatOffset(clip->startBeat + clip->durationBeats);
    const float left = std::max(zoneLeft, clipX1);
    const float right = std::min(editorMax.x, clipX2);
    if(right <= left) {
        if(chanceVisible) laneChanceControl(timeline, scope(timeline), track, *clip, *lane, chanceCenter);
        finishAbsoluteLayout(ImVec2(editorMin.x, editorMax.y));
        drawLfoControls();
        continue;
    }

    // Everything below draws actual clip content (notes / curve / steps),
    // which must never visually bleed into the pinned properties column
    // (and, for a piano roll, its pinned keyboard strip) to its left.
    dl->PushClipRect(ImVec2(zoneLeft - pianoKeyboardReserve, editorMin.y), ImVec2(editorMax.x, editorMax.y), true);

    // Resizing never folds a lane: keep its editable canvas at every height.
    // drawPreview is reserved for the arrow-folded branch above.
    // (Under an in or out handle the canvas is not hovered, whatever it asks.)
    canvasHoverBlocked = overWindowHandle || overLaneResize;
    {
        ofxOceanodeTimelineLaneCanvas canvas{editorMin, editorMax, timelineMin,
                                             zoneLeft, left, right, editorCanvasHovered, beatPosition};
        // A Drum Grid stays editable here while its floating window is open
        // (both edit the same lane; its drags are kept per place).
        canvas.displayOnly = inPianoWindow && lane->type != ofxOceanodeTimelineLaneType::DrumGrid;
        laneEditor.drawCanvas(context, canvas);
    }
    canvasHoverBlocked = false;
    // A click on a piano roll: the playhead there.
    if(context.requestedSeekBeat >= 0.0) seekShownTimeline(timeline, snapBeat(context.requestedSeekBeat));
    // Outside its in and out points the lane does not play: shaded, with a
    // line at each point (and at a limit while its handle is under the mouse).
    if(ofxOceanodeTimelineLaneHasWindow(*lane) || overWindowHandle) {
        double windowFrom = 0.0, windowTo = 0.0;
        ofxOceanodeTimelineLaneWindow(*clip, *lane, windowFrom, windowTo);
        const float clipX1 = timelineMin.x + beatOffset(clip->startBeat);
        const float clipX2 = timelineMin.x + beatOffset(clip->startBeat + std::max(0.0, clip->durationBeats));
        const float x1 = timelineMin.x + beatOffset(windowFrom), x2 = timelineMin.x + beatOffset(windowTo);
        const ImU32 shade = IM_COL32(8, 8, 10, 165), edge = IM_COL32(255, 205, 110, 230), hot = IM_COL32(255, 232, 175, 255);
        if(x1 > clipX1 + 0.5f || windowInHot) {
            const ImU32 ink = windowInHot ? hot : edge;
            if(x1 > clipX1 + 0.5f) dl->AddRectFilled(ImVec2(clipX1, editorMin.y), ImVec2(x1, editorMax.y), shade);
            dl->AddLine(ImVec2(x1, editorMin.y), ImVec2(x1, editorMax.y), ink, windowInHot ? 2.5f : 1.5f);
            dl->AddTriangleFilled(ImVec2(x1, editorMin.y), ImVec2(x1 + 7.0f, editorMin.y), ImVec2(x1, editorMin.y + 7.0f), ink);
        }
        if(clipX2 > x2 + 0.5f || windowOutHot) {
            const ImU32 ink = windowOutHot ? hot : edge;
            if(clipX2 > x2 + 0.5f) dl->AddRectFilled(ImVec2(x2, editorMin.y), ImVec2(clipX2, editorMax.y), shade);
            dl->AddLine(ImVec2(x2, editorMin.y), ImVec2(x2, editorMax.y), ink, windowOutHot ? 2.5f : 1.5f);
            dl->AddTriangleFilled(ImVec2(x2, editorMin.y), ImVec2(x2 - 7.0f, editorMin.y), ImVec2(x2, editorMin.y + 7.0f), ink);
        }
    }
    const float playheadX = timelineMin.x + beatOffset(beatPosition);
    if(playheadX >= zoneLeft && playheadX <= editorMax.x) dl->AddLine(ImVec2(playheadX, editorMin.y), ImVec2(playheadX, editorMax.y), kPlayhead, 2.0f);
    dl->PopClipRect();
    if(chanceVisible) laneChanceControl(timeline, scope(timeline), track, *clip, *lane, chanceCenter);
    finishAbsoluteLayout(ImVec2(editorMin.x, editorMax.y));
    drawLfoControls();
    } // end for(laneIndex : clip->lanes)
}
