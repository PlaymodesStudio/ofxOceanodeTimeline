//
//  ofxOceanodeTimelineControllerRuler.inl
//  ofxOceanodeTimeline
//
//  Jumps, markers and the ruler.
//  Part of ofxOceanodeTimelineController.cpp (it uses that file's includes and
//  helpers), included from it. Not compiled on its own.
//

void ofxOceanodeTimelineController::jumpToBeat(double beat) {
    if(container == nullptr) return;
    auto& timeline = container->getTimelineManager();
    auto transport = timeline.transportFor(scopeRef());
    if(transport == nullptr || transport->hasExternalClock()) return;
    const auto state = transport->getState();
    if(quantizeJumps && state.isPlaying) {
        // Wait for the next bar line; the jump keeps the position within the bar.
        const auto* shownSequence = timeline.findTimeline(scopeRef());
        const double beatsPerBar = std::max(1.0, shownSequence != nullptr ? timeline.beatsPerBarOf(*shownSequence) : timeline.getBeatsPerBar());
        double at = std::ceil(state.beatPosition / beatsPerBar - 1e-9) * beatsPerBar;
        if(at <= state.beatPosition + 1e-6) at += beatsPerBar;
        pendingJump = true;
        pendingJumpTarget = std::max(0.0, beat);
        pendingJumpAt = at;
        pendingJumpLoopCount = state.loopCount;
        return;
    }
    pendingJump = false;
    transport->seekToBeat(std::max(0.0, beat));
}

ofxOceanodeTimelineSequence& ofxOceanodeTimelineController::mirroredTimeline(const ofxOceanodeTimelineManager& timeline,
                                                                            const ofxOceanodeTimelineSequence& inner) const {
    // (ImGui's frame: the one being drawn, also where the app's frame count stands still.)
    const uint64_t frame = static_cast<uint64_t>(ImGui::GetFrameCount());
    if(frame != mirroredTimelinesFrame) { mirroredTimelines.clear(); mirroredTimelinesFrame = frame; }
    const auto found = mirroredTimelines.find(&inner);
    if(found != mirroredTimelines.end()) return found->second;
    return mirroredTimelines.emplace(&inner, timeline.reversedMacroTimeline(inner)).first->second;
}

ofxOceanodeTimelineSequence& ofxOceanodeTimelineController::patternTimeline(const ofxOceanodeTimelineManager& timeline,
                                                                           ofxOceanodeTimelineSequence& inner, int pattern,
                                                                           bool reversed) const {
    if(pattern < 0 || pattern == inner.pattern) return reversed ? mirroredTimeline(timeline, inner) : inner;
    const uint64_t frame = static_cast<uint64_t>(ImGui::GetFrameCount());
    if(frame != patternTimelinesFrame) { patternTimelines.clear(); patternTimelinesFrame = frame; }
    const auto key = std::make_tuple(static_cast<const ofxOceanodeTimelineSequence*>(&inner), pattern, reversed);
    if(const auto found = patternTimelines.find(key); found != patternTimelines.end()) return found->second;
    auto switched = inner;
    switched.switchPattern(pattern);
    for(auto& track : switched.tracks) track.patternClips.clear();   // (only what is shown)
    switched.patternClipGroups.clear();
    if(reversed) switched = timeline.reversedMacroTimeline(switched);
    return patternTimelines.emplace(key, std::move(switched)).first->second;
}

void ofxOceanodeTimelineController::servicePendingJump(ofxOceanodeTimelineManager& timeline) {
    if(!pendingJump) return;
    auto transport = timeline.transportFor(scopeRef());
    if(transport == nullptr || transport->hasExternalClock()) { pendingJump = false; return; }
    const auto state = transport->getState();
    // Stopped since: the jump is dropped, as a click while stopped seeks at once.
    if(!state.isPlaying) { pendingJump = false; return; }
    const bool wrapped = state.loopCount != pendingJumpLoopCount;
    if(!wrapped && state.beatPosition < pendingJumpAt - 1e-6) return;
    // On the bar line: whatever this frame ran past it goes on from the target.
    const double late = wrapped ? 0.0 : std::max(0.0, state.beatPosition - pendingJumpAt);
    pendingJump = false;
    transport->seekToBeat(pendingJumpTarget + late);
}

void ofxOceanodeTimelineController::drawMarkerRenamePopup(ofxOceanodeTimelineManager& timeline) {
    if(requestMarkerRename) {
        ImGui::OpenPopup("Rename Marker");
        requestMarkerRename = false;
    }
    centerNextModal();
    if(!ImGui::BeginPopupModal("Rename Marker", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    if(ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    const bool entered = ImGui::InputText("Name", markerRenameBuffer, sizeof(markerRenameBuffer),
                                          ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
    const bool valid = markerRenameBuffer[0] != '\0';
    ImGui::BeginDisabled(!valid);
    const bool saved = ImGui::Button("Save");
    ImGui::EndDisabled();
    if((entered || saved) && valid) {
        timeline.renameMarker(markerRenameId, markerRenameBuffer);
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if(ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void ofxOceanodeTimelineController::openTrackMarkerPopup(const ofxOceanodeTimelineTrack& track, int uid, const ImVec2& anchor) {
    const auto* marker = ofxOceanodeTimelineManager::findTrackMarker(track, uid);
    if(marker == nullptr) return;
    trackMarkerTrackId = track.id;
    trackMarkerEditUid = uid;
    std::strncpy(trackMarkerTitle, marker->title.c_str(), sizeof(trackMarkerTitle) - 1);
    trackMarkerTitle[sizeof(trackMarkerTitle) - 1] = '\0';
    std::strncpy(trackMarkerDescription, marker->description.c_str(), sizeof(trackMarkerDescription) - 1);
    trackMarkerDescription[sizeof(trackMarkerDescription) - 1] = '\0';
    trackMarkerPopupAnchor = anchor;
    requestTrackMarkerPopup = true;
}

// A Marker Track's marker: its number (what Go To Marker takes), title,
// description, colour and beat, edited in place; or deleted. Its edits are
// one undo step, recorded once the popup closes.
void ofxOceanodeTimelineController::drawTrackMarkerPopup(ofxOceanodeTimelineManager& timeline) {
    constexpr const char* kPopup = "##trackMarkerPopup";
    if(requestTrackMarkerPopup) {
        requestTrackMarkerPopup = false;
        ImGui::OpenPopup(kPopup);
        ImGui::SetNextWindowPos(trackMarkerPopupAnchor, ImGuiCond_Always);
    }
    if(!ImGui::BeginPopup(kPopup, ImGuiWindowFlags_AlwaysAutoResize)) return;
    auto& sequence = scope(timeline);
    const auto* track = timeline.getTrack(static_cast<const ofxOceanodeTimelineSequence&>(sequence), trackMarkerTrackId);
    int index = -1;
    const auto* marker = track == nullptr || !track->isMarkerTrack ? nullptr
        : ofxOceanodeTimelineManager::findTrackMarker(*track, trackMarkerEditUid, &index);
    if(marker == nullptr) {
        // Gone (undone, the timeline changed): nothing left to edit.
        trackMarkerEditUid = -1;
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    const auto& c = marker->color;
    const ImVec2 swatchAt = ImGui::GetCursorScreenPos();
    const float swatchSize = ImGui::GetFontSize();
    ImGui::GetWindowDrawList()->AddRectFilled(swatchAt, ImVec2(swatchAt.x + swatchSize, swatchAt.y + swatchSize),
                                              IM_COL32(c.r, c.g, c.b, 255), 2.0f);
    ImGui::Dummy(ImVec2(swatchSize, swatchSize));
    ImGui::SameLine();
    ImGui::Text("Marker %d", index);
    ImGui::SameLine();
    ImGui::TextDisabled("(Go To Marker %d jumps here)", index);
    if(ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(320.0f);
    if(ImGui::InputText("Title", trackMarkerTitle, sizeof(trackMarkerTitle)))
        timeline.setTrackMarkerText(sequence, trackMarkerTrackId, trackMarkerEditUid, trackMarkerTitle, trackMarkerDescription);
    if(ImGui::InputTextMultiline("Description", trackMarkerDescription, sizeof(trackMarkerDescription),
                                 ImVec2(320.0f, ImGui::GetTextLineHeight() * 5.0f + 8.0f)))
        timeline.setTrackMarkerText(sequence, trackMarkerTrackId, trackMarkerEditUid, trackMarkerTitle, trackMarkerDescription);
    float color[3] = {c.r / 255.0f, c.g / 255.0f, c.b / 255.0f};
    ImGui::SetNextItemWidth(320.0f);
    if(ImGui::ColorEdit3("Color", color))
        timeline.setTrackMarkerColor(sequence, trackMarkerTrackId, trackMarkerEditUid,
                                     ofColor(static_cast<unsigned char>(ofClamp(color[0] * 255.0f, 0.0f, 255.0f)),
                                             static_cast<unsigned char>(ofClamp(color[1] * 255.0f, 0.0f, 255.0f)),
                                             static_cast<unsigned char>(ofClamp(color[2] * 255.0f, 0.0f, 255.0f)), 255));
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("The colour of its section, up to the next marker.");
    // (InputScalar takes no EnterReturnsTrue: the typed beat is kept apart
    // and applied when the field is left or Enter pressed.)
    const ImGuiID beatFieldId = ImGui::GetID("Beat");
    if(ImGui::GetActiveID() != beatFieldId) trackMarkerBeatEdit = marker->beat;
    ImGui::SetNextItemWidth(120.0f);
    ImGui::InputDouble("Beat", &trackMarkerBeatEdit, 0.0, 0.0, "%.3f");
    if(ImGui::IsItemDeactivatedAfterEdit())
        timeline.moveTrackMarker(sequence, trackMarkerTrackId, trackMarkerEditUid, std::max(0.0, trackMarkerBeatEdit));
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Where it is, in timeline beats (Enter to move it).\nMarkers are numbered in time order.");
    ImGui::Separator();
    if(ImGui::Button("Done") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        trackMarkerEditUid = -1;
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if(ImGui::Button("Delete marker")) {
        timeline.removeTrackMarker(sequence, trackMarkerTrackId, trackMarkerEditUid);
        trackMarkerEditUid = -1;
        ImGui::CloseCurrentPopup();
    } else if(trackMarkerSelTrackId == trackMarkerTrackId && trackMarkerSelection.size() > 1 &&
              trackMarkerSelection.count(trackMarkerEditUid) > 0) {
        // Opened on one of several selected markers: all of them at once.
        // (Removed at the deferred edit point, as Delete's.)
        ImGui::SameLine();
        if(ImGui::Button(("Delete " + ofToString(trackMarkerSelection.size()) + " selected").c_str())) {
            trackMarkerRemoveTrackId = trackMarkerSelTrackId;
            trackMarkerRemoveUids.assign(trackMarkerSelection.begin(), trackMarkerSelection.end());
            trackMarkerEditUid = -1;
            ImGui::CloseCurrentPopup();
        }
    }
    ImGui::EndPopup();
}

void ofxOceanodeTimelineController::drawRuler(ofxOceanodeTimelineManager& timeline, float labelWidth,
                                              float timelineWidth, double endBeat,
                                              double beatPosition, float bpm) {
    const bool editLocked = timeline.isEditLocked(); // markers are read-only; seeking and the loop are not
    const auto& viewState = timeline.getViewState();
    const float pixelsPerSecond = viewState.pixelsPerSecond;
    const float timelineScrollX = viewState.scrollX;
    const float width = labelWidth + timelineWidth;
    ImGui::SetNextItemAllowOverlap(); // the tempo-lane toggle sits on top of it
    ImGui::InvisibleButton("##timelineRuler", ImVec2(width, rulerHeight()));
    const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(min, max, IM_COL32(35, 35, 35, 255));
    const float rulerDividerY = min.y + rulerRowHeight();
    dl->AddLine(ImVec2(min.x, rulerDividerY), ImVec2(max.x, rulerDividerY), IM_COL32(80, 80, 80, 180));
    dl->AddText(ImVec2(min.x + 7, min.y + kRulerRowGap), IM_COL32(165, 165, 165, 255), "SECONDS");
    dl->AddText(ImVec2(min.x + 7, rulerDividerY + kRulerRowGap), IM_COL32(220, 220, 220, 255), "BEATS");
    const float zoneLeft = min.x + labelWidth;
    const ImVec2 laneMin(zoneLeft - timelineScrollX, min.y);
    dl->PushClipRect(ImVec2(zoneLeft, min.y), ImVec2(max.x, max.y), true);
    const double grid = displayGridBeats();
    const double beatsPerBar = std::max(1.0, timeline.beatsPerBarOf(scope(timeline)));
    const float barSpacingPixels = beatToPixels(timeline, beatsPerBar, bpm);
    int barLabelStep = 1;
    while(barSpacingPixels * barLabelStep < 38.0f) barLabelStep *= 2;
    // Only the lines that are on screen.
    const double visibleFromBeat = pixelsToBeat(timeline, timelineScrollX, bpm, endBeat);
    const double visibleToBeat = std::min(endBeat, pixelsToBeat(timeline, timelineScrollX + timelineWidth, bpm, endBeat) + grid);
    const int firstGridLine = std::max(0, static_cast<int>(std::floor(visibleFromBeat / grid)));
    const int gridLines = static_cast<int>(std::ceil(visibleToBeat / grid));
    for(int i = firstGridLine; i <= gridLines; ++i) {
        const double beat = i * grid;
        const float x = laneMin.x + beatToPixels(timeline, beat, bpm);
        const bool bar = std::fmod(beat, beatsPerBar) < 0.001;
        const bool quarter = std::fmod(beat, 1.0) < 0.001;
        if(bar || quarter || beatToPixels(timeline, beat + grid, bpm) - beatToPixels(timeline, beat, bpm) >= 4.0f)
            dl->AddLine(ImVec2(x, rulerDividerY), ImVec2(x, max.y), bar ? kBar : quarter ? IM_COL32(76, 76, 76, 165) : kGrid, bar ? 1.5f : 1.0f);
        const int barNumber = static_cast<int>(std::round(beat / beatsPerBar));
        if(bar && barNumber % barLabelStep == 0) {
            char beatLabel[16];
            std::snprintf(beatLabel, sizeof(beatLabel), "%d", barNumber + 1);
            dl->AddText(ImVec2(x + 5, rulerDividerY + kRulerRowGap), IM_COL32(235, 235, 235, 255), beatLabel);
        }
    }

    const int totalSeconds = static_cast<int>(std::floor(timeline.beatToSeconds(endBeat, bpm)));
    // Clock labels, no unit: 5, 1:01, 1:23:44.
    auto clockLabel = [](char* text, size_t size, int second) {
        const int hours = second / 3600, minutes = second / 60 % 60, seconds = second % 60;
        if(hours > 0) std::snprintf(text, size, "%d:%02d:%02d", hours, minutes, seconds);
        else if(minutes > 0) std::snprintf(text, size, "%d:%02d", minutes, seconds);
        else std::snprintf(text, size, "%d", seconds);
    };
    // Tick every second (fewer when zoomed far out); label every Nth tick so
    // labels stay apart (38 px, or the timeline's widest label) and don't
    // shift while scrolling.
    char widestLabel[20];
    clockLabel(widestLabel, sizeof(widestLabel), totalSeconds);
    const double labelSpacing = std::max(38.0f, ImGui::CalcTextSize(widestLabel).x + 12.0f);
    const int secondsStep = std::max(1, static_cast<int>(std::ceil(3.0 / std::max(0.001f, pixelsPerSecond))));
    const int labelEvery = std::max(1, static_cast<int>(std::ceil(labelSpacing / std::max(0.001f, pixelsPerSecond * secondsStep))));
    const int firstSecond = std::max(0, static_cast<int>(std::floor(timelineScrollX / std::max(0.001f, pixelsPerSecond))) / secondsStep * secondsStep);
    const int lastSecond = std::min(totalSeconds, static_cast<int>(std::ceil((timelineScrollX + timelineWidth) / std::max(0.001f, pixelsPerSecond))) + secondsStep);
    for(int second = firstSecond; second <= lastSecond; second += secondsStep) {
        const float x = laneMin.x + second * pixelsPerSecond;
        dl->AddLine(ImVec2(x, min.y), ImVec2(x, rulerDividerY), IM_COL32(90, 90, 100, 145), 1.0f);
        if((second / secondsStep) % labelEvery == 0) {
            char secondsLabel[20];
            clockLabel(secondsLabel, sizeof(secondsLabel), second);
            dl->AddText(ImVec2(x + 4.0f, min.y + kRulerRowGap), IM_COL32(175, 175, 185, 255), secondsLabel);
        }
    }

    // Every timeline has its loop and seeking here: the global transport's
    // for one linked to it, its own otherwise (a dependent one's preview).
    // Markers stay the root canvas's default timeline's.
    double loopStartBeat = 0.0, loopEndBeat = 0.0;
    const bool loopEnabled = shownLoop(timeline, loopStartBeat, loopEndBeat);
    if(loopEnabled) {
        const float loopX1 = laneMin.x + beatToPixels(timeline, loopStartBeat, bpm);
        const float loopX2 = laneMin.x + beatToPixels(timeline, loopEndBeat, bpm);
        dl->AddRectFilled(ImVec2(loopX1, min.y), ImVec2(loopX2, max.y), IM_COL32(95, 105, 220, 48));
        dl->AddRectFilled(ImVec2(loopX1 - 3.0f, min.y), ImVec2(loopX1 + 3.0f, max.y), IM_COL32(150, 165, 255, 230));
        dl->AddRectFilled(ImVec2(loopX2 - 3.0f, min.y), ImVec2(loopX2 + 3.0f, max.y), IM_COL32(150, 165, 255, 230));
    }
    // Markers: a flag filling the seconds strip, with a line down through
    // the ruler. Click jumps there, drag moves it, double-click renames,
    // right-click for the menu.
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    std::string hoveredMarkerId;
    // Markers are the global transport's: shown on a timeline following it.
    for(const auto& marker : timeline.getMarkers()) {
        if(shownOwnsTransport(timeline)) break;
        const float x = laneMin.x + beatToPixels(timeline, marker.beat, bpm);
        if(x < zoneLeft - 200.0f || x > max.x) continue;
        const ImVec2 textSize = ImGui::CalcTextSize(marker.name.c_str());
        const ImVec2 flagMin(x, min.y + 1.0f), flagMax(x + textSize.x + 8.0f, rulerDividerY - 1.0f);
        const bool flagHovered = ImGui::IsItemHovered() && hoverRect(ImVec2(x - 3.0f, flagMin.y), flagMax) && mouse.x >= zoneLeft;
        if(flagHovered) hoveredMarkerId = marker.id;
        const bool active = flagHovered || markerDragId == marker.id;
        dl->AddLine(ImVec2(x, flagMin.y), ImVec2(x, max.y), IM_COL32(255, 196, 64, active ? 255 : 200), 1.5f);
        dl->AddRectFilled(flagMin, flagMax, active ? IM_COL32(255, 206, 90, 255) : IM_COL32(230, 170, 50, 225), 2.0f);
        dl->AddText(ImVec2(x + 4.0f, min.y + kRulerRowGap), IM_COL32(30, 20, 0, 255), marker.name.c_str());
    }
    const float px = laneMin.x + beatToPixels(timeline, beatPosition, bpm);
    if(px >= zoneLeft && px <= max.x) dl->AddLine(ImVec2(px, min.y), ImVec2(px, max.y), kPlayhead, 2.5f);
    dl->PopClipRect();

    const bool rulerHovered = ImGui::IsItemHovered();
    const bool hovered = rulerHovered && mouse.x >= zoneLeft;
    // The loop's in point right at the left border (beat 0, the view at its
    // start) is grabbed from either side of it, like anywhere else: also
    // from the last pixels of the left column.
    constexpr float kLoopPointReach = 7.0f;
    const float loopInX = laneMin.x + beatToPixels(timeline, loopStartBeat, bpm);
    const bool loopInAtBorder = loopEnabled && rulerHovered && mouse.x < zoneLeft && mouse.x >= zoneLeft - kLoopPointReach &&
                                loopInX >= zoneLeft && std::abs(mouse.x - loopInX) <= kLoopPointReach;
    const double rawMouseBeat = ofClamp(
        pixelsToBeat(timeline, mouse.x - laneMin.x, bpm, endBeat), 0.0, endBeat);
    const double mouseBeat = snapBeat(rawMouseBeat);
    if(hovered && !shownOwnsTransport(timeline) && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        markerMenuId = hoveredMarkerId;
        markerMenuBeat = mouseBeat;
        ImGui::OpenPopup("##rulerMarkerMenu");
    }
    if(ImGui::BeginPopup("##rulerMarkerMenu")) {
        const auto* marker = markerMenuId.empty() ? nullptr : timeline.getMarker(markerMenuId);
        if(marker != nullptr) {
            ImGui::TextUnformatted(marker->name.c_str());
            contextMenuSection("Marker");
            if(ImGui::MenuItem("Jump here")) jumpToBeat(marker->beat);
            if(ImGui::MenuItem("Rename...", nullptr, false, !editLocked)) {
                markerRenameId = marker->id;
                std::strncpy(markerRenameBuffer, marker->name.c_str(), sizeof(markerRenameBuffer) - 1);
                markerRenameBuffer[sizeof(markerRenameBuffer) - 1] = '\0';
                requestMarkerRename = true;
            }
        } else {
            ImGui::TextUnformatted("Ruler");
            contextMenuSection("Markers");
            if(ImGui::MenuItem("Add marker here", nullptr, false, !editLocked)) timeline.addMarker(markerMenuBeat);
            if(ImGui::MenuItem("Add marker at playhead", "M", false, !editLocked)) timeline.addMarker(snapBeat(beatPosition));
        }
        contextMenuSection("Playback");
        ImGui::MenuItem("Wait for the next bar to jump", nullptr, &quantizeJumps);
        if(marker != nullptr) {
            contextMenuSection("Remove");
            if(ImGui::MenuItem("Delete marker", nullptr, false, !editLocked)) timeline.removeMarker(markerMenuId);
        }
        ImGui::EndPopup();
    }
    if(!editLocked && !hoveredMarkerId.empty() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        if(const auto* marker = timeline.getMarker(hoveredMarkerId)) {
            markerRenameId = marker->id;
            std::strncpy(markerRenameBuffer, marker->name.c_str(), sizeof(markerRenameBuffer) - 1);
            markerRenameBuffer[sizeof(markerRenameBuffer) - 1] = '\0';
            requestMarkerRename = true;
        }
        markerDragId.clear();
    } else if(!hoveredMarkerId.empty() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        markerDragId = hoveredMarkerId;
        markerDragStartX = mouse.x;
        markerDragMoved = false;
    } else if(hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        const double loopLength = timeline.beatsPerBarOf(scope(timeline));
        const double loopStart = snapBeat(std::max(0.0, mouseBeat - loopLength * 0.5));
        setShownLoop(timeline, loopStart, loopStart + loopLength);
        loopDragMode = LoopDragMode::None;
    } else if(loopInAtBorder && markerDragId.empty() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        loopDragMode = LoopDragMode::Start;
    } else if(hovered && markerDragId.empty() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        const float loopStartX = laneMin.x + beatToPixels(timeline, loopStartBeat, bpm);
        const float loopEndX = laneMin.x + beatToPixels(timeline, loopEndBeat, bpm);
        if(loopEnabled && std::abs(mouse.x - loopStartX) <= kLoopPointReach) {
            loopDragMode = LoopDragMode::Start;
        } else if(loopEnabled && std::abs(mouse.x - loopEndX) <= kLoopPointReach) {
            loopDragMode = LoopDragMode::End;
        } else if(loopEnabled && ImGui::GetIO().KeyShift &&
                  mouseBeat > loopStartBeat && mouseBeat < loopEndBeat) {
            loopDragMode = LoopDragMode::Move;
            loopDragAnchorBeat = mouseBeat;
            loopDragStartBeat = loopStartBeat;
            loopDragEndBeat = loopEndBeat;
        } else if(container->getTransport() != nullptr) {
            loopDragMode = LoopDragMode::Scrub;
            seekShownTimeline(timeline, mouseBeat);
        }
    }
    if(loopDragMode != LoopDragMode::None && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        if(loopDragMode == LoopDragMode::Scrub) {
            if(container->getTransport() != nullptr) seekShownTimeline(timeline, mouseBeat);
        } else if(loopDragMode == LoopDragMode::Start) {
            setShownLoop(timeline, std::min(mouseBeat, loopEndBeat - 1.0 / kPPQ), loopEndBeat);
        } else if(loopDragMode == LoopDragMode::End) {
            setShownLoop(timeline, loopStartBeat, std::max(mouseBeat, loopStartBeat + 1.0 / kPPQ));
        } else if(loopDragMode == LoopDragMode::Move) {
            const double length = loopDragEndBeat - loopDragStartBeat;
            const double start = std::max(0.0, loopDragStartBeat + mouseBeat - loopDragAnchorBeat);
            setShownLoop(timeline, start, start + length);
        }
    }
    if(ImGui::IsMouseReleased(ImGuiMouseButton_Left)) loopDragMode = LoopDragMode::None;
    if(!markerDragId.empty()) {
        if(ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            // (Locked: a marker is not moved, a click on it still jumps there.)
            if(!editLocked && std::abs(mouse.x - markerDragStartX) >= std::max(3.0f, ImGui::GetIO().MouseDragThreshold)) markerDragMoved = true;
            if(markerDragMoved) {
                timeline.moveMarker(markerDragId, mouseBeat);
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            }
        } else {
            // A click (no drag) on a marker jumps there.
            if(!markerDragMoved) {
                if(const auto* marker = timeline.getMarker(markerDragId)) jumpToBeat(marker->beat);
            }
            markerDragId.clear();
        }
    }

}
