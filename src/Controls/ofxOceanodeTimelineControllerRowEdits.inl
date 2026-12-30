//
//  ofxOceanodeTimelineControllerRowEdits.inl
//  ofxOceanodeTimeline
//
//  What draw() does once every track row is laid out: the gestures that
//  need all the rows (a header dragged to another place, the selection box,
//  a Shift+click range, a click on nothing), and the edits the rows and
//  their menus asked for, made after the iteration over the tracks.
//  Part of ofxOceanodeTimelineController.cpp (it uses that file's includes and
//  helpers), included from it. Not compiled on its own.
//

// `arrangement`: the shown timeline as draw() laid it out this frame.
void ofxOceanodeTimelineController::handleTrackAreaGestures(ofxOceanodeTimelineManager& timeline, const ofxOceanodeTimelineSequence& arrangement,
                                                            const ofxOceanodeTransportState& transportState, double endBeat, float zoneLeft,
                                                            float timelineScrollX, bool emptyTrackAreaClickedThisFrame,
                                                            bool trackPadClickedThisFrame) {
    // Where tracks go when dragged: a sibling position, or into a folder.
    auto siblingIndex = [&](const ofxOceanodeTimelineTrack& of) {
        size_t index = 0;
        for(const auto& other : scope(timeline).tracks) {
            if(&other == &of) break;
            if(other.parentId == of.parentId) ++index;
        }
        return index;
    };
    // ---- Track header drag: reorder, or drop into a folder ----------------
    if(!trackHeaderDragId.empty()) {
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        if(!trackHeaderDragging && ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
           std::abs(mouse.y - trackHeaderDragStart.y) > 5.0f) trackHeaderDragging = true;
        // Where the dragged track would land under the mouse: before or after
        // a row, or (the middle of a folder row) inside that folder.
        // outOf: the outermost folder the drop leaves (see below); canLeave: it could leave one.
        struct Drop {
            std::string parentId; size_t index = 0; float lineY = 0; float lineX = 0; const TrackHeaderRow* into = nullptr; bool valid = false;
            const ofxOceanodeTimelineTrack* outOf = nullptr; bool canLeave = false;
        };
        Drop drop;
        // How far left of the press the mouse goes for each folder a drop leaves.
        constexpr float kFolderLeaveStep = kFolderIndent * 2.0f;
        // What the drag moves: the pressed track, or every selected one when
        // it is one of several. In track order, and without what is inside
        // a selected folder (that goes with its folder).
        std::vector<const ofxOceanodeTimelineTrack*> moved;
        if(trackHeaderDragging) {
            const bool several = selectedTracks.size() > 1 && selectedTracks.count(trackHeaderDragId) > 0;
            for(const auto& candidate : arrangement.tracks) {
                if(several ? selectedTracks.count(candidate.id) == 0 : candidate.id != trackHeaderDragId) continue;
                bool insideMoved = false;
                if(several)
                    for(const auto* parent = arrangement.parentOf(candidate); parent != nullptr && !insideMoved; parent = arrangement.parentOf(*parent))
                        insideMoved = selectedTracks.count(parent->id) > 0;
                if(!insideMoved) moved.push_back(&candidate);
            }
        }
        if(trackHeaderDragging && !trackHeaderRows.empty()) {
            const TrackHeaderRow* row = nullptr;
            for(const auto& candidate : trackHeaderRows)
                if(mouse.y >= candidate.minY && mouse.y < candidate.maxY) row = &candidate;
            if(row == nullptr) row = mouse.y < trackHeaderRows.front().minY ? &trackHeaderRows.front() : &trackHeaderRows.back();
            const auto* rowTrack = timeline.getTrack(scope(timeline), row->trackId);
            if(rowTrack != nullptr) {
                const float height = std::max(1.0f, row->maxY - row->minY);
                const float t = (mouse.y - row->minY) / height;
                const float rowLeft = ImGui::GetWindowPos().x;
                if(row->isFolder && t > 0.25f && t < 0.75f) {
                    drop.parentId = row->trackId;
                    drop.index = std::numeric_limits<size_t>::max();
                    drop.into = row;
                } else {
                    // Under the last row of a folder there is no row of the
                    // level outside to drop before: the drop leaves the folder
                    // (after it, one level out) for each step the mouse is
                    // left of where the drag started, and leaves every folder
                    // when it is below the last row. Never further out than
                    // the row that follows.
                    const ofxOceanodeTimelineTrack* after = rowTrack;
                    int depth = row->depth;
                    if(t >= 0.5f) {
                        const bool lastRow = row == &trackHeaderRows.back();
                        const int shallowest = lastRow ? 0 : std::min((row + 1)->depth, row->depth);
                        const int stepsOut = mouse.y >= trackHeaderRows.back().maxY ? row->depth
                            : static_cast<int>(std::max(0.0f, trackHeaderDragStart.x - mouse.x) / kFolderLeaveStep);
                        const int wanted = std::max(shallowest, row->depth - stepsOut);
                        drop.canLeave = shallowest < row->depth;
                        while(depth > wanted) {
                            const auto* folder = arrangement.parentOf(*after);
                            if(folder == nullptr) break;
                            after = folder;
                            drop.outOf = folder;
                            --depth;
                        }
                    }
                    drop.parentId = after->parentId;
                    drop.index = siblingIndex(*after) + (t >= 0.5f ? 1 : 0);
                    drop.lineY = t >= 0.5f ? row->maxY : row->minY;
                    drop.lineX = rowLeft + depth * kFolderIndent;
                }
                // Never into one of the dragged folders, or anything inside it.
                drop.valid = !moved.empty();
                for(const auto* each : moved)
                    if(!drop.parentId.empty() && arrangement.isWithin(drop.parentId, each->id)) drop.valid = false;
                // Among their new siblings, the old places of the dragged tracks before the drop close up.
                if(drop.valid && drop.index != std::numeric_limits<size_t>::max()) {
                    const size_t under = drop.index;
                    for(const auto* each : moved)
                        if(each->parentId == drop.parentId && siblingIndex(*each) < under) --drop.index;
                }
            }
            ImDrawList* overlay = ImGui::GetWindowDrawList();
            const ImU32 color = drop.valid ? IM_COL32(150, 200, 255, 255) : IM_COL32(255, 110, 110, 200);
            if(drop.into != nullptr)
                overlay->AddRect(ImVec2(ImGui::GetWindowPos().x + 1, drop.into->minY + 1),
                                 ImVec2(ImGui::GetWindowPos().x + kLabelWidth - 1, drop.into->maxY - 1), color, 0.0f, 0, 2.0f);
            else
                overlay->AddLine(ImVec2(drop.lineX, drop.lineY), ImVec2(ImGui::GetWindowPos().x + kLabelWidth, drop.lineY), color, 2.0f);
            if(!moved.empty()) {
                const std::string what = moved.size() > 1 ? ofToString(moved.size()) + " tracks" : moved.front()->name;
                const auto* intoFolder = drop.into != nullptr ? timeline.getTrack(scope(timeline), drop.into->trackId) : nullptr;
                ImGui::SetTooltip("%s", intoFolder != nullptr ? ("Move " + what + " into " + intoFolder->name).c_str()
                                      : drop.outOf != nullptr ? ("Move " + what + " after " + drop.outOf->name + ", out of it").c_str()
                                      : drop.canLeave ? ("Move " + what + "\nDrag left, or below the last track, to take it out of the folder.").c_str()
                                      : ("Move " + what).c_str());
            }
        }
        if(!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if(trackHeaderDragging && drop.valid && moved.size() == 1) {
                trackMoveRequests.push_back({moved.front()->id, drop.parentId, drop.index});
            } else if(trackHeaderDragging && drop.valid) {
                // Several: each to the end of where they go first, in track
                // order, so they are together whatever was between them; then
                // (dropped between two rows) each to its place from there.
                for(const auto* each : moved)
                    trackMoveRequests.push_back({each->id, drop.parentId, std::numeric_limits<size_t>::max()});
                if(drop.index != std::numeric_limits<size_t>::max())
                    for(size_t place = 0; place < moved.size(); ++place)
                        trackMoveRequests.push_back({moved[place]->id, drop.parentId, drop.index + place});
            } else if(!trackHeaderDragging && trackHeaderDragKeptSelection) {
                // A click on one of several selected tracks, not a drag: that track alone.
                selectedTracks = {trackHeaderDragId};
            }
            trackHeaderDragId.clear();
            trackHeaderDragging = false;
            trackHeaderDragKeptSelection = false;
        }
    }

    // Empty track space: a click moves the playhead (on release), a drag
    // draws a box that selects the clips it touches, and the markers of a
    // Marker Track (Shift or Cmd/Ctrl adds to the selection).
    if(emptyTrackAreaClickedThisFrame) {
        marqueePending = true;
        marqueeActive = false;
        marqueeStartX = ImGui::GetIO().MousePos.x;
        marqueeStartY = ImGui::GetIO().MousePos.y;
        marqueeAdditive = ImGui::GetIO().KeyShift || ImGui::GetIO().KeyCtrl || ImGui::GetIO().KeySuper;
    }
    if(marqueePending) {
        const ImVec2 mouseNow = ImGui::GetIO().MousePos;
        const ImVec2 boxMin(std::min(marqueeStartX, mouseNow.x), std::min(marqueeStartY, mouseNow.y));
        const ImVec2 boxMax(std::max(marqueeStartX, mouseNow.x), std::max(marqueeStartY, mouseNow.y));
        auto clipsInBox = [&]() {
            std::vector<std::pair<std::string, std::string>> hits;
            for(const auto& rect : clipScreenRects) {
                if(rect.x2 < boxMin.x || rect.x1 > boxMax.x || rect.y2 < boxMin.y || rect.y1 > boxMax.y) continue;
                hits.emplace_back(rect.trackId, rect.clipId);
            }
            return hits;
        };
        // A marker: its line where the box crosses its row, or its flag.
        auto markerInBox = [&](const TrackMarkerScreenRect& rect) {
            if(rect.bottom < boxMin.y || rect.top > boxMax.y) return false;
            return (rect.x >= boxMin.x && rect.x <= boxMax.x) ||
                   (rect.flagRight >= boxMin.x && rect.x <= boxMax.x && rect.flagBottom >= boxMin.y);
        };
        if(ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if(!marqueeActive && (std::abs(mouseNow.x - marqueeStartX) >= std::max(4.0f, ImGui::GetIO().MouseDragThreshold) ||
                                  std::abs(mouseNow.y - marqueeStartY) >= std::max(4.0f, ImGui::GetIO().MouseDragThreshold))) {
                marqueeActive = true;
            }
            if(marqueeActive) {
                auto* boxDl = ImGui::GetWindowDrawList();
                boxDl->PushClipRectFullScreen();
                // Highlight what the box will select.
                for(const auto& rect : clipScreenRects) {
                    if(rect.x2 < boxMin.x || rect.x1 > boxMax.x || rect.y2 < boxMin.y || rect.y1 > boxMax.y) continue;
                    boxDl->AddRectFilled(ImVec2(rect.x1, rect.y1), ImVec2(rect.x2, rect.y2), IM_COL32(255, 255, 255, 70));
                }
                for(const auto& rect : trackMarkerScreenRects)
                    if(markerInBox(rect))
                        boxDl->AddRectFilled(ImVec2(rect.x, rect.top + 2.0f), ImVec2(rect.flagRight, rect.flagBottom),
                                             IM_COL32(255, 255, 255, 110));
                boxDl->AddRectFilled(boxMin, boxMax, IM_COL32(120, 170, 255, 40));
                boxDl->AddRect(boxMin, boxMax, IM_COL32(150, 190, 255, 200));
                boxDl->PopClipRect();
            }
        } else {
            if(marqueeActive) {
                selectedTracks.clear();
                if(!marqueeAdditive) selectedClips.clear();
                for(const auto& hit : clipsInBox()) selectedClips.insert(hit);
                if(!marqueeAdditive) trackMarkerSelection.clear();
                for(const auto& rect : trackMarkerScreenRects) {
                    if(!markerInBox(rect)) continue;
                    if(trackMarkerSelTrackId != rect.trackId) {
                        trackMarkerSelection.clear();
                        trackMarkerSelTrackId = rect.trackId;
                    }
                    trackMarkerSelection.insert(rect.uid);
                }
            } else if(container->getTransport() != nullptr) {
                const float timelineMouseX = marqueeStartX - zoneLeft + timelineScrollX;
                const double rawBeat = ofClamp(
                    pixelsToBeat(timeline, timelineMouseX, transportState.bpm, endBeat), 0.0, endBeat);
                seekShownTimeline(timeline, snapBeat(rawBeat));
            }
            marqueePending = false;
            marqueeActive = false;
        }
    }

    // A Shift+click on a clip (see handleClip): with every row laid out,
    // the clips of the rows from the anchor's to the clicked one's that
    // overlap the beats from the start of the earlier of the two to the end
    // of the later join the selection (on one row: those between them).
    // No anchor (or one no longer shown): the clicked clip alone joins it.
    if(!clipRangeSelectTo.second.empty()) {
        const auto to = clipRangeSelectTo;
        clipRangeSelectTo = {};
        auto rowTop = [&](const std::string& trackId) {
            float top = std::numeric_limits<float>::max();
            for(const auto& row : clipDropRows)
                if(row.trackId == trackId) top = std::min(top, row.top);
            return top;
        };
        const auto* toClip = timeline.getClip(scope(timeline), to.first, to.second);
        const auto* fromClip = clipSelectAnchor.second.empty() ? nullptr
            : timeline.getClip(scope(timeline), clipSelectAnchor.first, clipSelectAnchor.second);
        const float toTop = rowTop(to.first);
        const float fromTop = fromClip != nullptr ? rowTop(clipSelectAnchor.first) : std::numeric_limits<float>::max();
        if(toClip != nullptr) {
            selectedTracks.clear();
            if(fromClip == nullptr || fromTop == std::numeric_limits<float>::max() || toTop == std::numeric_limits<float>::max()) {
                selectedClips.insert(to);
                clipSelectAnchor = to;
            } else {
                const double low = std::min(fromClip->startBeat, toClip->startBeat);
                const double high = std::max(fromClip->startBeat + fromClip->durationBeats, toClip->startBeat + toClip->durationBeats);
                const float topLow = std::min(fromTop, toTop), topHigh = std::max(fromTop, toTop);
                constexpr double kTouch = 1e-9; // (a clip that only touches the span stays out)
                for(const auto& track : scope(timeline).tracks) {
                    const float top = rowTop(track.id);
                    if(top < topLow || top > topHigh) continue;
                    for(const auto& clip : track.clips)
                        if(clip.startBeat < high - kTouch && clip.startBeat + clip.durationBeats > low + kTouch)
                            selectedClips.insert({track.id, clip.id});
                }
                selectedClips.insert(to);
            }
        }
    }

    // A plain click that landed on no clip at all (every clip's handleClip
    // leaves anyClipInteractionClaimedThisFrame false) drops the current
    // multi-selection, the same way clicking empty space deselects in any
    // selection-based editor. Gated to this child window so it doesn't fire
    // for the Group/Ungroup toolbar buttons above it (those are outside
    // "##TimelineViewport" and handle the click themselves).
    // A click in a menu opened from here (a clip's Group / Merge) is not
    // one: it would empty the selection the menu item acts on.
    // A click inside the clip editor is editing that clip, not empty space:
    // keep the selection so S / Delete / Group still act on it.
    const bool clickInEditor = std::any_of(editorScreenSpans.begin(), editorScreenSpans.end(), [&](const auto& span) {
        return ImGui::GetIO().MousePos.y >= span.first && ImGui::GetIO().MousePos.y <= span.second;
    });
    if(ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
       ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem))
        lastClickInEditor = clickInEditor;
    if(ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !anyClipInteractionClaimedThisFrame && !clickInEditor &&
       !ImGui::GetIO().KeyShift && !ImGui::GetIO().KeyCtrl && !ImGui::GetIO().KeySuper && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_NoPopupHierarchy)) {
        selectedClips.clear();
        if(!trackPadClickedThisFrame) {
            selectedTracks.clear();
            innerSelectedTracks.clear();
        }
    }

    if(!pendingTargetAssignment.path.empty()) {
        const auto request = std::move(pendingTargetAssignment);
        pendingTargetAssignment = {};
        auto& target = request.sequence != nullptr && timeline.isLiveSequence(*request.sequence) ? *request.sequence : scope(timeline);
        timeline.bindClipTarget(target, request.trackId, request.clipId, request.laneId, request.path, request.role);
    }

    if(!breakClipLanesRequest.second.empty()) {
        const auto source = breakClipLanesRequest;
        breakClipLanesRequest = {};
        const auto created = timeline.breakClipLanesIntoTracks(scope(timeline), source.first, source.second);
        if(!created.empty()) {
            selectedClips.clear(); selectedTracks.clear();
            for(const auto& clip : created) selectedTracks.insert(clip.first);
            if(editorState.editorTrackId == source.first && editorState.editorClipId == source.second) {
                editorState.clipEditorOpen = false;
                editorState.editorTrackId.clear(); editorState.editorClipId.clear(); editorState.editorLaneId.clear();
                laneEditors.clearSelection();
            }
        }
    }
}

void ofxOceanodeTimelineController::serviceEditRequests(ofxOceanodeTimelineManager& timeline, const ofxOceanodeTransportState& transportState,
                                                        double endBeat) {
    auto beatAtOffset = [&](float pixels) { return pixelsToBeat(timeline, pixels, transportState.bpm, endBeat); };
    // What the menus of unfolded tracks asked for, in their own timelines.
    for(const auto& request : innerTrackRequests) {
        if(request.sequence == nullptr || !timeline.isLiveSequence(*request.sequence)) continue;
        auto& sequence = *request.sequence;
        if(request.kind == InnerTrackRequest::Kind::Duplicate) {
            const auto id = timeline.duplicateTrack(sequence, request.trackId);
            if(!id.empty()) {
                selectedClips.clear();
                selectedTracks.clear();
                innerSelectedTracks = {std::make_pair(static_cast<const ofxOceanodeTimelineSequence*>(&sequence), id)};
            }
        } else if(request.kind == InnerTrackRequest::Kind::RemoveBinding) {
            timeline.removeBinding(sequence, request.trackId, request.bindingId);
        } else {
            // What the editor holds about the track goes with it.
            innerOpenRows.erase(std::remove_if(innerOpenRows.begin(), innerOpenRows.end(), [&](const InnerOpenRow& open) {
                return open.at.sequence == &sequence && open.trackId == request.trackId;
            }), innerOpenRows.end());
            if(innerEditorOpen() && editorRowScope.sequence == &sequence && editorRowTrackId == request.trackId) {
                editorState.clipEditorOpen = false;
                editorRowScope = {};
            }
            if(innerDrag.at.sequence == &sequence && innerDrag.trackId == request.trackId) innerDrag = {};
            innerSelectedTracks.erase(std::make_pair(static_cast<const ofxOceanodeTimelineSequence*>(&sequence), request.trackId));
            timeline.removeTrack(sequence, request.trackId);
        }
    }
    innerTrackRequests.clear();
    // Renaming one of them.
    if(requestInnerRename) {
        requestInnerRename = false;
        ImGui::OpenPopup("Rename track##innerTrackRename");
    }
    if(ImGui::IsPopupOpen("Rename track##innerTrackRename")) centerNextModal();
    if(ImGui::BeginPopupModal("Rename track##innerTrackRename", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if(innerRenameSequence == nullptr || !timeline.isLiveSequence(*innerRenameSequence)) {
            ImGui::CloseCurrentPopup();
        } else {
            const auto* renamedTrack = timeline.getTrack(*innerRenameSequence, innerRenameTrackId);
            ImGui::TextDisabled(renamedTrack != nullptr && renamedTrack->isFolder
                ? "A folder of the macro's timeline: it is renamed wherever that timeline shows."
                : "A track of the macro's timeline: it is renamed wherever that timeline shows.");
            if(ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
            const bool entered = ImGui::InputText("Name##innerTrackName", innerRenameName, sizeof(innerRenameName),
                                                  ImGuiInputTextFlags_EnterReturnsTrue);
            if(ImGui::Button("Rename") || entered) {
                timeline.renameTrack(*innerRenameSequence, innerRenameTrackId, innerRenameName);
                if(const auto* track = timeline.getTrack(*innerRenameSequence, innerRenameTrackId)) timeline.syncChannelStrip(*track);
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if(ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    // A library Macro saved from its macro track.
    if(!saveMacroTrackId.empty()) {
        const std::string savedTrackId = saveMacroTrackId;
        saveMacroTrackId.clear();
        if(const auto* macroTrack = timeline.getTrack(scope(timeline), savedTrackId))
            if(auto* macroCanvas = timeline.findMacroContainer(scope(timeline), *macroTrack)) timeline.saveGlobalMacro(*macroCanvas);
    }

    serviceTrackPaste(timeline);
    if(!duplicateTrackId.empty()) {
        // A channel track gets a graph and a strip of its own, at the update
        // (selected when made); any other, a copy now.
        const auto* duplicated = timeline.getTrack(scope(timeline), duplicateTrackId);
        if(duplicated != nullptr && duplicated->isChannelTrack() && ofxOceanodeTimelineAudioGraph::provider() != nullptr) {
            timeline.requestDuplicateChannelTrack(scopeRef(), duplicateTrackId);
            duplicateTrackId.clear();
        } else {
            const auto id = timeline.duplicateTrack(scope(timeline), duplicateTrackId);
            duplicateTrackId.clear();
            if(!id.empty()) {
                selectedClips.clear();
                selectedTracks = {id};
            }
        }
    }

    // Folders and track order (after the track iteration, like the others).
    for(const auto& move : trackMoveRequests) timeline.moveTrack(scope(timeline), move.trackId, move.parentId, move.index);
    trackMoveRequests.clear();
    // "+ Track" > Folder around the selected track.
    if(requestNewFolder) {
        requestNewFolder = false;
        const auto folderId = timeline.createFolder(scope(timeline), "Folder", newFolderParentId);
        if(const auto* around = newFolderAroundTrackId.empty() ? nullptr : timeline.getTrack(scope(timeline), newFolderAroundTrackId)) {
            // In the track's place, holding it.
            size_t index = 0;
            for(const auto& other : scope(timeline).tracks) {
                if(other.id == around->id) break;
                if(other.parentId == around->parentId && other.id != folderId) ++index;
            }
            const std::string aroundId = around->id;
            timeline.moveTrack(scope(timeline), folderId, newFolderParentId, index);
            timeline.moveTrack(scope(timeline), aroundId, folderId, 0);
        }
        newFolderAroundTrackId.clear();
        selectedClips.clear();
        selectedTracks = {folderId};
    }

    // Controller-only state of a track about to be removed.
    auto forgetTrackInEditor = [&](const std::string& deletedId) {
        // Clear controller-only state before the manager destroys all of the
        // track's bindings, clips and lanes.
        if(const auto* deletedTrack = timeline.getTrack(scope(timeline), deletedId)) {
            for(const auto& clip : deletedTrack->clips) {
                for(const auto& lane : clip.lanes) {
                    editorState.collapsedLaneIds.erase(lane.id);
                    editorState.laneEditorHeights.erase(lane.id);
                }
            }
        }
        if(editorState.clipEditorOpen && editorState.editorTrackId == deletedId) {
            editorState.clipEditorOpen = false;
            editorState.editorTrackId.clear();
            editorState.editorClipId.clear();
            editorState.editorLaneId.clear();
            laneEditors.clearSelection();
        }
        if(draggingTrackId == deletedId) {
            clipDragMode = ClipDragMode::None;
            draggingTrackId.clear();
            draggingClipId.clear();
            groupDragSnapshot.clear();
        }
        laneEditors.forgetTrack(deletedId);
        // Persistent group membership for this track's clips is cleaned up
        // inside timeline.removeTrack() itself; only the ephemeral
        // selection is this controller's own responsibility.
        for(auto it = selectedClips.begin(); it != selectedClips.end();) {
            if(it->first == deletedId) it = selectedClips.erase(it); else ++it;
        }
        selectedTracks.erase(deletedId);
    };
    if(requestTrackDeletion) {
        forgetTrackInEditor(trackDeletionId);
        // A channel track takes its graph and its strip with it (at the update).
        const auto* deleted = timeline.getTrack(scope(timeline), trackDeletionId);
        if(channelPanelTrack == trackDeletionId) channelPanelTrack.clear();
        if(deleted != nullptr && (deleted->isChannelTrack() || deleted->isMixerTrack()) && !trackDeletionKeepsNodes &&
           ofxOceanodeTimelineAudioGraph::provider() != nullptr) {
            if(channelPanelTrack == trackDeletionId) channelPanelTrack.clear();
            timeline.requestDeleteChannelTrack(scopeRef(), trackDeletionId);
        } else timeline.removeTrack(scope(timeline), trackDeletionId);
        requestTrackDeletion = false;
        trackDeletionKeepsNodes = false;
        trackDeletionId.clear();
    }
    if(requestFolderDeletion) {
        requestFolderDeletion = false;
        if(!folderDeletionKeepsTracks) {
            const auto& arrangement = scope(timeline);
            for(const auto& inside : scope(timeline).tracks)
                if(inside.id != folderDeletionId && arrangement.isWithin(inside.id, folderDeletionId)) forgetTrackInEditor(inside.id);
        }
        forgetTrackInEditor(folderDeletionId);
        timeline.removeFolder(scope(timeline), folderDeletionId, folderDeletionKeepsTracks);
        folderDeletionId.clear();
    }

    if(requestClipDeletion) {
        if(const auto* deletedClip = timeline.getClip(scope(timeline), clipDeletionTrackId, clipDeletionClipId)) {
            for(const auto& lane : deletedClip->lanes) {
                editorState.collapsedLaneIds.erase(lane.id);
                editorState.laneEditorHeights.erase(lane.id);
            }
        }
        if(editorState.clipEditorOpen && editorState.editorTrackId == clipDeletionTrackId && editorState.editorClipId == clipDeletionClipId) {
            editorState.clipEditorOpen = false;
            editorState.editorTrackId.clear();
            editorState.editorClipId.clear();
            editorState.editorLaneId.clear();
            laneEditors.clearSelection();
        }
        if(draggingTrackId == clipDeletionTrackId && draggingClipId == clipDeletionClipId) {
            clipDragMode = ClipDragMode::None;
            draggingTrackId.clear();
            draggingClipId.clear();
            groupDragSnapshot.clear();
        }
        selectedClips.erase({clipDeletionTrackId, clipDeletionClipId});
        // removeClip() itself drops this clip from any group and dissolves
        // that group if it falls below two members -- nothing further to
        // clean up on the model side here.
        timeline.removeClip(scope(timeline), clipDeletionTrackId, clipDeletionClipId);
        requestClipDeletion = false;
        clipDeletionTrackId.clear();
        clipDeletionClipId.clear();
    }

    if(!mergeTrackId.empty()) {
        const std::string trackId = mergeTrackId;
        const std::vector<std::string> clipIds = std::move(mergeClipIds);
        mergeTrackId.clear(); mergeClipIds.clear();
        auto merging = [&](const std::string& id) { return std::find(clipIds.begin(), clipIds.end(), id) != clipIds.end(); };
        // No clip may stay referenced while the manager replaces one and removes the others.
        if(editorState.clipEditorOpen && editorState.editorTrackId == trackId && merging(editorState.editorClipId)) {
            editorState.clipEditorOpen = false;
            editorState.editorClipId.clear();
            editorState.editorLaneId.clear();
            laneEditors.clearSelection();
        }
        if(draggingTrackId == trackId && merging(draggingClipId)) {
            clipDragMode = ClipDragMode::None;
            draggingTrackId.clear();
            draggingClipId.clear();
            groupDragSnapshot.clear();
        }
        const auto mergedId = timeline.mergeClips(scope(timeline), trackId, clipIds);
        if(mergedId.empty()) {
            ofLogWarning("ofxOceanodeTimelineController") << "Cannot merge these clips: a Drum Grid would need a row longer than "
                << ofxOceanodeTimelineDrumGrid::kMaxLength << " beats";
        } else {
            selectedClips.clear();
            selectedClips.insert({trackId, mergedId});
        }
    }

    if(requestSeparateStateCaptureClip) {
        const std::string trackId = separateStateCaptureTrackId;
        const std::string clipId = separateStateCaptureClipId;
        requestSeparateStateCaptureClip = false;
        separateStateCaptureTrackId.clear();
        separateStateCaptureClipId.clear();
        if(timeline.separateStateCaptureClip(scope(timeline), trackId, clipId) > 1 &&
           editorState.clipEditorOpen && editorState.editorTrackId == trackId && editorState.editorClipId == clipId) {
            // The original keeps its first lane, but the editor may have
            // been focused on any of the lanes that just moved to new clips.
            editorState.clipEditorOpen = false;
            editorState.editorTrackId.clear();
            editorState.editorClipId.clear();
            editorState.editorLaneId.clear();
        }
    }

    if(!keyboardClipDeletionRequests.empty()) {
        for(const auto& deletion : keyboardClipDeletionRequests) {
            const auto& trackId = deletion.first;
            const auto& clipId = deletion.second;
            const auto* deletedClip = timeline.getClip(scope(timeline), trackId, clipId);
            if(deletedClip == nullptr) continue;
            for(const auto& lane : deletedClip->lanes) {
                editorState.collapsedLaneIds.erase(lane.id);
                editorState.laneEditorHeights.erase(lane.id);
            }
            if(editorState.clipEditorOpen && editorState.editorTrackId == trackId && editorState.editorClipId == clipId) {
                editorState.clipEditorOpen = false;
                editorState.editorTrackId.clear();
                editorState.editorClipId.clear();
                editorState.editorLaneId.clear();
            }
            if(draggingTrackId == trackId && draggingClipId == clipId) {
                clipDragMode = ClipDragMode::None;
                draggingTrackId.clear();
                draggingClipId.clear();
                groupDragSnapshot.clear();
            }
            timeline.removeClip(scope(timeline), trackId, clipId);
        }
        keyboardClipDeletionRequests.clear();
    }

    serviceMorphRequests(timeline);
    serviceMidiFileRequest(timeline);
    serviceAudioConversions(timeline);
    serviceBrowserSamples(timeline, transportState.beatPosition);

    if(waveFileRequest != WaveFileRequest::None) {
        const auto request = waveFileRequest;
        const std::string requestTrackId = waveFileRequestTrackId;
        const std::string requestClipId = waveFileRequestClipId;
        const double requestBeat = waveFileRequestBeat;
        waveFileRequest = WaveFileRequest::None;
        waveFileRequestTrackId.clear();
        waveFileRequestClipId.clear();
        const auto result = ofSystemLoadDialog(
            request == WaveFileRequest::ReplaceClip ? "Replace wave file" : "Load wave file", false);
        if(result.bSuccess) {
            // (An AIFF or MP3 is placed once it is WAV, at a later frame's pass here.)
            convertThen({result.filePath}, [this, request, requestTrackId, requestClipId, requestBeat](
                            ofxOceanodeTimelineManager& timeline, const std::vector<std::string>& wavs) {
                if(wavs.empty() || timeline.isEditLocked()) return;
                const std::string& path = wavs.front();
                if(request == WaveFileRequest::NewTrack) {
                    // The track is only worth creating once a file is chosen --
                    // cancelling used to be the difference between an empty track
                    // and none at all.
                    const auto trackId = timeline.createWaveTrack(scope(timeline));
                    placeNewTrack(timeline, trackId); // after the selected track, as any track from "+ Track"
                    createWaveClipFromFile(timeline, trackId, path,
                                           requestBeat, timeline.beatsPerBarOf(scope(timeline)));
                    timeline.requestWaveChannel(scopeRef(), trackId);   // its own node and mixer strip
                } else if(request == WaveFileRequest::NewClip) {
                    createWaveClipFromFile(timeline, requestTrackId, path,
                                           requestBeat, timeline.beatsPerBarOf(scope(timeline)));
                } else {
                    replaceWaveClipFromFile(timeline, requestTrackId, requestClipId, path);
                }
            });
            serviceAudioConversions(timeline);   // a WAV goes in this frame, as before
        }
    }

    // A keyframe of an unfolded row's timeline goes through the placement it
    // was asked in: scope() and the beats under the mouse are that timeline's.
    if(requestGlobalKeyframe) {
        requestGlobalKeyframe = false;
        if(globalKeyScope.sequence == nullptr || timeline.isLiveSequence(*globalKeyScope.sequence)) {
            const RowScopeGuard adding(*this, globalKeyScope.sequence != nullptr ? &globalKeyScope : nullptr);
            // (Either changes the clip's keyframes: the selection's indexes
            // no longer say which.)
            globalKeySelection.clear();
            globalKeySelAnchor = -1;
            if(globalKeyPaste) {
                // The pasted ones are selected, ready to be copied on or deleted.
                const auto pasted = timeline.pasteGlobalKeyframes(scope(timeline), globalKeyTrackId, globalKeyClipId, globalKeyBeat);
                if(!pasted.empty()) {
                    globalKeySelScope = globalKeyScope;
                    globalKeySelTrackId = globalKeyTrackId;
                    globalKeySelClipId = globalKeyClipId;
                    globalKeySelection.insert(pasted.begin(), pasted.end());
                }
            } else {
                timeline.addGlobalKeyframe(scope(timeline), globalKeyTrackId, globalKeyClipId, globalKeyBeat);
            }
        }
        globalKeyScope = {};
        globalKeyPaste = false;
    }
    // A Marker Track's selected markers: those still there (undo, or a
    // preset, can take a marker or its track away).
    if(!trackMarkerSelection.empty()) {
        const auto* selectionTrack = timeline.getTrack(static_cast<const ofxOceanodeTimelineSequence&>(scope(timeline)),
                                                       trackMarkerSelTrackId);
        if(selectionTrack == nullptr || !selectionTrack->isMarkerTrack) trackMarkerSelection.clear();
        else
            for(auto it = trackMarkerSelection.begin(); it != trackMarkerSelection.end();) {
                if(ofxOceanodeTimelineManager::findTrackMarker(*selectionTrack, *it) == nullptr) it = trackMarkerSelection.erase(it);
                else ++it;
            }
    }
    // A click anywhere else on the tracks leaves no marker selected, as for
    // the Global Track's keyframes below (not a click in a menu or popup).
    // Shift keeps them: it adds a clip, or a box, to the selection.
    if(!trackMarkerSelection.empty() && !trackMarkerSelectedThisFrame && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
       !ImGui::GetIO().KeyShift &&
       !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) &&
       ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_NoPopupHierarchy))
        trackMarkerSelection.clear();
    trackMarkerSelectedThisFrame = false;
    if(!trackMarkerRemoveUids.empty()) {
        for(const int uid : trackMarkerRemoveUids) timeline.removeTrackMarker(scope(timeline), trackMarkerRemoveTrackId, uid);
        trackMarkerRemoveUids.clear();
        trackMarkerSelection.clear();
    }
    // A Marker Track's new marker (its + or menu), then opened to edit it.
    if(requestNewTrackMarker) {
        requestNewTrackMarker = false;
        const int uid = timeline.addTrackMarker(scope(timeline), newTrackMarkerTrackId, newTrackMarkerBeat);
        if(uid >= 0)
            if(const auto* track = timeline.getTrack(static_cast<const ofxOceanodeTimelineSequence&>(scope(timeline)), newTrackMarkerTrackId))
                openTrackMarkerPopup(*track, uid, trackMarkerPopupAnchor);
    }
    if(globalKeyEditScope.sequence != nullptr && !timeline.isLiveSequence(*globalKeyEditScope.sequence)) {
        // Its timeline is gone (the macro deleted, a preset loaded).
        globalKeyEditScope = {};
        globalKeyRemoveIndexes.clear();
        globalKeyDragIndex = globalEaseResetIndex = globalEaseDragIndex = -1;
    }
    if(globalKeySelScope.sequence != nullptr && !timeline.isLiveSequence(*globalKeySelScope.sequence)) {
        globalKeySelScope = {};
        globalKeySelection.clear();
        globalKeySelAnchor = -1;
    }
    // A click anywhere else on the tracks leaves no keyframe selected. Not a
    // click in a menu: a popup opened from this window counts as hovering
    // it, and the press on "Copy" or "Delete" would empty the selection
    // before the release that runs them.
    if(!globalKeySelection.empty() && !globalKeySelectedThisFrame && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
       !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) &&
       ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_NoPopupHierarchy))
        globalKeySelection.clear();
        globalKeySelAnchor = -1;
    globalKeySelectedThisFrame = false;
    {
        const RowScopeGuard editingGlobalKey(*this, globalKeyEditScope.sequence != nullptr ? &globalKeyEditScope : nullptr);
        if(!globalKeyRemoveIndexes.empty()) {
            timeline.removeGlobalKeyframes(scope(timeline), globalKeyEditTrackId, globalKeyEditClipId, globalKeyRemoveIndexes);
            globalKeyRemoveIndexes.clear();
            globalKeySelection.clear();
            globalKeySelAnchor = -1;
        }
        if(globalKeyDragIndex >= 0) {
            // The selection, when the dragged keyframe is one of several selected.
            const bool together = globalKeySelection.size() > 1 && globalKeySelection.count(globalKeyDragIndex) > 0 &&
                globalKeySelScope.sequence == globalKeyEditScope.sequence && globalKeySelTrackId == globalKeyEditTrackId &&
                globalKeySelClipId == globalKeyEditClipId;
            if(!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                // A click, not a drag: that keyframe alone.
                if(together && !globalKeyDragMoved) globalKeySelection = {globalKeyDragIndex};
                globalKeyDragIndex = -1;
            } else if(ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f)) {
                globalKeyDragMoved = true;
                // The keyframe follows the mouse along its clip, snapped like a clip.
                const double beat = snapBeat(std::max(0.0, beatAtOffset(ImGui::GetIO().MousePos.x - globalKeyDragOriginX)));
                if(together) {
                    // ...and the others selected with it, at their distances.
                    const std::vector<size_t> indexes(globalKeySelection.begin(), globalKeySelection.end());
                    const size_t anchor = static_cast<size_t>(std::distance(globalKeySelection.begin(),
                                                                            globalKeySelection.find(globalKeyDragIndex)));
                    const auto moved = timeline.moveGlobalKeyframes(scope(timeline), globalKeyEditTrackId, globalKeyEditClipId,
                                                                    indexes, static_cast<size_t>(globalKeyDragIndex), beat);
                    if(moved.empty()) globalKeyDragIndex = -1;
                    else {
                        globalKeySelection = std::set<int>(moved.begin(), moved.end());
                        globalKeyDragIndex = moved[anchor];
                    }
                } else {
                    const int moved = timeline.moveGlobalKeyframe(scope(timeline), globalKeyEditTrackId, globalKeyEditClipId,
                                                                   static_cast<size_t>(globalKeyDragIndex), beat);
                    if(moved < 0) globalKeyDragIndex = -1;
                    else {
                        // (The dragged keyframe is the selected one: it follows.)
                        if(moved != globalKeyDragIndex && !globalKeySelection.empty()) globalKeySelection = {moved};
                        globalKeyDragIndex = moved;
                    }
                }
            }
        }
        if(globalEaseResetIndex >= 0) {
            timeline.setGlobalKeyframeEase(scope(timeline), globalKeyEditTrackId, globalKeyEditClipId,
                                            static_cast<size_t>(globalEaseResetIndex), ofxOceanodeTimelineCurveTension{});
            globalEaseResetIndex = -1;
            globalEaseDragIndex = -1;
        }
        if(globalEaseDragIndex >= 0) {
            if(!ImGui::IsMouseDown(ImGuiMouseButton_Left)) globalEaseDragIndex = -1;
            else if(ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f)) {
                // As a Curve lane's sigmoid segment: sideways moves the bend, up steepens it.
                const ImVec2 mouse = ImGui::GetIO().MousePos;
                ofxOceanodeTimelineCurveTension ease;
                ease.inflection = ofClamp(globalEaseDragInitial.inflection +
                    (mouse.x - globalEaseDragStart.x) / std::max(1.0f, globalEaseDragWidth), 0.01f, 0.99f);
                ease.steepness = ofClamp(globalEaseDragInitial.steepness *
                    std::exp(-(mouse.y - globalEaseDragStart.y) / 40.0f * 0.5f), 0.1f, 10.0f);
                timeline.setGlobalKeyframeEase(scope(timeline), globalKeyEditTrackId, globalKeyEditClipId,
                                                static_cast<size_t>(globalEaseDragIndex), ease);
            }
        }
    }
    if(requestClipSplit) {
        requestClipSplit = false;
        splitClipsAt(timeline, clipSplitTrackId, clipSplitClipId, clipSplitBeat);
        clipSplitTrackId.clear();
        clipSplitClipId.clear();
    }
    if(requestWaveSplit) {
        const std::string splitTrackId = waveSplitTrackId;
        const std::string splitClipId = waveSplitClipId;
        requestWaveSplit = false;
        waveSplitTrackId.clear();
        waveSplitClipId.clear();
        splitClipsAt(timeline, splitTrackId, splitClipId, clipSplitBeat);
    }

    if(requestRemoveBinding) {
        timeline.removeBinding(scope(timeline), removeBindingTrackId, removeBindingId);
        requestRemoveBinding = false;
        removeBindingTrackId.clear();
        removeBindingId.clear();
    }

    // Lane requests come from the clip editor: its clip's sequence.
    {
    const RowScopeGuard editorRequests(*this, innerEditorOpen() ? &editorRowScope : nullptr);
    const InnerLaneState editorLaneState(*this, innerEditorOpen() ? editorRowScope.sequence : nullptr);
    if(requestAddLane) {
        requestAddLane = false;
        const int optionIndex = ofClamp(pendingAddLaneType, 0, kLaneTypeOptionCount - 1);
        const auto laneType = laneTypeFromOptionIndex(optionIndex);
        const char* laneName = kLaneTypeOptions[optionIndex];
        const auto newLaneId = timeline.createLane(scope(timeline), editorState.editorTrackId, editorState.editorClipId, laneName, laneType);
        if(!newLaneId.empty()) {
            editorState.editorLaneId = newLaneId;
            if(!pendingAddLaneTarget.empty()) timeline.addBindingToLane(scope(timeline), editorState.editorTrackId,
                editorState.editorClipId, newLaneId, pendingAddLaneTarget);
            if(laneType == ofxOceanodeTimelineLaneType::MultiCurve)
                timeline.fitMultiCurvesToTarget(scope(timeline), editorState.editorTrackId, editorState.editorClipId, newLaneId);
            pendingAddLaneTarget.clear();
        }
        if(!newLaneId.empty() && optionIndex == kToggleOptionIndex)
            makeToggleLane(timeline.getLane(scope(timeline), editorState.editorTrackId, editorState.editorClipId, newLaneId));
    }

    if(requestTrackNewClip) {
        requestTrackNewClip = false;
        const auto created = createNewClip(timeline, trackNewClipTrackId, pendingClipBindingId, pendingClipLaneType, pendingClipName,
                                           snapBeat(pendingStartBeat), std::max(1.0 / kPPQ, snapBeat(pendingDurationBeats)));
        if(created.kind != NewClip::NoteSetup && !created.clipId.empty()) {
            // The new clip opens in the editor.
            if(rowScope != nullptr) {
                // A clip of an unfolded row's timeline: the editor stays on that row
                // (a copy: opening it assigns editorRowScope, which rowScope points at).
                const RowScope at = *rowScope;
                openInnerClipEditor(at, trackNewClipTrackId, created.clipId, created.laneId);
            } else {
                editorState.editorTrackId = trackNewClipTrackId;
                editorState.editorClipId = created.clipId;
                editorState.editorLaneId = created.laneId;
                editorRowScope = {};
                editorState.clipEditorOpen = true;
                selectedClips = {{trackNewClipTrackId, created.clipId}};
            }
        }
    }

    if(requestDuplicateLane) {
        requestDuplicateLane = false;
        const auto newId = timeline.duplicateLane(scope(timeline), editorState.editorTrackId, editorState.editorClipId,
                                                   pendingDuplicateLaneId);
        if(!newId.empty()) {
            const auto height = editorState.laneEditorHeights.find(pendingDuplicateLaneId);
            if(height != editorState.laneEditorHeights.end()) {
                const float copiedHeight = height->second;
                editorState.laneEditorHeights[newId] = copiedHeight;
            }
            editorState.editorLaneId = newId;
            laneEditors.clearSelection();
        }
        pendingDuplicateLaneId.clear();
    }

    if(requestRemoveLane) {
        requestRemoveLane = false;
        if(auto* clip = timeline.getClip(scope(timeline), editorState.editorTrackId, editorState.editorClipId)) {
            if(clip->lanes.size() <= 1) {
                editorState.collapsedLaneIds.erase(pendingRemoveLaneId);
                editorState.laneEditorHeights.erase(pendingRemoveLaneId);
                timeline.removeClip(scope(timeline), editorState.editorTrackId, editorState.editorClipId);
                editorState.clipEditorOpen = false;
                editorState.editorTrackId.clear();
                editorState.editorClipId.clear();
                editorState.editorLaneId.clear();
            } else {
                editorState.collapsedLaneIds.erase(pendingRemoveLaneId);
                editorState.laneEditorHeights.erase(pendingRemoveLaneId);
                timeline.removeLane(scope(timeline), editorState.editorTrackId, editorState.editorClipId, pendingRemoveLaneId);
                if(editorState.editorLaneId == pendingRemoveLaneId) {
                    if(auto* clip2 = timeline.getClip(scope(timeline), editorState.editorTrackId, editorState.editorClipId)) {
                        if(!clip2->lanes.empty()) editorState.editorLaneId = clip2->lanes.front().id;
                    }
                }
            }
        }
        pendingRemoveLaneId.clear();
    }
    }
}
