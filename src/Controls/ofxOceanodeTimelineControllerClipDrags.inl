//
//  ofxOceanodeTimelineControllerClipDrags.inl
//  ofxOceanodeTimeline
//
//  Clip gestures finished by draw() after the track rows: the menu actions
//  and drags of clips in unfolded macro timelines, and a clip drag in the
//  shown timeline (move, resize, stretch, copy, across tracks), committed
//  or released as a click.
//  Part of ofxOceanodeTimelineController.cpp (it uses that file's includes and
//  helpers), included from it. Not compiled on its own.
//

void ofxOceanodeTimelineController::serviceClipDrags(ofxOceanodeTimelineManager& timeline, const ofxOceanodeTransportState& transportState,
                                                     double endBeat) {
    auto beatOffset = [&](double beat) { return beatToPixels(timeline, beat, transportState.bpm); };
    auto beatAtOffset = [&](float pixels) { return pixelsToBeat(timeline, pixels, transportState.bpm, endBeat); };
    // ---- Clips of unfolded macro timelines: menu actions and drags ----
    // Both go through the placement they started in, so beats and snapping
    // are the macro timeline's own.
    if(innerMenuRequest != InnerMenuRequest::None) {
        const auto request = innerMenuRequest;
        innerMenuRequest = InnerMenuRequest::None;
        if(innerMenuAt.sequence != nullptr && timeline.isLiveSequence(*innerMenuAt.sequence)) {
            auto& sequence = *innerMenuAt.sequence;
            if(const auto* clip = timeline.getClip(sequence, innerMenuTrackId, innerMenuClipId)) {
                if(request == InnerMenuRequest::Duplicate) {
                    timeline.duplicateClip(sequence, innerMenuTrackId, innerMenuClipId, innerMenuTrackId,
                                           clip->startBeat + clip->durationBeats);
                } else {
                    if(innerEditorOpen() && editorRowScope.sequence == &sequence &&
                       editorRowTrackId == innerMenuTrackId && editorRowClipId == innerMenuClipId) {
                        editorState.clipEditorOpen = false;
                        editorRowScope = {};
                    }
                    timeline.removeClip(sequence, innerMenuTrackId, innerMenuClipId);
                }
            }
        }
    }
    if(innerDrag.mode != ClipDragMode::None) {
        auto* clip = innerDrag.at.sequence != nullptr && timeline.isLiveSequence(*innerDrag.at.sequence)
            ? timeline.getClip(*innerDrag.at.sequence, innerDrag.trackId, innerDrag.clipId) : nullptr;
        if(clip == nullptr) {
            innerDrag = {};
        } else {
            const RowScopeGuard dragging(*this, &innerDrag.at);
            const auto* dragTrack = timeline.getTrack(scope(timeline), innerDrag.trackId);
            const auto& initial = innerDrag.initial;
            const float mouseX = ImGui::GetIO().MousePos.x;
            const double mouseBeat = beatAtOffset(mouseX - innerDrag.originX); // the macro timeline's beats
            if(ImGui::IsMouseDown(ImGuiMouseButton_Left) && !innerDrag.committed &&
               std::abs(mouseX - innerDrag.pressX) >= std::max(3.0f, ImGui::GetIO().MouseDragThreshold))
                innerDrag.committed = true;
            // The start goes either way with Trim and Repeat alike.
            const bool startDrag = innerDrag.mode == ClipDragMode::TrimStart || innerDrag.mode == ClipDragMode::RepeatStart;
            const double trimBeat = ofClamp(snapBeat(mouseBeat),
                                            clipStartLowestBeat(dragTrack, initial, innerDrag.mode == ClipDragMode::RepeatStart),
                                            initial.startBeat + initial.durationBeats - 1.0 / kPPQ);
            if(ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                if(innerDrag.committed) {
                    if(innerDrag.mode == ClipDragMode::Move) {
                        timeline.setClipTiming(scope(timeline), innerDrag.trackId, innerDrag.clipId,
                                               std::max(0.0, snapBeat(mouseBeat - innerDrag.grabOffsetBeats)), clip->durationBeats);
                    } else if(startDrag) {
                        // Preview only; the edit is applied on release.
                        ImDrawList* trimDl = ImGui::GetWindowDrawList();
                        const float oldX = innerDrag.originX + beatOffset(initial.startBeat);
                        const float newX = innerDrag.originX + beatOffset(trimBeat);
                        if(newX > oldX)
                            trimDl->AddRectFilled(ImVec2(oldX, innerDrag.rowTop), ImVec2(newX, innerDrag.rowBottom), IM_COL32(0, 0, 0, 140));
                        trimDl->AddLine(ImVec2(newX, innerDrag.rowTop), ImVec2(newX, innerDrag.rowBottom), IM_COL32(255, 210, 90, 240), 2.0f);
                    } else if(innerDrag.mode == ClipDragMode::StretchStart) {
                        // From the clip as it was, each frame: its end stays.
                        *clip = initial;
                        timeline.stretchClipStart(scope(timeline), innerDrag.trackId, innerDrag.clipId, std::max(0.0, snapBeat(mouseBeat)));
                    } else {
                        // From the clip as it was, each frame: never accumulate,
                        // and the edit reads what the clip was (its stretch, and
                        // whether it repeats: Trim keeps a repeating clip's repeats).
                        *clip = initial;
                        const auto operation = innerDrag.mode == ClipDragMode::Repeat ? ofxOceanodeTimelineEndEdit::Repeat
                            : innerDrag.mode == ClipDragMode::Stretch ? ofxOceanodeTimelineEndEdit::Stretch : ofxOceanodeTimelineEndEdit::Trim;
                        timeline.resizeClipEnd(scope(timeline), innerDrag.trackId, innerDrag.clipId,
                                               std::max(1.0 / kPPQ, snapBeat(mouseBeat - initial.startBeat)), operation);
                    }
                    // (Trim keeps a repeating clip's repeats: it reads as Repeat.)
                    const ClipDragMode shown = edgeDragShownFor(innerDrag.mode, &initial);
                    if(innerDrag.mode == ClipDragMode::Move) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                    else showEdgeCursor(shown);
                    ImGui::SetTooltip("%s in the macro's timeline\nStart: %.3f beats | Length: %.3f beats",
                        shown == ClipDragMode::Move ? "Move clip" : shown == ClipDragMode::TrimStart ? "Trim clip start"
                            : shown == ClipDragMode::RepeatStart ? "Repeat source from the start"
                            : shown == ClipDragMode::Stretch || shown == ClipDragMode::StretchStart ? "Stretch source"
                            : shown == ClipDragMode::Resize
                            ? "Trim source window" : "Repeat source",
                        startDrag ? trimBeat : clip->startBeat, clip->durationBeats);
                }
            } else {
                if(startDrag && innerDrag.committed && std::abs(trimBeat - clip->startBeat) > 1e-9)
                    timeline.resizeClipStart(scope(timeline), innerDrag.trackId, innerDrag.clipId, trimBeat,
                        innerDrag.mode == ClipDragMode::RepeatStart ? ofxOceanodeTimelineEndEdit::Repeat
                                                                    : ofxOceanodeTimelineEndEdit::Trim);
                innerDrag = {};
            }
        }
    }

    if(clipDragMode != ClipDragMode::None && clipDragCommitted) {
        if(const auto* activeClip = timeline.getClip(scope(timeline), draggingTrackId, draggingClipId)) {
            // (Trim keeps a repeating clip's repeats: it reads as Repeat. The
            // clip as the drag found it: a live edit may have changed it.)
            const ClipDragMode shown = edgeDragShownFor(clipDragMode, &dragInitialClip);
            const char* action = shown == ClipDragMode::Repeat ? "Repeat source"
                : shown == ClipDragMode::Stretch || shown == ClipDragMode::StretchStart ? "Stretch source"
                : shown == ClipDragMode::Resize ? "Trim source window (hidden data retained)"
                : shown == ClipDragMode::TrimStart ? "Trim clip start (hidden data retained)"
                : shown == ClipDragMode::RepeatStart ? "Repeat source from the start"
                : shown == ClipDragMode::Duplicate ? "Duplicate clip" : "Move clip";
            ImGui::SetTooltip("%s\nTimeline: %.3f beats | Source: %.3f beats | Stretch: %.2f%%\nAffects %zu clip(s), with all their lanes.", action,
                activeClip->durationBeats, activeClip->contentDurationBeats,
                ofxOceanodeTimelineClipTime::effectiveStretch(*activeClip) * 100.0,
                std::max<size_t>(1, groupDragSnapshot.size()));
        }
    }
    // A press on a clip released without a drag (see handleClip): Cmd/Ctrl
    // puts the clip in or out of the selection; a plain click on one of
    // several selected clips selects it alone.
    if(clipDragMode != ClipDragMode::None && !clipDragCommitted && !ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
       !draggingClipId.empty()) {
        const std::pair<std::string, std::string> pressed(draggingTrackId, draggingClipId);
        if(clipPressToggles) {
            if(selectedClips.erase(pressed) == 0) selectedClips.insert(pressed);
            clipSelectAnchor = pressed;
        } else if(clipPressKeptSelection) {
            selectedClips = {pressed};
        }
    }
    if(!ImGui::IsMouseDown(ImGuiMouseButton_Left)) clipPressToggles = clipPressKeptSelection = false;
    if(clipDragMode != ClipDragMode::None) {
        // An edge drag keeps its cursor from the press to the release.
        if(ImGui::IsMouseDown(ImGuiMouseButton_Left)) showEdgeCursor(edgeDragShownFor(clipDragMode, &dragInitialClip));
        // A duplicate can be dropped straight up or down onto another row,
        // so vertical movement starts that drag too.
        const float dragThreshold = std::max(3.0f, ImGui::GetIO().MouseDragThreshold);
        // (So does a move, of a clip that goes to the track it is dragged onto.)
        const auto* pressedTrack = timeline.getTrack(scope(timeline), draggingTrackId);
        const bool verticalDrag = clipDragMode == ClipDragMode::Duplicate ||
            (clipDragMode == ClipDragMode::Move && pressedTrack != nullptr &&
             ofxOceanodeTimelineManager::clipsChangeTrack(*pressedTrack));
        if(ImGui::IsMouseDown(ImGuiMouseButton_Left) && !clipDragCommitted &&
           (std::abs(ImGui::GetIO().MousePos.x - clipDragStartMouseX) >= dragThreshold ||
            (verticalDrag && std::abs(ImGui::GetIO().MousePos.y - clipDragStartMouseY) >= dragThreshold))) {
            clipDragCommitted = true;
        }
        if(clipDragMode == ClipDragMode::Duplicate) {
            // Where the copy would land: the row under the mouse, at the
            // snapped beat the grabbed point is dragged to.
            const ImVec2 mousePos = ImGui::GetIO().MousePos;
            const ClipDropRow* dropRow = nullptr;
            for(const auto& row : clipDropRows) {
                if(mousePos.y >= row.top && mousePos.y < row.bottom) { dropRow = &row; break; }
            }
            const auto* sourceClip = timeline.getClip(scope(timeline), draggingTrackId, draggingClipId);
            const double dropStart = std::max(0.0, snapBeat(beatAtOffset(mousePos.x - dragTimelineOriginX) - dragOffsetBeats));
            // Same row: the whole clip. Any other row: the grabbed lane, now
            // driving that row's parameter. Another track's single row: the
            // whole clip, mapped onto that track's matching parameters.
            const bool sameRow = dropRow != nullptr && dropRow->trackId == draggingTrackId &&
                (dropRow->bindingId.empty() || dropRow->bindingId == dragSourceBindingId);
            const std::string dropBindingId = dropRow == nullptr || sameRow ? std::string() : dropRow->bindingId;
            // Several selected clips are copied together: each one whole,
            // onto its own track, all moved by the beats the grabbed clip is
            // dragged, so their spacing holds. (Not moved at all: no copies,
            // they would only hide the clips they copy.)
            const bool several = groupDragSnapshot.size() > 1;
            double severalDelta = 0.0;
            if(several && sourceClip != nullptr) {
                double anchorStart = sourceClip->startBeat, earliest = sourceClip->startBeat;
                for(const auto& entry : groupDragSnapshot) {
                    if(entry.trackId == draggingTrackId && entry.clipId == draggingClipId) anchorStart = entry.startBeat;
                    earliest = std::min(earliest, entry.startBeat);
                }
                // The earliest copy stops at beat 0.
                severalDelta = std::max(dropStart - anchorStart, -earliest);
            }
            const bool severalMoved = std::abs(severalDelta) > 1e-9;
            if(several && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                if(clipDragCommitted && sourceClip != nullptr && dropRow != nullptr && severalMoved) {
                    ImDrawList* ghostDl = ImGui::GetWindowDrawList();
                    for(const auto& entry : groupDragSnapshot) {
                        const auto* member = timeline.getClip(scope(timeline), entry.trackId, entry.clipId);
                        if(member == nullptr) continue;
                        const float x1 = dragTimelineOriginX + beatOffset(entry.startBeat + severalDelta);
                        const float x2 = dragTimelineOriginX + beatOffset(entry.startBeat + severalDelta + entry.durationBeats);
                        // On every row of its track the clip is drawn on.
                        for(const auto& row : clipDropRows) {
                            if(row.trackId != entry.trackId) continue;
                            if(!row.bindingId.empty() &&
                               std::none_of(member->lanes.begin(), member->lanes.end(), [&](const auto& lane) {
                                   return std::find(lane.bindingIds.begin(), lane.bindingIds.end(), row.bindingId) != lane.bindingIds.end();
                               })) continue;
                            const ImVec2 ghostMin(x1, row.top + 2.0f), ghostMax(x2, row.bottom - 2.0f);
                            ghostDl->AddRectFilled(ghostMin, ghostMax, IM_COL32(255, 255, 255, 40), 3.0f);
                            ghostDl->AddRect(ghostMin, ghostMax, IM_COL32(255, 255, 255, 200), 3.0f, 0, 1.5f);
                            ghostDl->AddText(ImVec2(x1 + 5.0f, row.top + 4.0f), IM_COL32(255, 255, 255, 220),
                                             ("+ " + member->name).c_str());
                        }
                    }
                }
            } else if(several) {
                if(clipDragCommitted && sourceClip != nullptr && dropRow != nullptr && severalMoved) {
                    std::vector<std::pair<std::string, std::string>> copies;
                    for(const auto& entry : groupDragSnapshot) {
                        const std::string newClipId = timeline.duplicateClip(scope(timeline), entry.trackId, entry.clipId,
                            entry.trackId, std::max(0.0, entry.startBeat + severalDelta));
                        if(newClipId.empty())
                            ofLogWarning("ofxOceanodeTimelineController") << "Cannot duplicate clip " << entry.clipId << " on its track";
                        else copies.push_back({entry.trackId, newClipId});
                    }
                    if(!copies.empty()) {
                        selectedClips.clear();
                        selectedClips.insert(copies.begin(), copies.end());
                    }
                }
                clipDragMode = ClipDragMode::None;
                clipDragCommitted = false;
                draggingTrackId.clear();
                draggingClipId.clear();
                groupDragSnapshot.clear();
            } else if(ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                if(clipDragCommitted && sourceClip != nullptr && dropRow != nullptr) {
                    ImDrawList* ghostDl = ImGui::GetWindowDrawList();
                    const float x1 = dragTimelineOriginX + beatOffset(dropStart);
                    const float x2 = dragTimelineOriginX + beatOffset(dropStart + sourceClip->durationBeats);
                    const ImVec2 ghostMin(x1, dropRow->top + 2.0f), ghostMax(x2, dropRow->bottom - 2.0f);
                    ghostDl->AddRectFilled(ghostMin, ghostMax, IM_COL32(255, 255, 255, 40), 3.0f);
                    ghostDl->AddRect(ghostMin, ghostMax, IM_COL32(255, 255, 255, 200), 3.0f, 0, 1.5f);
                    ghostDl->AddText(ImVec2(x1 + 5.0f, dropRow->top + 4.0f), IM_COL32(255, 255, 255, 220),
                                     ("+ " + sourceClip->name).c_str());
                }
            } else {
                if(clipDragCommitted && sourceClip != nullptr && dropRow != nullptr) {
                    const std::string newClipId = timeline.duplicateClip(scope(timeline), draggingTrackId, draggingClipId,
                        dropRow->trackId, dropStart, dragSourceLaneId, dropBindingId);
                    if(newClipId.empty()) {
                        ofLogWarning("ofxOceanodeTimelineController")
                            << "Cannot duplicate \"" << sourceClip->name << "\" there: "
                            << "a track of another kind, or a piano roll dropped on a row with no note group";
                    } else {
                        selectedClips.clear();
                        selectedClips.insert({dropRow->trackId, newClipId});
                    }
                }
                clipDragMode = ClipDragMode::None;
                clipDragCommitted = false;
                draggingTrackId.clear();
                draggingClipId.clear();
                groupDragSnapshot.clear();
            }
        } else if(ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
                  (clipDragMode == ClipDragMode::TrimStart || clipDragMode == ClipDragMode::RepeatStart)) {
            // Preview only; the edit is applied on release.
            if(clipDragCommitted) {
                if(const auto* clip = timeline.getClip(scope(timeline), draggingTrackId, draggingClipId)) {
                    const auto* trimTrack = timeline.getTrack(scope(timeline), draggingTrackId);
                    const double mouseBeat = beatAtOffset(ImGui::GetIO().MousePos.x - dragTimelineOriginX);
                    // The start goes either way: Trim hides content and shows
                    // it again (then empty time; a Wave clip stops where its
                    // file starts), Repeat takes repeats off and adds them.
                    const double lowest = clipStartLowestBeat(trimTrack, *clip, clipDragMode == ClipDragMode::RepeatStart);
                    const double highest = clip->startBeat + clip->durationBeats - 1.0 / kPPQ;
                    trimPreviewBeat = ofClamp(snapBeat(mouseBeat), lowest, highest);
                    ImDrawList* trimDl = ImGui::GetWindowDrawList();
                    const float oldX = dragTimelineOriginX + beatOffset(clip->startBeat);
                    const float newX = dragTimelineOriginX + beatOffset(trimPreviewBeat);
                    if(newX > oldX)
                        trimDl->AddRectFilled(ImVec2(oldX, dragRowTop), ImVec2(newX, dragRowBottom), IM_COL32(0, 0, 0, 140));
                    else if(newX < oldX)
                        trimDl->AddRectFilled(ImVec2(newX, dragRowTop + 3.0f), ImVec2(oldX, dragRowBottom - 3.0f),
                                              trimTrack != nullptr ? IM_COL32(trimTrack->color.r, trimTrack->color.g, trimTrack->color.b, 70)
                                                                   : IM_COL32(200, 200, 200, 60));
                    trimDl->AddLine(ImVec2(newX, dragRowTop), ImVec2(newX, dragRowBottom), IM_COL32(255, 210, 90, 240), 2.0f);
                }
            }
        } else if(ImGui::IsMouseDown(ImGuiMouseButton_Left) && !clipDragCommitted) {
            // Not a drag yet.
        } else if(ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if(auto* clip = timeline.getClip(scope(timeline), draggingTrackId, draggingClipId)) {
                const double mouseBeat = beatAtOffset(ImGui::GetIO().MousePos.x - dragTimelineOriginX);
                // groupDragSnapshot holds the anchor clip itself too when a
                // drag started on a grouped/multi-selected clip -- look up
                // its own snapshot entry so the group-wide math below is
                // relative to where *everything* was when the drag began,
                // not just where the anchor is right now.
                const auto anchorSnapshot = groupDragSnapshot.empty() ? groupDragSnapshot.end()
                    : std::find_if(groupDragSnapshot.begin(), groupDragSnapshot.end(), [&](const auto& entry) {
                        return entry.trackId == draggingTrackId && entry.clipId == draggingClipId;
                    });
                if(clipDragMode == ClipDragMode::Move) {
                    // A clip also goes to the track of its kind under the mouse
                    // (Wave, or one that drives parameters: its lanes are pointed
                    // at that track's), with the clips dragged along when they
                    // all sit on its track (clips spread over several tracks
                    // only move in time).
                    const auto* fromTrack = timeline.getTrack(scope(timeline), draggingTrackId);
                    const ClipDropRow* overRow = nullptr;
                    for(const auto& row : clipDropRows)
                        if(ImGui::GetIO().MousePos.y >= row.top && ImGui::GetIO().MousePos.y < row.bottom) { overRow = &row; break; }
                    const auto* toTrack = overRow != nullptr ? timeline.getTrack(scope(timeline), overRow->trackId) : nullptr;
                    if(fromTrack != nullptr && toTrack != nullptr &&
                       ofxOceanodeTimelineManager::canMoveClipBetween(*fromTrack, *toTrack) &&
                       std::all_of(groupDragSnapshot.begin(), groupDragSnapshot.end(),
                                   [&](const auto& entry) { return entry.trackId == draggingTrackId; })) {
                        const std::string from = draggingTrackId, to = overRow->trackId;
                        std::vector<std::string> moving;
                        for(const auto& entry : groupDragSnapshot) moving.push_back(entry.clipId);
                        if(moving.empty()) moving.push_back(draggingClipId);
                        for(const auto& id : moving) {
                            // Matched from its lanes as the drag found them.
                            const std::vector<ofxOceanodeTimelineLane>* lanes = nullptr;
                            for(const auto& entry : groupDragSnapshot)
                                if(entry.clipId == id) lanes = &entry.lanes;
                            if(lanes == nullptr && id == draggingClipId) lanes = &dragInitialClip.lanes;
                            if(!timeline.moveClipToTrack(scope(timeline), from, id, to, dragInitialTrackId, lanes)) continue;
                            if(selectedClips.erase({from, id}) > 0) selectedClips.insert({to, id});
                            if(editorState.editorTrackId == from && editorState.editorClipId == id) editorState.editorTrackId = to;
                            if(pianoWindowTrackId == from && pianoWindowClipId == id) pianoWindowTrackId = to;
                            if(clipSettingsTrackId == from && clipSettingsClipId == id) clipSettingsTrackId = to;
                        }
                        for(auto& entry : groupDragSnapshot) entry.trackId = to;
                        draggingTrackId = to;
                        dragRowTop = overRow->top;
                        dragRowBottom = overRow->bottom;
                        clip = timeline.getClip(scope(timeline), draggingTrackId, draggingClipId); // it moved
                        // Its name as it was pressed, where that is free: crossing
                        // a track with a clip of that name leaves no number behind.
                        if(clip != nullptr && moving.size() == 1) {
                            clip->name.clear();
                            clip->name = ofxOceanodeTimelineSequence::makeUniqueClipName(*toTrack, dragInitialClip.name);
                        }
                    }
                    const double newStart = snapBeat(mouseBeat - dragOffsetBeats);
                    if(clip == nullptr) {
                        // (Not on the track it was sent to: nothing to move.)
                    } else if(!groupDragSnapshot.empty() && anchorSnapshot != groupDragSnapshot.end()) {
                        // Clamp the shared offset once, so the earliest member
                        // stops at beat 0 and the spacing between members holds.
                        double earliest = anchorSnapshot->startBeat;
                        for(const auto& entry : groupDragSnapshot) earliest = std::min(earliest, entry.startBeat);
                        if(clipDragChords.of != nullptr) earliest = std::min(earliest, clipDragChords.earliest);
                        const double deltaBeats = std::max(newStart - anchorSnapshot->startBeat, -earliest);
                        for(const auto& entry : groupDragSnapshot) {
                            timeline.setClipTiming(scope(timeline), entry.trackId, entry.clipId,
                                                   std::max(0.0, entry.startBeat + deltaBeats), entry.durationBeats);
                        }
                        moveClipDragChords(timeline, deltaBeats);
                    } else {
                        // (With chords along: the one shift for both, stopped where either reaches 0.)
                        const double earliest = clipDragChords.of != nullptr
                            ? std::min(dragInitialClip.startBeat, clipDragChords.earliest) : dragInitialClip.startBeat;
                        const double deltaBeats = std::max(newStart - dragInitialClip.startBeat, -earliest);
                        timeline.setClipTiming(scope(timeline), draggingTrackId, draggingClipId,
                                               clipDragChords.of != nullptr ? dragInitialClip.startBeat + deltaBeats : newStart,
                                               clip->durationBeats);
                        moveClipDragChords(timeline, deltaBeats);
                    }
                }
                else if(clipDragMode == ClipDragMode::StretchStart) {
                    const double target = std::max(0.0, snapBeat(mouseBeat));
                    const double initialEnd = dragInitialClip.startBeat + dragInitialClip.durationBeats;
                    if(!groupDragSnapshot.empty() && anchorSnapshot != groupDragSnapshot.end()) {
                        // The mirror of a group's right-edge stretch: the
                        // drag is a scale factor on the anchor clip's span,
                        // applied to every member about the group's shared
                        // right edge.
                        double earliest = anchorSnapshot->startBeat, groupEnd = 0.0;
                        for(const auto& entry : groupDragSnapshot) {
                            earliest = std::min(earliest, entry.startBeat);
                            groupEnd = std::max(groupEnd, entry.startBeat + entry.durationBeats);
                        }
                        // The one that puts the dragged clip's start under the mouse.
                        double scale = std::max(1.0 / kPPQ, groupEnd - target) /
                            std::max(1.0 / kPPQ, groupEnd - anchorSnapshot->startBeat);
                        // The earliest member (or chord along) stops at beat 0.
                        if(clipDragChords.of != nullptr) earliest = std::min(earliest, clipDragChords.earliest);
                        if(groupEnd - earliest > 1e-9) scale = std::min(scale, groupEnd / (groupEnd - earliest));
                        scaleClipDragChords(timeline, groupEnd, scale);
                        for(const auto& entry : groupDragSnapshot) {
                            const double memberEnd = groupEnd - (groupEnd - (entry.startBeat + entry.durationBeats)) * scale;
                            // As it was, ending where it will: the stretch below scales from there.
                            timeline.setClipTiming(scope(timeline), entry.trackId, entry.clipId,
                                                   std::max(0.0, memberEnd - entry.durationBeats), entry.durationBeats);
                            if(auto* member = timeline.getClip(scope(timeline), entry.trackId, entry.clipId)) {
                                member->contentDurationBeats = entry.contentDurationBeats;
                                member->contentStretch = std::max(1.0 / 1024.0, entry.contentStretch);
                                member->repeatContent = entry.repeatContent;
                                for(size_t i = 0; i < member->lanes.size() && i < entry.laneWindows.size(); ++i) {
                                    member->lanes[i].windowInBeats = entry.laneWindows[i].first;
                                    member->lanes[i].windowOutBeats = entry.laneWindows[i].second;
                                }
                                timeline.stretchClipStart(scope(timeline), entry.trackId, entry.clipId,
                                                          std::max(0.0, memberEnd - entry.durationBeats * scale));
                            }
                        }
                    } else {
                        // From the clip as it was, each frame: never accumulate.
                        *clip = dragInitialClip;
                        if(target > initialEnd + 1.0 / kPPQ &&
                           timeline.reverseClip(scope(timeline), draggingTrackId, draggingClipId)) {
                            // Stretched on past its end: the clip flips and
                            // plays backwards, from its old end to the mouse.
                            timeline.setClipTiming(scope(timeline), draggingTrackId, draggingClipId, initialEnd, clip->durationBeats);
                            clip->repeatContent = dragInitialClip.repeatContent;
                            clip->contentStretch = std::max(1.0 / 1024.0, dragInitialContentStretch);
                            timeline.resizeClipEnd(scope(timeline), draggingTrackId, draggingClipId,
                                                   target - initialEnd, ofxOceanodeTimelineEndEdit::Stretch);
                        } else {
                            // (A clip that cannot play backwards stops at its shortest.)
                            timeline.stretchClipStart(scope(timeline), draggingTrackId, draggingClipId, target);
                            // The chords along by the scale the clip took, about its end.
                            if(const auto* stretched = timeline.getClip(scope(timeline), draggingTrackId, draggingClipId))
                                scaleClipDragChords(timeline, initialEnd,
                                                    stretched->durationBeats / std::max(1.0 / kPPQ, dragInitialClip.durationBeats));
                        }
                    }
                }
                else {
                    const double duration = std::max(1.0 / kPPQ, snapBeat(mouseBeat - clip->startBeat));
                    if(!groupDragSnapshot.empty() && anchorSnapshot != groupDragSnapshot.end()) {
                        // Express the drag as a scale factor on the anchor
                        // clip's own original span, then apply that same
                        // factor to every member's original span (from the
                        // snapshot) around the group's shared left edge --
                        // the group-wide equivalent of what the single-clip
                        // branch below does for just one clip.
                        const double scale = duration / std::max(1.0 / kPPQ, anchorSnapshot->durationBeats);
                        if(clipDragMode == ClipDragMode::Stretch) scaleClipDragChords(timeline, groupDragAnchorBeat, scale);
                        for(const auto& entry : groupDragSnapshot) {
                            const double newMemberStart = groupDragAnchorBeat + (entry.startBeat - groupDragAnchorBeat) * scale;
                            const double newMemberDuration = std::max(1.0 / kPPQ, entry.durationBeats * scale);
                            // At its original length: the edit below scales from there.
                            timeline.setClipTiming(scope(timeline), entry.trackId, entry.clipId, std::max(0.0, newMemberStart), entry.durationBeats);
                            if(auto* member = timeline.getClip(scope(timeline), entry.trackId, entry.clipId)) {
                                member->contentDurationBeats = entry.contentDurationBeats;
                                member->contentStretch = std::max(1.0 / 1024.0, entry.contentStretch);
                                // Restore the source mapping before applying a fresh
                                // delta; never accumulate edits over previous frames.
                                // (A Wave clip: its slice too. The repeat as it was:
                                // Trim keeps a repeating clip's repeats.)
                                const auto* memberTrack = timeline.getTrack(scope(timeline), entry.trackId);
                                if(memberTrack != nullptr && memberTrack->isWaveTrack) {
                                    member->waveSourceStartBeat = entry.waveSourceStartBeat;
                                    member->contentOffsetBeats = entry.contentOffsetBeats;
                                }
                                member->repeatContent = entry.repeatContent;
                                for(size_t i = 0; i < member->lanes.size() && i < entry.laneWindows.size(); ++i) {
                                    member->lanes[i].windowInBeats = entry.laneWindows[i].first;
                                    member->lanes[i].windowOutBeats = entry.laneWindows[i].second;
                                }
                                const auto operation = clipDragMode == ClipDragMode::Repeat ? ofxOceanodeTimelineEndEdit::Repeat
                                    : clipDragMode == ClipDragMode::Stretch ? ofxOceanodeTimelineEndEdit::Stretch : ofxOceanodeTimelineEndEdit::Trim;
                                timeline.resizeClipEnd(scope(timeline), entry.trackId, entry.clipId, newMemberDuration, operation);
                            }
                        }
                    } else if(clipDragMode == ClipDragMode::Stretch &&
                              snapBeat(mouseBeat) < dragInitialClip.startBeat - 1.0 / kPPQ) {
                        // Stretched back past its start: the clip flips and
                        // plays backwards, stretched over what is left of its start.
                        const double newStart = std::max(0.0, snapBeat(mouseBeat));
                        *clip = dragInitialClip;
                        timeline.reverseClip(scope(timeline), draggingTrackId, draggingClipId);
                        timeline.setClipTiming(scope(timeline), draggingTrackId, draggingClipId, newStart, clip->durationBeats);
                        clip->repeatContent = dragInitialClip.repeatContent;
                        clip->contentStretch = std::max(1.0 / 1024.0, dragInitialContentStretch);
                        timeline.resizeClipEnd(scope(timeline), draggingTrackId, draggingClipId,
                                               std::max(1.0 / kPPQ, dragInitialClip.startBeat - newStart),
                                               ofxOceanodeTimelineEndEdit::Stretch);
                    } else {
                        // From the clip as it was, each frame (and back from a
                        // flip): never accumulate, and the edit reads what the
                        // clip was (its stretch, a Wave clip's slice, and
                        // whether it repeats: Trim keeps a repeating clip's repeats).
                        *clip = dragInitialClip;
                        const auto operation = clipDragMode == ClipDragMode::Repeat ? ofxOceanodeTimelineEndEdit::Repeat
                            : clipDragMode == ClipDragMode::Stretch ? ofxOceanodeTimelineEndEdit::Stretch : ofxOceanodeTimelineEndEdit::Trim;
                        timeline.resizeClipEnd(scope(timeline), draggingTrackId, draggingClipId, duration, operation);
                        if(clipDragMode == ClipDragMode::Stretch)
                            if(const auto* stretched = timeline.getClip(scope(timeline), draggingTrackId, draggingClipId))
                                scaleClipDragChords(timeline, dragInitialClip.startBeat,
                                                    stretched->durationBeats / std::max(1.0 / kPPQ, dragInitialClip.durationBeats));
                    }
                }
            }
        } else {
            if((clipDragMode == ClipDragMode::TrimStart || clipDragMode == ClipDragMode::RepeatStart) && clipDragCommitted) {
                const auto* trimClip = timeline.getClip(scope(timeline), draggingTrackId, draggingClipId);
                if(trimClip != nullptr && std::abs(trimPreviewBeat - trimClip->startBeat) > 1e-9)
                    timeline.resizeClipStart(scope(timeline), draggingTrackId, draggingClipId, trimPreviewBeat,
                        clipDragMode == ClipDragMode::RepeatStart ? ofxOceanodeTimelineEndEdit::Repeat
                                                                  : ofxOceanodeTimelineEndEdit::Trim);
            }
            // A click on a clip's body (under its title band), released
            // without a drag: the playhead there, as a click on empty track space.
            if(clipDragMode == ClipDragMode::Move && !clipDragCommitted && clipPressBeat >= 0.0)
                seekShownTimeline(timeline, snapBeat(clipPressBeat));
            clipPressBeat = -1.0;
            clipDragMode = ClipDragMode::None;
            clipDragCommitted = false;
            draggingTrackId.clear();
            draggingClipId.clear();
            groupDragSnapshot.clear();
            clipDragChords = {};
        }
    }
}
