//
//  ofxOceanodeTimelineControllerDialogue.inl
//  ofxOceanodeTimeline
//
//  The network of who plays when, made visible (part of
//  ofxOceanodeTimelineController.cpp):
//
//  - The Dialogue row, under the Harmony track: the Turns regions (who has
//    the floor, step by step, as the pass on show drew it) and, under them,
//    a thin row per track with notes, filled where the track sounds in this
//    pass. Everything a pass decides is in it: turns, phrases, chances and
//    what the tracks take from each other.
//    Above them, a thin band: the Density curve (0 at the bottom, 2 at the
//    top, a faint line at 1), drawn with double clicks and drags.
//  - The Dialogue panel's Density section: the one control that thins or
//    fills the whole piece, what it acts on and which tracks it leaves alone.
//  - The Dialogue matrix, a window: tracks by tracks. A cell is how the
//    row's track treats the column's (avoids, follows, answers), set with a
//    click, and its shade is how often the two really sound together over
//    passes to come.
//

namespace {
// (The tracks of the dialogue: Piano Rolls, Drum Grids, and Wave tracks with clips.)
bool dialogueTrackHasNotes(const ofxOceanodeTimelineTrack& track) {
    if(track.isWaveTrack) return !track.clips.empty();
    return std::any_of(track.clips.begin(), track.clips.end(), [](const auto& clip) {
        return std::any_of(clip.lanes.begin(), clip.lanes.end(), [](const auto& lane) { return ofxOceanodeTimelineLaneUsesNoteRoles(lane.type); });
    });
}
ImU32 dialogueTrackColor(const ofxOceanodeTimelineTrack& track, int alpha) {
    return IM_COL32(track.color.r, track.color.g, track.color.b, alpha);
}
}

void ofxOceanodeTimelineController::drawDialogueRow(ofxOceanodeTimelineManager& timeline, const ofxOceanodeTimelineEditorView& view,
                                                    float contentWidth, double playheadBeat) {
    auto& sequence = scope(timeline);
    const float scale = ImGui::GetFontSize() / 13.0f;
    std::vector<const ofxOceanodeTimelineTrack*> tracks;
    for(const auto& track : sequence.tracks) if(dialogueTrackHasNotes(track)) tracks.push_back(&track);
    const float turnsHeight = ImGui::GetFrameHeight() * 1.25f, ribbonRow = std::max(4.0f, 5.0f * scale);
    const float ribbonHeight = static_cast<float>(tracks.size()) * ribbonRow;
    const float densityHeight = ImGui::GetFrameHeight() * 1.2f;   // (the Density curve's band, above the Turns)
    const float height = densityHeight + 3.0f * scale + turnsHeight + ribbonHeight + 8.0f * scale;
    ImGui::Dummy(ImVec2(contentWidth, height));
    const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    const float zoneLeft = min.x + ofxOceanodeTimelineLaneEditorUi::kLabelWidth;
    const float scrollX = timeline.getViewState().scrollX;
    const double bar = std::max(1.0 / 24.0, timeline.beatsPerBarOf(sequence));
    auto xOf = [&](double beat) { return zoneLeft - scrollX + view.beatToPixels(beat); };
    auto beatOf = [&](float x) { return std::max(0.0, view.pixelsToBeat(x - (zoneLeft - scrollX))); };
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(min, max, IM_COL32(24, 26, 30, 255));
    dl->AddRectFilled(min, ImVec2(zoneLeft, max.y), IM_COL32(70, 120, 150, 70));
    dl->AddLine(ImVec2(zoneLeft - 1.0f, min.y), ImVec2(zoneLeft - 1.0f, max.y), IM_COL32(110, 180, 220, 190));
    const float densityTop = min.y + 2.0f * scale;
    const float turnsTop = densityTop + densityHeight + 3.0f * scale, ribbonTop = turnsTop + turnsHeight + 3.0f * scale;

    // ---- The left column: the density at the playhead, its name, a new region, the matrix.
    ImGui::PushClipRect(min, ImVec2(zoneLeft, max.y), true);
    {
        const auto& density = sequence.turns.density;
        char text[48];
        std::snprintf(text, sizeof(text), "Density %.2f", density.at(playheadBeat));
        dl->AddText(ImVec2(min.x + 4.0f, densityTop + (densityHeight - ImGui::GetFontSize()) * 0.5f),
                    density.neutral() ? IM_COL32(150, 156, 164, 200) : IM_COL32(235, 200, 110, 255), text);
    }
    ImGui::SetCursorScreenPos(ImVec2(min.x + 4.0f, turnsTop));
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Dialogue");
    ImGui::SameLine(0.0f, 6.0f * scale);
    if(ImGui::SmallButton("+ Turns")) {
        const double start = std::floor(playheadBeat / bar + 1e-9) * bar;
        timeline.beginTimelineEdit(sequence);
        const auto id = timeline.addTurn(sequence, start, 4.0 * bar);
        // (every track with notes at an even weight: a region to start from)
        for(auto& turn : sequence.turns.regions)
            if(turn.id == id) {
                auto filled = turn;
                filled.stepBeats = bar;
                for(const auto* track : tracks) filled.weights.emplace_back(track->id, std::vector<float>{1.0f});
                timeline.setTurn(sequence, filled);
                break;
            }
        dialogueTurnEdited = id;
        dialogueSelected = true; selectedTracks.clear(); selectedClips.clear();
    }
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("A Turns region at the playhead: the tracks in it draw lots for the floor at every step.\nThe winners play; the other tracks it lists start no note. Right-click a region to set it up.");
    ImGui::SameLine(0.0f, 4.0f * scale);
    if(ImGui::SmallButton("Matrix")) { dialogueSelected = true; selectedTracks.clear(); selectedClips.clear(); channelPanelOpen = true; }
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("The network as a grid: which track avoids, follows or answers which,\nand how often each pair really sounds together.");
    // The ribbon's names, as small as its rows allow.
    if(ribbonRow >= 9.0f)
        for(size_t n = 0; n < tracks.size(); ++n)
            dl->AddText(ImVec2(min.x + 6.0f, ribbonTop + ribbonRow * static_cast<float>(n) - 2.0f), dialogueTrackColor(*tracks[n], 220), tracks[n]->name.c_str());
    ImGui::PopClipRect();

    dl->PushClipRect(ImVec2(zoneLeft, min.y), max, true);
    const float visibleLeft = zoneLeft, visibleRight = max.x;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    // ---- The Density curve: 0 at the bottom of its band, 2 at the top, a faint line at 1 (as written).
    {
        const auto& density = sequence.turns.density;
        const float bandBottom = densityTop + densityHeight;
        auto yOf = [&](float value) { return bandBottom - ofClamp(value, 0.0f, 2.0f) * 0.5f * densityHeight; };
        auto valueOf = [&](float y) { return ofClamp((bandBottom - y) / densityHeight * 2.0f, 0.0f, 2.0f); };
        dl->AddRectFilled(ImVec2(visibleLeft, densityTop), ImVec2(visibleRight, bandBottom), IM_COL32(32, 34, 40, 255));
        dl->AddLine(ImVec2(visibleLeft, yOf(1.0f)), ImVec2(visibleRight, yOf(1.0f)), IM_COL32(255, 255, 255, 38));
        const bool bandHoveredForSilence = ImGui::IsWindowHovered() && mouse.x >= zoneLeft && mouse.x <= max.x && mouse.y >= densityTop && mouse.y <= bandBottom;
        const char* silenceTip = nullptr;
        // Silence windows, behind the curve: filled where one happens in the pass on show, a faint outline where not.
        if(const auto& silence = sequence.turns.silence; silence.on()) {
            int64_t window = 0;
            silence.windowAt(beatOf(visibleLeft), window);
            for(int drawn = 0; drawn < 2048; ++drawn, ++window) {
                const float wx1 = xOf(silence.downbeat(window) - silence.span()), wx2 = xOf(silence.downbeat(window));
                if(wx1 > visibleRight) break;
                if(wx2 < visibleLeft || silence.downbeat(window) <= 0.0) continue;
                const bool happens = timeline.silenceInPass(sequence, window);
                if(happens) dl->AddRectFilled(ImVec2(wx1, densityTop + 1.0f), ImVec2(wx2, bandBottom - 1.0f), IM_COL32(120, 170, 230, 120), 2.0f);
                dl->AddRect(ImVec2(wx1, densityTop + 1.0f), ImVec2(wx2, bandBottom - 1.0f), IM_COL32(120, 170, 230, happens ? 230 : 70), 2.0f);
                if(bandHoveredForSilence && mouse.x >= wx1 && mouse.x <= wx2)
                    silenceTip = happens ? "Silence: nothing new starts here in this pass (what already sounds rings on)."
                                         : "A Silence window that does not happen in this pass.";
            }
        }
        const ImU32 ink = IM_COL32(235, 200, 110, 255), faint = IM_COL32(235, 200, 110, 110);
        const float scaleBy = density.amount * density.live;
        // What plays (the curve times Amount and the Density router), then the curve as drawn where they differ.
        auto line = [&](float by, ImU32 color, float thickness) {
            if(density.points.empty()) { dl->AddLine(ImVec2(visibleLeft, yOf(by)), ImVec2(visibleRight, yOf(by)), color, thickness); return; }
            dl->AddLine(ImVec2(visibleLeft, yOf(density.points.front().second * by)), ImVec2(xOf(density.points.front().first), yOf(density.points.front().second * by)), color, thickness);
            for(size_t n = 0; n + 1 < density.points.size(); ++n)
                dl->AddLine(ImVec2(xOf(density.points[n].first), yOf(density.points[n].second * by)),
                            ImVec2(xOf(density.points[n + 1].first), yOf(density.points[n + 1].second * by)), color, thickness);
            dl->AddLine(ImVec2(xOf(density.points.back().first), yOf(density.points.back().second * by)), ImVec2(visibleRight, yOf(density.points.back().second * by)), color, thickness);
        };
        if(scaleBy != 1.0f || density.points.empty()) line(scaleBy, density.points.empty() && scaleBy == 1.0f ? faint : ink, 1.5f);
        if(!density.points.empty()) line(1.0f, scaleBy != 1.0f ? faint : ink, scaleBy != 1.0f ? 1.0f : 1.5f);
        // Its points: double-click the band for a new one, drag one (Alt: off the grid), right-click one to delete it.
        const bool bandHovered = ImGui::IsWindowHovered() && mouse.x >= zoneLeft && mouse.x <= max.x && mouse.y >= densityTop && mouse.y <= bandBottom;
        const float grab = 6.0f * scale;
        int hoveredPoint = -1;
        for(size_t n = 0; n < density.points.size(); ++n) {
            const ImVec2 at(xOf(density.points[n].first), yOf(density.points[n].second));
            const bool over = bandHovered && dialogueDensityDragPoint < 0 && std::abs(mouse.x - at.x) <= grab && std::abs(mouse.y - at.y) <= grab;
            if(over && hoveredPoint < 0) hoveredPoint = static_cast<int>(n);
            const bool lit = hoveredPoint == static_cast<int>(n) || dialogueDensityDragPoint == static_cast<int>(n);
            dl->AddCircleFilled(at, (lit ? 4.5f : 3.5f) * scale, lit ? IM_COL32(255, 255, 255, 255) : ink);
        }
        const double snap = std::max(1.0 / 4.0, effectiveRulerSnapBeats > 0.0 ? effectiveRulerSnapBeats : 1.0);
        const bool freeHand = ImGui::GetIO().KeyAlt;
        auto snapped = [&](double beat) { return freeHand ? beat : std::round(beat / snap) * snap; };
        // (a value close to 1 lands on it)
        auto settled = [&](float value) { return !freeHand && std::abs(value - 1.0f) < 0.06f ? 1.0f : value; };
        if(dialogueDensityDragPoint >= 0) {
            if(!ImGui::IsMouseDown(ImGuiMouseButton_Left) || dialogueDensityDragPoint >= static_cast<int>(density.points.size())) dialogueDensityDragPoint = -1;
            else {
                auto edited = density;
                const size_t n = static_cast<size_t>(dialogueDensityDragPoint);
                // (between its neighbours: the points keep their order)
                const double low = n > 0 ? edited.points[n - 1].first : 0.0;
                const double high = n + 1 < edited.points.size() ? edited.points[n + 1].first : std::numeric_limits<double>::max();
                edited.points[n].first = std::max(low, std::min(high, snapped(beatOf(mouse.x))));
                edited.points[n].second = settled(valueOf(mouse.y));
                if(edited.points[n] != density.points[n]) timeline.setDensity(sequence, edited);
                ImGui::SetTooltip("Beat %.2f: density %.2f", sequence.turns.density.points[n].first, sequence.turns.density.points[n].second);
            }
        } else if(hoveredPoint >= 0) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            ImGui::SetTooltip("Beat %.2f: density %.2f\nDrag to move (Alt: off the grid), right-click to delete.",
                              density.points[static_cast<size_t>(hoveredPoint)].first, density.points[static_cast<size_t>(hoveredPoint)].second);
            if(ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
                auto edited = density;
                edited.points.erase(edited.points.begin() + hoveredPoint);
                timeline.beginTimelineEdit(sequence);
                timeline.setDensity(sequence, edited);
            } else if(ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                dialogueDensityDragPoint = hoveredPoint;
                timeline.beginTimelineEdit(sequence);
            }
        } else if(bandHovered) {
            if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                auto edited = density;
                edited.points.emplace_back(snapped(beatOf(mouse.x)), settled(valueOf(mouse.y)));
                timeline.beginTimelineEdit(sequence);
                timeline.setDensity(sequence, edited);
            } else if(silenceTip != nullptr) ImGui::SetTooltip("%s", silenceTip);
            else if(density.points.empty())
                ImGui::SetTooltip("The Density curve: double-click to add a point.\n1 (the line) plays the piece as written, lower thins it, higher fills it.");
        }
    }
    // ---- Turns regions: who has the floor at each step of the pass on show.
    std::string hoveredTurn;
    const bool rowHovered = ImGui::IsWindowHovered() && mouse.x >= zoneLeft && mouse.x <= max.x && mouse.y >= turnsTop && mouse.y <= turnsTop + turnsHeight;
    for(const auto& turn : sequence.turns.regions) {
        const float x1 = xOf(turn.startBeat), x2 = xOf(turn.startBeat + turn.durationBeats);
        if(x2 < visibleLeft || x1 > visibleRight) continue;
        dl->AddRectFilled(ImVec2(x1, turnsTop), ImVec2(x2, turnsTop + turnsHeight), IM_COL32(40, 46, 54, 255), 2.0f);
        const double step = std::max(0.25, turn.stepBeats);   // (with Hold, the steps that keep a draw show the same winners)
        int steps = 0;
        for(double at = turn.startBeat; at < turn.startBeat + turn.durationBeats - 1e-9 && steps < 4096; at += step, ++steps) {
            const float sx1 = xOf(at), sx2 = xOf(std::min(at + step, turn.startBeat + turn.durationBeats));
            if(sx2 < visibleLeft || sx1 > visibleRight) continue;
            const auto winners = timeline.turnWinners(sequence, turn, at + 1e-6);
            if(winners.empty()) {   // (nobody is held back there)
                dl->AddRectFilled(ImVec2(sx1 + 1.0f, turnsTop + 2.0f), ImVec2(sx2 - 1.0f, turnsTop + turnsHeight - 2.0f), IM_COL32(120, 120, 126, 60));
                continue;
            }
            const float band = (turnsHeight - 4.0f) / static_cast<float>(winners.size());
            for(size_t w = 0; w < winners.size(); ++w) {
                const auto* track = timeline.getTrack(sequence, winners[w]);
                if(track == nullptr) continue;
                const float y1 = turnsTop + 2.0f + band * static_cast<float>(w);
                dl->AddRectFilled(ImVec2(sx1 + 1.0f, y1), ImVec2(sx2 - 1.0f, y1 + band - 1.0f), dialogueTrackColor(*track, 215), 1.5f);
                if(sx2 - sx1 > ImGui::CalcTextSize(track->name.c_str()).x + 8.0f && band >= ImGui::GetFontSize())
                    dl->AddText(ImVec2(sx1 + 4.0f, y1 + (band - ImGui::GetFontSize()) * 0.5f), IM_COL32(15, 15, 18, 255), track->name.c_str());
            }
        }
        const bool over = rowHovered && mouse.x >= x1 && mouse.x <= x2;
        dl->AddRect(ImVec2(x1, turnsTop), ImVec2(x2, turnsTop + turnsHeight), over ? IM_COL32(255, 255, 255, 200) : IM_COL32(110, 180, 220, 150), 2.0f);
        if(over) hoveredTurn = turn.id;
    }
    // Drag a region to move it, its right edge to make it longer or shorter; right-click (or a double click) sets it up.
    if(!hoveredTurn.empty() && dialogueDragTurn.empty()) {
        const auto found = std::find_if(sequence.turns.regions.begin(), sequence.turns.regions.end(), [&](const auto& t) { return t.id == hoveredTurn; });
        const bool edge = found != sequence.turns.regions.end() && mouse.x > xOf(found->startBeat + found->durationBeats) - 6.0f * scale;
        ImGui::SetMouseCursor(edge ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_Hand);
        if(ImGui::IsMouseClicked(ImGuiMouseButton_Right) || ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) { dialogueTurnEdited = hoveredTurn; channelPanelOpen = true; }
        else if(ImGui::IsMouseClicked(ImGuiMouseButton_Left) && found != sequence.turns.regions.end()) {
            dialogueTurnEdited = hoveredTurn;   // (its settings show in the panel below)
            dialogueDragTurn = hoveredTurn;
            dialogueDragResizes = edge;
            dialogueDragOffset = beatOf(mouse.x) - found->startBeat;
            timeline.beginTimelineEdit(sequence);
            harmonyRowClicked = true;   // (the track selection stays)
        }
    }
    if(!dialogueDragTurn.empty()) {
        const auto found = std::find_if(sequence.turns.regions.begin(), sequence.turns.regions.end(), [&](const auto& t) { return t.id == dialogueDragTurn; });
        if(!ImGui::IsMouseDown(ImGuiMouseButton_Left) || found == sequence.turns.regions.end()) dialogueDragTurn.clear();
        else {
            auto moved = *found;
            const double snap = std::max(1.0 / 4.0, effectiveRulerSnapBeats > 0.0 ? effectiveRulerSnapBeats : 1.0);
            auto snapped = [&](double beat) { return std::round(beat / snap) * snap; };
            if(dialogueDragResizes) moved.durationBeats = std::max(snap, snapped(beatOf(mouse.x)) - moved.startBeat);
            else moved.startBeat = std::max(0.0, snapped(beatOf(mouse.x) - dialogueDragOffset));
            if(moved.startBeat != found->startBeat || moved.durationBeats != found->durationBeats) timeline.setTurn(sequence, moved);
        }
    }

    // ---- Who plays: a row per track, filled where it sounds in this pass.
    for(size_t n = 0; n < tracks.size(); ++n) {
        const auto& track = *tracks[n];
        const float y1 = ribbonTop + ribbonRow * static_cast<float>(n), y2 = y1 + ribbonRow - 1.0f;
        dl->AddRectFilled(ImVec2(visibleLeft, y1), ImVec2(visibleRight, y2), IM_COL32(255, 255, 255, n % 2 == 0 ? 6 : 0));
        for(const auto& clip : track.clips) {
            const float cx1 = xOf(clip.startBeat), cx2 = xOf(clip.startBeat + clip.durationBeats);
            if(cx2 < visibleLeft || cx1 > visibleRight || clip.muted) continue;
            const int repeats = clip.repeatContent ? std::max(1, static_cast<int>(std::ceil(clip.durationBeats / std::max(1e-6, ofxOceanodeTimelineClipTime::cycleDuration(clip))))) : 1;
            // (a Wave clip: the whole of it, where it plays in this pass)
            if(track.isWaveTrack) {
                if(timeline.clipPlaysInPass(sequence, track, clip))
                    dl->AddRectFilled(ImVec2(std::max(cx1, visibleLeft), y1), ImVec2(std::min(cx2, visibleRight), y2), dialogueTrackColor(track, 235));
                continue;
            }
            for(const auto& lane : clip.lanes) {
                // (a Drum Grid: each hit that plays, for the span it occupies)
                if(lane.type == ofxOceanodeTimelineLaneType::DrumGrid)
                    for(int repeat = 0; repeat < std::min(repeats, 256); ++repeat)
                        for(const auto& hit : timeline.drumPassHits(sequence, track, clip, lane, repeat)) {
                            if(!hit.sounds) continue;
                            const float nx1 = std::max(cx1, xOf(ofxOceanodeTimelineClipTime::sourceToTimelineBeat(clip, hit.start, repeat)));
                            const float nx2 = std::min(cx2, xOf(ofxOceanodeTimelineClipTime::sourceToTimelineBeat(clip, hit.start + hit.length, repeat)));
                            if(nx2 < visibleLeft || nx1 > visibleRight || nx1 >= cx2) continue;
                            dl->AddRectFilled(ImVec2(nx1, y1), ImVec2(std::max(nx2, nx1 + 1.5f), y2), dialogueTrackColor(track, 235));
                        }
                if(lane.type != ofxOceanodeTimelineLaneType::PianoRoll) continue;
                for(int repeat = 0; repeat < std::min(repeats, 256); ++repeat)
                    for(const auto& played : timeline.pianoPassNotes(sequence, track, clip, lane, repeat)) {
                        if(!played.sounds || played.note.slide) continue;
                        const float nx1 = std::max(cx1, xOf(ofxOceanodeTimelineClipTime::sourceToTimelineBeat(clip, played.note.startBeat, repeat)));
                        const float nx2 = std::min(cx2, xOf(ofxOceanodeTimelineClipTime::sourceToTimelineBeat(clip, played.note.startBeat + played.note.durationBeats, repeat)));
                        if(nx2 < visibleLeft || nx1 > visibleRight) continue;
                        dl->AddRectFilled(ImVec2(nx1, y1), ImVec2(std::max(nx2, nx1 + 1.5f), y2), dialogueTrackColor(track, played.swells ? 235 : 110));
                    }
            }
        }
    }
    // The playhead.
    const float px = xOf(playheadBeat);
    if(px >= visibleLeft && px <= visibleRight) dl->AddLine(ImVec2(px, min.y), ImVec2(px, max.y), IM_COL32(255, 255, 255, 160));
    dl->PopClipRect();
    // A click on the row selects it: its Turns and its matrix show in the panel under the tracks, where a track shows its graph.
    const bool overRow = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && mouse.x >= min.x && mouse.x <= max.x && mouse.y >= min.y && mouse.y <= max.y;
    if(overRow && (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right))) {
        harmonyRowClicked = true;
        dialogueSelected = true; selectedTracks.clear(); selectedClips.clear();
    }
    if(dialogueSelected) dl->AddRect(min, max, IM_COL32(110, 180, 220, 255), 0.0f, 0, 2.0f);
}

// A Turns region's settings (in the Dialogue panel).
void ofxOceanodeTimelineController::drawDialogueTurnEditor(ofxOceanodeTimelineManager& timeline) {
    auto& sequence = scope(timeline);
    std::vector<const ofxOceanodeTimelineTrack*> tracks;
    for(const auto& track : sequence.tracks) if(dialogueTrackHasNotes(track)) tracks.push_back(&track);
    {
    // ---- A region's settings.
        const auto found = std::find_if(sequence.turns.regions.begin(), sequence.turns.regions.end(), [&](const auto& t) { return t.id == dialogueTurnEdited; });
        if(found == sequence.turns.regions.end()) ImGui::TextDisabled(sequence.turns.regions.empty() ? "No Turns region yet: + Turns in the Dialogue row adds one at the playhead."
                                                                                                    : "Click a Turns region in the Dialogue row to set it up here.");
        else {
            auto turn = *found;
            bool changed = false;
            ImGui::TextDisabled("Turns: who has the floor");
            float step = static_cast<float>(turn.stepBeats);
            ImGui::SetNextItemWidth(150.0f);
            if(ImGui::DragFloat("Step (beats)", &step, 0.25f, 0.25f, 256.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp)) { turn.stepBeats = std::max(0.25, std::round(step * 4.0) / 4.0); changed = true; }
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("How often the floor is drawn again.");
            int listed = 0;
            for(const auto& entry : turn.weights) listed += std::any_of(entry.second.begin(), entry.second.end(), [](float w) { return w > 0.0f; });
            ImGui::SetNextItemWidth(150.0f);
            changed |= ImGui::SliderInt("Seats", &turn.seats, 1, std::max(1, listed));
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("How many tracks have the floor at once: 1 is a solo, 2 a duo...");
            changed |= ImGui::Checkbox("Hold", &turn.hold);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("One draw for the whole region, instead of one at every step.");
            changed |= ImGui::Checkbox("Mixer solo", &turn.mixerSolo);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("An audio solo: every track in the region keeps playing, and the ones without the\n"
                                                         "floor are silenced at their mixer strips, on the step, like a solo button.\n"
                                                         "Off: the tracks without the floor start no note, and tails ring on.\n"
                                                         "Needs the tracks on a Mixer Pro.");
            ImGui::SetNextItemWidth(150.0f);
            changed |= ImGui::InputInt("Seed", &turn.seed);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("0: drawn again in every pass. Above 0: the same turns every time.");
            ImGui::SeparatorText("Tracks and weights");
            ImGui::TextDisabled("A bar per step: drag up and down to set its weight. Steps: the row's length\n(rows of different lengths drift against each other; 1 = the same weight always).");
            const float barWidth = std::max(10.0f, 12.0f * (ImGui::GetFontSize() / 13.0f)), barHeight = ImGui::GetFrameHeight() * 1.4f;
            for(const auto* track : tracks) {
                ImGui::PushID(track->id.c_str());
                auto entry = std::find_if(turn.weights.begin(), turn.weights.end(), [&](const auto& e) { return e.first == track->id; });
                bool in = entry != turn.weights.end();
                if(ImGui::Checkbox("##listed", &in)) {
                    changed = true;
                    if(in) { turn.weights.emplace_back(track->id, std::vector<float>{1.0f}); entry = std::prev(turn.weights.end()); }
                    else { turn.weights.erase(entry); entry = turn.weights.end(); }
                }
                if(ImGui::IsItemHovered()) ImGui::SetTooltip("In the region: it plays only when it has the floor. Out: left alone.");
                ImGui::SameLine();
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(ImVec4(track->color.r / 255.0f, track->color.g / 255.0f, track->color.b / 255.0f, in ? 1.0f : 0.45f), "%s", track->name.c_str());
                if(in) {
                    auto& row = entry->second;
                    if(row.empty()) row.push_back(1.0f);
                    ImGui::SameLine(170.0f * (ImGui::GetFontSize() / 13.0f));
                    int steps = static_cast<int>(row.size());
                    ImGui::SetNextItemWidth(70.0f);
                    if(ImGui::InputInt("##steps", &steps, 1, 4)) {
                        steps = std::clamp(steps, 1, 64);
                        row.resize(static_cast<size_t>(steps), row.back());
                        changed = true;
                    }
                    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Steps in this track's row");
                    ImGui::SameLine();
                    // The row: a bar per step; press and drag across it to draw the weights.
                    const ImVec2 origin = ImGui::GetCursorScreenPos();
                    const float width = barWidth * static_cast<float>(row.size());
                    ImGui::InvisibleButton("##row", ImVec2(width, barHeight));
                    ImDrawList* bars = ImGui::GetWindowDrawList();
                    bars->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + barHeight), IM_COL32(30, 32, 36, 255));
                    if(ImGui::IsItemActive()) {
                        const ImVec2 at = ImGui::GetIO().MousePos;
                        const int step = std::clamp(static_cast<int>((at.x - origin.x) / barWidth), 0, static_cast<int>(row.size()) - 1);
                        const float weight = ofClamp(1.0f - (at.y - origin.y) / barHeight, 0.0f, 1.0f);
                        const float snapped = weight < 0.04f ? 0.0f : weight > 0.96f ? 1.0f : weight;
                        if(row[static_cast<size_t>(step)] != snapped) { row[static_cast<size_t>(step)] = snapped; changed = true; }
                    }
                    for(size_t k = 0; k < row.size(); ++k) {
                        const float x = origin.x + barWidth * static_cast<float>(k);
                        bars->AddRectFilled(ImVec2(x + 1.0f, origin.y + barHeight * (1.0f - row[k])), ImVec2(x + barWidth - 1.0f, origin.y + barHeight),
                                            dialogueTrackColor(*track, row[k] > 0.0f ? 230 : 0));
                        bars->AddLine(ImVec2(x, origin.y), ImVec2(x, origin.y + barHeight), IM_COL32(0, 0, 0, 120));
                    }
                    if(ImGui::IsItemHovered()) {
                        const int step = std::clamp(static_cast<int>((ImGui::GetIO().MousePos.x - origin.x) / barWidth), 0, static_cast<int>(row.size()) - 1);
                        ImGui::SetTooltip("Step %d: weight %.2f", step + 1, row[static_cast<size_t>(step)]);
                    }
                }
                ImGui::PopID();
            }
            ImGui::Separator();
            if(changed) { timeline.beginTimelineEdit(sequence); timeline.setTurn(sequence, turn); }
            if(ImGui::Button("Delete region")) { timeline.beginTimelineEdit(sequence); timeline.removeTurn(sequence, dialogueTurnEdited); dialogueTurnEdited.clear(); }
        }
    }
}

// The timeline's Density (in the Dialogue panel): its amount, what it acts on, how the tracks leave, and the
// tracks it leaves alone. Its curve is drawn in the Dialogue row.
void ofxOceanodeTimelineController::drawDialogueKnobMenu(ofxOceanodeTimelineManager& timeline, const char* name, const char* what) {
    if(!ImGui::BeginPopupContextItem((std::string("##dialogueKnob") + name).c_str())) return;
    auto* extension = container != nullptr ? container->getAutomationExtension() : nullptr;
    auto* parameter = timeline.dialogueKnob(scope(timeline), name);
    if(parameter != nullptr && extension != nullptr) {
        ImGui::TextDisabled("The %s knob of this timeline's canvas (it multiplies %s)", name, what);
        ImGui::Separator();
        extension->drawParameterMenu(*parameter);
    } else {
        if(ImGui::MenuItem((std::string("Make a ") + name + " knob to automate it").c_str())) timeline.requestDialogueKnob(scopeRef(), name);
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("A knob named %s appears in this timeline's canvas, at 1. It multiplies %s.\n"
                              "Right-click here again to add it to the timeline; it also takes cables, a macro control or MIDI.", name, what);
    }
    ImGui::EndPopup();
}

void ofxOceanodeTimelineController::drawDialogueDensity(ofxOceanodeTimelineManager& timeline) {
    auto& sequence = scope(timeline);
    auto density = sequence.turns.density;
    bool changed = false;
    const float scale = ImGui::GetFontSize() / 13.0f;
    const float sliderWidth = 150.0f * scale;
    ImGui::TextDisabled("Density: thin or fill the whole piece");
    ImGui::SetNextItemWidth(sliderWidth);
    changed |= ImGui::SliderFloat("Amount", &density.amount, 0.0f, 2.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    drawDialogueKnobMenu(timeline, "Density", "the Amount");
    {
        // (a mark at 1, the middle of the slider)
        const ImVec2 sliderMin = ImGui::GetItemRectMin(), sliderMax = ImGui::GetItemRectMax();
        const float x = sliderMin.x + sliderWidth * 0.5f;
        ImGui::GetWindowDrawList()->AddLine(ImVec2(x, sliderMin.y), ImVec2(x, sliderMin.y + 3.0f * scale), IM_COL32(255, 255, 255, 170));
        ImGui::GetWindowDrawList()->AddLine(ImVec2(x, sliderMax.y - 3.0f * scale), ImVec2(x, sliderMax.y), IM_COL32(255, 255, 255, 170));
    }
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("1 plays the piece as written. Below 1 thins it, above 1 fills the gaps chance left.\nWhat plays at a lower value also plays at a higher one.\nMultiplies the curve drawn in the Dialogue row.");
    ImGui::SameLine();
    if(ImGui::SmallButton("1##densityReset")) { density.amount = 1.0f; changed = true; }
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Back to 1: as written.");
    if(density.live != 1.0f) ImGui::TextDisabled("x %.2f from the Density router", density.live);
    ImGui::SetNextItemWidth(sliderWidth);
    changed |= ImGui::Combo("Acts on", &density.acts, "Notes\0Clips and phrases\0Both\0");
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Notes: single notes drop out or come back.\nClips and phrases: whole clips (or a track's own phrases) do.\nBoth: the two at once, so it thins faster.");
    ImGui::SetNextItemWidth(sliderWidth);
    changed |= ImGui::Combo("Mode", &density.mode, "Evenly\0One by one\0");
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Evenly: every track thins at the same rate.\nOne by one: below 1 the tracks leave one at a time, in the order below\n(the bottom one first), each fading out before the next starts to.");
    changed |= ImGui::Checkbox("Relax", &density.relax);
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Above 1, tracks that avoid each other avoid each other less, so they start to overlap\n(at 2 they do not avoid each other at all). Off: filling never breaks an Avoid.");
    if(!density.points.empty()) {
        ImGui::SameLine();
        if(ImGui::SmallButton("Clear curve")) { density.points.clear(); changed = true; }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Removes the %d points of the curve in the Dialogue row.", static_cast<int>(sequence.turns.density.points.size()));
    } else ImGui::TextDisabled("Curve: double-click the band over the Turns.");
    ImGui::SeparatorText("Tracks");
    // The tracks it touches in the order they leave (the last to leave on top), then the immune ones.
    std::vector<std::string> shownIds = ofxOceanodeTimelineDensityRanks(sequence);
    const size_t ranked = shownIds.size();
    {
        ofxOceanodeTimelineDensity none;
        for(const auto& track : sequence.tracks)
            if(density.isImmune(track.id) && ofxOceanodeTimelineDensityTouches(none, track)) shownIds.push_back(track.id);
    }
    if(shownIds.empty()) ImGui::TextDisabled("No track with notes in this timeline.");
    int moveFrom = -1, moveTo = -1;
    for(size_t n = 0; n < shownIds.size(); ++n) {
        const auto* track = timeline.getTrack(sequence, shownIds[n]);
        if(track == nullptr) continue;
        ImGui::PushID(track->id.c_str());
        bool immune = n >= ranked;
        if(ImGui::Checkbox("##immune", &immune)) {
            changed = true;
            if(immune) density.immune.push_back(track->id);
            else density.immune.erase(std::remove(density.immune.begin(), density.immune.end(), track->id), density.immune.end());
        }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Immune: Density never touches this track (a pad that should always be there).");
        ImGui::SameLine();
        ImGui::BeginDisabled(density.mode != 1 || n >= ranked);
        ImGui::BeginDisabled(n == 0);
        if(ImGui::ArrowButton("##up", ImGuiDir_Up)) { moveFrom = static_cast<int>(n); moveTo = static_cast<int>(n) - 1; }
        ImGui::EndDisabled();
        ImGui::SameLine(0.0f, 2.0f);
        ImGui::BeginDisabled(n + 1 >= ranked);
        if(ImGui::ArrowButton("##down", ImGuiDir_Down)) { moveFrom = static_cast<int>(n); moveTo = static_cast<int>(n) + 1; }
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("One by one: the order the tracks leave in. The top one leaves last, the bottom one first.");
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(ImVec4(track->color.r / 255.0f, track->color.g / 255.0f, track->color.b / 255.0f, n >= ranked ? 0.45f : 1.0f), "%s", track->name.c_str());
        if(n >= ranked) { ImGui::SameLine(); ImGui::TextDisabled("immune"); }
        else if(density.mode == 1 && ranked > 1 && (n == 0 || n + 1 == ranked)) { ImGui::SameLine(); ImGui::TextDisabled(n == 0 ? "leaves last" : "leaves first"); }
        ImGui::PopID();
    }
    if(moveFrom >= 0 && moveTo >= 0 && moveTo < static_cast<int>(ranked)) {
        // (the whole order, as shown, with the two swapped)
        std::vector<std::string> order(shownIds.begin(), shownIds.begin() + static_cast<std::ptrdiff_t>(ranked));
        std::swap(order[static_cast<size_t>(moveFrom)], order[static_cast<size_t>(moveTo)]);
        density.order = std::move(order);
        changed = true;
    }
    if(changed) { timeline.beginTimelineEdit(sequence); timeline.setDensity(sequence, density); }
}

// The Dialogue's Silence (in the Dialogue panel, under Density): the chance that nothing new starts for a while
// before a downbeat, and the tracks that keep starting things.
void ofxOceanodeTimelineController::drawDialogueSilence(ofxOceanodeTimelineManager& timeline) {
    auto& sequence = scope(timeline);
    auto silence = sequence.turns.silence;
    bool changed = false;
    const float scale = ImGui::GetFontSize() / 13.0f;
    const float width = 150.0f * scale;
    ImGui::PushID("dialogueSilence");
    ImGui::SeparatorText("Silence");
    ImGui::SetNextItemWidth(width);
    changed |= ImGui::SliderFloat("Chance", &silence.chance, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    drawDialogueKnobMenu(timeline, "Silence", "the Chance");
    if(silence.live != 1.0f) { ImGui::SameLine(); ImGui::TextDisabled("x %.2f", silence.live); }
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("The chance that the piece holds its breath before a downbeat: nothing new starts, what already sounds rings on");
    float every = static_cast<float>(silence.every), length = static_cast<float>(silence.length), offset = static_cast<float>(silence.offset);
    ImGui::SetNextItemWidth(width);
    // (down to a sixteenth of a beat, in sixteenths: a stutter of held breaths inside the beat)
    if(ImGui::DragFloat("Before every (beats)", &every, 0.0625f, 0.0625f, 1024.0f, "%.4g", ImGuiSliderFlags_AlwaysClamp)) { silence.every = std::max(1.0 / 16.0, std::round(every * 16.0) / 16.0); changed = true; }
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("The downbeats it leads into: one every this many beats (below 1 for points inside the beat).\nCmd-click to type a value.");
    ImGui::SetNextItemWidth(width);
    if(ImGui::DragFloat("For (beats)", &length, 0.0625f, 1.0f / 32.0f, 1024.0f, "%.4g", ImGuiSliderFlags_AlwaysClamp)) { silence.length = std::max(1.0 / 32.0, std::round(length * 32.0) / 32.0); changed = true; }
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("How long before the downbeat nothing new starts. It ends exactly on the downbeat.");
    ImGui::SetNextItemWidth(width);
    if(ImGui::DragFloat("Offset (beats)", &offset, 0.25f, -1024.0f, 1024.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp)) { silence.offset = std::round(offset * 4.0) / 4.0; changed = true; }
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Where the downbeats sit: 0 counts them from the start of the timeline.");
    ImGui::SetNextItemWidth(width);
    changed |= ImGui::InputInt("Seed", &silence.seed);
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("0: drawn again in every pass. Above 0: the same silences every time.");
    ImGui::TextDisabled("Tracks that keep playing through it:");
    for(const auto& track : sequence.tracks) {
        if(!dialogueTrackHasNotes(track)) continue;
        ImGui::PushID(track.id.c_str());
        bool immune = silence.isImmune(track.id);
        if(ImGui::Checkbox("##silenceImmune", &immune)) {
            changed = true;
            if(immune) silence.immune.push_back(track.id);
            else silence.immune.erase(std::remove(silence.immune.begin(), silence.immune.end(), track.id), silence.immune.end());
        }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Immune: this track still starts notes during a Silence (a swell that leads into the downbeat).");
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(ImVec4(track.color.r / 255.0f, track.color.g / 255.0f, track.color.b / 255.0f, 1.0f), "%s", track.name.c_str());
        ImGui::PopID();
    }
    ImGui::PopID();
    if(changed) { timeline.beginTimelineEdit(sequence); timeline.setSilence(sequence, silence); }
}

// The Dialogue panel, under the tracks while the Dialogue row is selected (where a track shows its graph): the
// timeline's Density and Silence on the left, the selected Turns region's settings, the matrix on the right.
float ofxOceanodeTimelineController::dialoguePanelHeight() const {
    const float scale = ImGui::GetFontSize() / 13.0f;
    const float bar = ImGui::GetFrameHeight() + 4.0f * scale;
    return channelPanelOpen ? bar + 300.0f * scale : bar;
}

void ofxOceanodeTimelineController::drawDialoguePanel(ofxOceanodeTimelineManager& timeline, float height) {
    const float width = ImGui::GetContentRegionAvail().x;
    const float scale = ImGui::GetFontSize() / 13.0f;
    ImGui::BeginChild("##dialoguePanel", ImVec2(width, height), false, ImGuiWindowFlags_NoScrollbar);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddRectFilled(at, ImVec2(at.x + width, at.y + ImGui::GetFrameHeight() + 2.0f), IM_COL32(28, 28, 32, 255));
    ImGui::SetCursorScreenPos(ImVec2(at.x + 4.0f, at.y + 1.0f));
    if(ImGui::ArrowButton("##foldDialoguePanel", channelPanelOpen ? ImGuiDir_Down : ImGuiDir_Right)) channelPanelOpen = !channelPanelOpen;
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Dialogue: Density, Turns and who plays with whom");
    if(channelPanelOpen) {
        ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + ImGui::GetFrameHeight() + 4.0f));
        ImGui::BeginChild("##dialogueDensity", ImVec2(std::min(width * 0.24f, 320.0f * scale), 0.0f), true, ImGuiWindowFlags_HorizontalScrollbar);
        drawDialogueDensity(timeline);
        drawDialogueSilence(timeline);
        ImGui::EndChild();
        ImGui::SameLine();
        const float left = std::min(width * 0.34f, 480.0f * scale);
        ImGui::BeginChild("##dialogueTurns", ImVec2(left, 0.0f), true, ImGuiWindowFlags_HorizontalScrollbar);
        drawDialogueTurnEditor(timeline);
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginChild("##dialogueMatrixPane", ImVec2(0.0f, 0.0f), true);
        drawDialogueMatrix(timeline);
        ImGui::EndChild();
    }
    ImGui::EndChild();
}

void ofxOceanodeTimelineController::drawDialogueMatrix(ofxOceanodeTimelineManager& timeline) {
    auto& sequence = scope(timeline);
    std::vector<const ofxOceanodeTimelineTrack*> tracks;
    for(const auto& track : sequence.tracks) if(dialogueTrackHasNotes(track)) tracks.push_back(&track);
    const size_t n = tracks.size();
    // Measured again a moment after anything that changes a pass (not on every frame of a drag).
    const uint64_t stamp = timeline.rollStamp() ^ static_cast<uint64_t>(n) * 0x9e3779b97f4a7c15ULL ^ reinterpret_cast<uintptr_t>(&sequence);
    const float now = ofGetElapsedTimef();
    if(stamp != dialogueStatsStamp) { dialogueStatsStamp = stamp; dialogueStatsDue = now + 0.6f; }
    if(dialogueStatsDue > 0.0f && now >= dialogueStatsDue) {
        dialogueStats = timeline.dialogueStatistics(sequence, dialogueStatsPasses);
        dialogueStatsDue = 0.0f;
        dialogueStatsStamp = timeline.rollStamp() ^ static_cast<uint64_t>(n) * 0x9e3779b97f4a7c15ULL ^ reinterpret_cast<uintptr_t>(&sequence);
    }
    ImGui::SetNextItemWidth(120.0f);
    if(ImGui::SliderInt("passes measured", &dialogueStatsPasses, 4, 64)) dialogueStatsDue = now + 0.6f;
    ImGui::SameLine();
    ImGui::TextDisabled(dialogueStatsDue > 0.0f ? "measuring..." : "row: who decides; column: whom it reads");
    auto statIndex = [&](const std::string& id) {
        for(size_t k = 0; k < dialogueStats.trackIds.size(); ++k) if(dialogueStats.trackIds[k] == id) return static_cast<int>(k);
        return -1;
    };
    const float cell = ImGui::GetFrameHeight() * 1.5f;
    if(n > 0 && ImGui::BeginTable("##dialogueGrid", static_cast<int>(n) + 2, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInner)) {
        ImGui::TableSetupScrollFreeze(2, 1);
        ImGui::TableSetupColumn("track");
        ImGui::TableSetupColumn("plays");
        for(const auto* track : tracks) ImGui::TableSetupColumn(track->name.c_str(), ImGuiTableColumnFlags_WidthFixed, std::max(cell, ImGui::CalcTextSize(track->name.c_str()).x + 6.0f));
        ImGui::TableHeadersRow();
        std::string openDetails;
        for(size_t row = 0; row < n; ++row) {
            const auto& track = *tracks[row];
            const int a = statIndex(track.id);
            ImGui::TableNextRow(ImGuiTableRowFlags_None, cell);
            ImGui::TableNextColumn();
            ImGui::TextColored(ImVec4(track.color.r / 255.0f, track.color.g / 255.0f, track.color.b / 255.0f, 1.0f), "%s", track.name.c_str());
            ImGui::TableNextColumn();
            if(a >= 0) ImGui::Text("%3.0f%%", dialogueStats.share[static_cast<size_t>(a)] * 100.0f); else ImGui::TextDisabled("-");
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("The share of the time %s sounds, over the %d passes measured.", track.name.c_str(), dialogueStats.passes);
            for(size_t column = 0; column < n; ++column) {
                ImGui::TableNextColumn();
                ImGui::PushID(static_cast<int>(row * 1024 + column));
                if(row == column) { ImGui::TextDisabled(" "); ImGui::PopID(); continue; }
                const auto& other = *tracks[column];
                const auto* relation = track.relationWith(other.id);
                const int b = statIndex(other.id);
                const float together = a >= 0 && b >= 0 ? dialogueStats.together[static_cast<size_t>(a) * dialogueStats.trackIds.size() + static_cast<size_t>(b)] : -1.0f;
                // The shade: dark where they are never together, bright where they go together.
                ImVec4 shade(0.16f, 0.17f, 0.19f, 1.0f);
                if(together >= 0.0f) {
                    const float t = ofClamp(together, 0.0f, 2.0f);
                    shade = t <= 1.0f ? ImVec4(0.07f + 0.13f * t, 0.08f + 0.14f * t, 0.10f + 0.16f * t, 1.0f)
                                      : ImVec4(0.20f + 0.50f * (t - 1.0f), 0.22f + 0.35f * (t - 1.0f), 0.26f, 1.0f);
                }
                ImGui::PushStyleColor(ImGuiCol_Button, shade);
                const char* label = relation == nullptr ? " " : relation->mode == 1 ? "follows" : relation->mode == 2 ? "answers" : "avoids";
                const float width = std::max(cell, ImGui::GetContentRegionAvail().x);
                if(ImGui::Button(label, ImVec2(width, cell - 4.0f))) {
                    // none -> avoids -> follows -> answers -> none
                    timeline.beginTimelineEdit(sequence);
                    const int next = relation == nullptr ? 0 : relation->mode == 0 ? 1 : relation->mode == 1 ? 2 : -1;
                    timeline.setTrackRelation(sequence, track.id, other.id, next);
                }
                ImGui::PopStyleColor();
                if(ImGui::IsItemClicked(ImGuiMouseButton_Right)) openDetails = track.id;
                if(ImGui::IsItemHovered()) {
                    std::string text = relation == nullptr ? track.name + " takes no notice of " + other.name
                                                           : track.name + (relation->mode == 1 ? " follows " : relation->mode == 2 ? " answers " : " avoids ") + other.name;
                    if(together >= 0.0f) {
                        char measured[96];
                        std::snprintf(measured, sizeof(measured), "\nTogether %.2f times what chance alone would give", together);
                        text += measured;
                        text += together < 0.15f ? " (practically never together)." : together < 0.75f ? " (they keep apart)." : together > 1.3f ? " (they go together)." : " (independent).";
                    } else text += "\nOne of them never sounds in the passes measured.";
                    text += "\nClick: none, avoids, follows, answers. Right-click: " + track.name + "'s chances in full.";
                    ImGui::SetTooltip("%s", text.c_str());
                }
                ImGui::PopID();
            }
        }
        ImGui::EndTable();
        if(!openDetails.empty()) { dialogueDetailsTrack = openDetails; ImGui::OpenPopup("##dialogueDetails"); }
        if(ImGui::BeginPopup("##dialogueDetails")) {
            drawTrackChance(timeline, sequence, dialogueDetailsTrack);
            ImGui::EndPopup();
        }
    } else if(n == 0) ImGui::TextDisabled("No track with notes in this timeline.");
}
