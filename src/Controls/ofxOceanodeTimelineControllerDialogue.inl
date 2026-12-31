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
//  - The Dialogue matrix, a window: tracks by tracks. A cell is how the
//    row's track treats the column's (avoids, follows, answers), set with a
//    click, and its shade is how often the two really sound together over
//    passes to come.
//

namespace {
bool dialogueTrackHasNotes(const ofxOceanodeTimelineTrack& track) {
    return std::any_of(track.clips.begin(), track.clips.end(), [](const auto& clip) {
        return std::any_of(clip.lanes.begin(), clip.lanes.end(), [](const auto& lane) { return lane.type == ofxOceanodeTimelineLaneType::PianoRoll; });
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
    const float height = turnsHeight + ribbonHeight + 8.0f * scale;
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
    const float turnsTop = min.y + 2.0f * scale, ribbonTop = turnsTop + turnsHeight + 3.0f * scale;

    // ---- The left column: its name, a new region, the matrix.
    ImGui::PushClipRect(min, ImVec2(zoneLeft, max.y), true);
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
    // ---- Turns regions: who has the floor at each step of the pass on show.
    std::string hoveredTurn;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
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
            for(const auto& lane : clip.lanes) {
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

// The Dialogue panel, under the tracks while the Dialogue row is selected (where a track shows its graph): the
// selected Turns region's settings on the left, the matrix on the right.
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
    ImGui::TextUnformatted("Dialogue: Turns and who plays with whom");
    if(channelPanelOpen) {
        ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + ImGui::GetFrameHeight() + 4.0f));
        const float left = std::min(width * 0.45f, 520.0f * scale);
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
