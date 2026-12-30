#include "ofxOceanodeTimelineRegionEditor.h"
#include "ofxOceanodeTimelineLaneEditorUi.h"
#include "ofxOceanodeContainer.h"
#include "ofxOceanodeParameter.h"
#include "ofxOceanodeNodeModel.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

using namespace ofxOceanodeTimelineLaneEditorUi;
using namespace ofxOceanodeTimelineEditorUi;
using namespace ofxOceanodeTimelineCurve;
using namespace ofxOceanodeTimelineClipTime;

void ofxOceanodeTimelineRegionEditor::drawProperties(ofxOceanodeTimelineLaneEditorContext& context) {
    auto& timeline = context.timeline;
    auto& sequence = context.sequence;
    const auto& track = context.track;
    auto* clip = &context.clip;
    auto* lane = &context.lane;

    if(lane->type == ofxOceanodeTimelineLaneType::MultiGate && timeline.chordLaneInstrument(track, *lane)) {
        drawDivision(*lane);
        ImGui::TextDisabled("One row per chord: drag in a row\nto hold it, a block up / down to\nchange its chord. Right-click:\ndelete. One chord at a time.");
        return;
    }
    int rows = std::max(1, lane->multiRowCount);
    propertyLabel("Components");
    if(ImGui::DragInt("##Components", &rows, 0.1f, 1, 16))
        timeline.setLaneMultiRowCount(sequence, track.id, clip->id, lane->id, rows);
    drawDivision(*lane);
    if(lane->type == ofxOceanodeTimelineLaneType::MultiValue) {
        ImGui::TextDisabled("Dbl-click a block to edit");
        if(ImGui::Checkbox("Integer", &lane->multiValueInteger) && lane->multiValueInteger) {
            for(auto& row : lane->multiValueRows)
                for(auto& region : row)
                    region.value = std::round(region.value);
        }
    } else ImGui::TextDisabled(rows == 1 ? "Drag to draw gates\nDrag the strip below for velocity" : "Drag to draw gates");

}

void ofxOceanodeTimelineRegionEditor::drawCanvas(ofxOceanodeTimelineLaneEditorContext& context,
    const ofxOceanodeTimelineLaneCanvas& canvas) {
    auto& timeline = context.timeline;
    auto& sequence = context.sequence;
    const auto& track = context.track;
    auto* clip = &context.clip;
    auto* lane = &context.lane;
    const auto& view = context.view;
    const bool isFocused = context.focused;
    const double endBeat = view.endBeat;
    auto beatOffset = [&](double beat) { return view.beatToPixels(beat); };
    auto beatAtOffset = [&](float pixels) { return view.pixelsToBeat(pixels); };
    const auto& editorMin = canvas.min;
    const auto& editorMax = canvas.max;
    const auto& timelineMin = canvas.timelineOrigin;
    const float left = canvas.left, right = canvas.right;
    const bool editorCanvasHovered = canvas.hovered;
    ImDrawList* dl = ImGui::GetWindowDrawList();

    const bool isValueRow = lane->type == ofxOceanodeTimelineLaneType::MultiValue;
    // A Chords lane (a chord bank's gates): a row per chord, named and in the
    // chord's colour, at least as many rows as the bank has chords.
    ofxOceanodeTimelineInstrument chords;
    const bool chordLane = !isValueRow && timeline.chordLaneInstrument(track, *lane, &chords);
    const int chordCount = chordLane ? ofClamp(chords.voices, 0, 16) : 0;
    if(chordCount > lane->multiRowCount) timeline.setLaneMultiRowCount(sequence, track.id, clip->id, lane->id, chordCount);
    auto rowColor = [&](int r) {
        return chordLane && r < chordCount && r < static_cast<int>(chords.rowColors.size()) ? chords.rowColors[r] : track.color;
    };
    auto chordName = [&](int r) {
        return chordLane && r < chordCount && r < static_cast<int>(chords.rowNames.size()) ? chords.rowNames[r] : std::string();
    };
    const int rowCount = std::max(1, lane->multiRowCount);
    if(isValueRow) {
        if(static_cast<int>(lane->multiValueRows.size()) != rowCount) lane->multiValueRows.resize(static_cast<size_t>(rowCount));
    } else {
        if(static_cast<int>(lane->multiGateRows.size()) != rowCount) lane->multiGateRows.resize(static_cast<size_t>(rowCount));
    }
    const float rowsTop = editorMin.y + 6.0f;
    const float laneBottom = editorMax.y - 6.0f;
    // A Toggle (one gate row) gets a velocity slider under each gate, as the
    // step sequencer does, when the lane is tall enough.
    const bool showVelocity = !isValueRow && rowCount == 1 && laneBottom - rowsTop >= 60.0f;
    const float velocityHeight = showVelocity ? ofClamp((laneBottom - rowsTop) * 0.3f, 18.0f, 48.0f) : 0.0f;
    const float velocityBottom = laneBottom;
    const float velocityTop = velocityBottom - velocityHeight;
    const float rowsBottom = showVelocity ? velocityTop - 4.0f : laneBottom;
    const float rowGap = 3.0f;
    const float rowHeight = std::max(6.0f, (rowsBottom - rowsTop - rowGap * std::max(0, rowCount - 1)) / rowCount);
    auto rowTopY = [&](int r) { return rowsTop + r * (rowHeight + rowGap); };
    auto rowBottomY = [&](int r) { return rowTopY(r) + rowHeight; };
    const int clipCycles = clip->repeatContent ? std::max(1, static_cast<int>(std::ceil(clip->durationBeats / cycleDuration(*clip)))) : 1;
    const float span = lane->valueMax - lane->valueMin;
    const double visibleFrom = beatAtOffset(std::max(0.0f, left - timelineMin.x));
    const double visibleTo = std::min(endBeat, beatAtOffset(std::max(0.0f, right - timelineMin.x)) + view.displayGridBeats());
    // Only the repeats reaching the visible part of the canvas.
    int firstCycle = 0, lastCycle = clipCycles - 1;
    if(clip->repeatContent && clipCycles > 1) {
        const double cycleLength = std::max(1e-6, cycleDuration(*clip));
        firstCycle = ofClamp(static_cast<int>(std::floor((visibleFrom - clip->startBeat) / cycleLength)), 0, clipCycles - 1);
        lastCycle = ofClamp(static_cast<int>(std::floor((visibleTo - clip->startBeat) / cycleLength)), firstCycle, clipCycles - 1);
    }
    {
        const double multiGrid = view.displayGridBeats();
        const int multiGridLines = static_cast<int>(std::ceil(visibleTo / multiGrid));
        for(int gridIndex = std::max(0, static_cast<int>(std::floor(visibleFrom / multiGrid))); gridIndex <= multiGridLines; ++gridIndex) {
            const double beat = gridIndex * multiGrid;
            const float x = timelineMin.x + beatOffset(beat);
            const bool bar = std::fmod(beat, timeline.beatsPerBarOf(context.sequence)) < 0.001;
            if(bar || beatOffset(beat + multiGrid) - beatOffset(beat) >= 4.0f)
                dl->AddLine(ImVec2(x, rowsTop), ImVec2(x, rowsBottom), bar ? kBar : kGrid, bar ? 1.5f : 1.0f);
        }
    }
    dl->PushClipRect(ImVec2(left, rowsTop), ImVec2(right, laneBottom), true);
    for(int r = 0; r < rowCount; ++r) {
        const float rTop = rowTopY(r), rBottom = rowBottomY(r);
        if(chordLane) {
            // a chord's row faintly in its colour; rows past the bank's chords dark
            const ofColor c = rowColor(r);
            dl->AddRectFilled(ImVec2(left, rTop), ImVec2(right, rBottom),
                              r < chordCount ? IM_COL32(c.r, c.g, c.b, r % 2 ? 16 : 24) : IM_COL32(0, 0, 0, 60));
        } else dl->AddRectFilled(ImVec2(left, rTop), ImVec2(right, rBottom), IM_COL32(255, 255, 255, r % 2 ? 8 : 14));
        for(int cycle = firstCycle; cycle <= lastCycle; ++cycle) {
            if(isValueRow) {
                for(const auto& region : lane->multiValueRows[r]) {
                    const float x1 = timelineMin.x + beatOffset(sourceToTimelineBeat(*clip, region.startBeat, cycle));
                    const float x2 = timelineMin.x + beatOffset(sourceToTimelineBeat(*clip, region.end(), cycle));
                    if(x2 < left || x1 > right) continue;
                    const float normalized = std::abs(span) < 1e-9f ? 0.0f : ofClamp((region.value - lane->valueMin) / span, 0.0f, 1.0f);
                    const float fillTop = rBottom - normalized * (rBottom - rTop);
                    dl->AddRectFilled(ImVec2(std::max(x1, left) + 1, fillTop), ImVec2(std::min(x2, right) - 1, rBottom),
                                      IM_COL32(track.color.r, track.color.g, track.color.b, cycle == 0 ? 220 : 110), 2);
                    dl->AddRect(ImVec2(std::max(x1, left) + 1, rTop), ImVec2(std::min(x2, right) - 1, rBottom),
                                IM_COL32(200, 200, 200, cycle == 0 ? 160 : 70), 1.0f);
                    if(cycle == 0 && x2 - x1 > 26.0f) {
                        char valueLabel[16];
                        std::snprintf(valueLabel, sizeof(valueLabel), lane->multiValueInteger ? "%.0f" : "%.3g", region.value);
                        dl->AddText(ImVec2(std::max(x1, left) + 3, rTop + 2), IM_COL32(240, 240, 240, 225), valueLabel);
                    }
                }
            } else {
                for(const auto& region : lane->multiGateRows[r]) {
                    const float x1 = timelineMin.x + beatOffset(sourceToTimelineBeat(*clip, region.startBeat, cycle));
                    const float x2 = timelineMin.x + beatOffset(sourceToTimelineBeat(*clip, region.end(), cycle));
                    if(x2 < left || x1 > right) continue;
                    const ofColor c = rowColor(r);
                    dl->AddRectFilled(ImVec2(std::max(x1, left) + 1, rTop + 1), ImVec2(std::min(x2, right) - 1, rBottom - 1),
                                      IM_COL32(c.r, c.g, c.b, cycle == 0 ? 225 : 115), 2);
                    // the chord's name on its block, where it fits
                    const std::string name = chordName(r);
                    if(!name.empty() && rBottom - rTop >= ImGui::GetTextLineHeight() &&
                       std::min(x2, right) - std::max(x1, left) > ImGui::CalcTextSize(name.c_str()).x + 8.0f)
                        dl->AddText(ImVec2(std::max(x1, left) + 4, rTop + std::max(0.0f, (rBottom - rTop - ImGui::GetTextLineHeight()) * 0.5f)),
                                    IM_COL32(20, 20, 20, cycle == 0 ? 235 : 150), name.c_str());
                    if(showVelocity) {
                        const float velocity = ofClamp(region.velocity, 0.0f, 1.0f);
                        const ImVec2 sliderMin(std::max(x1, left) + 1, velocityTop);
                        const ImVec2 sliderMax(std::min(x2, right) - 1, velocityBottom);
                        dl->AddRectFilled(sliderMin, sliderMax, IM_COL32(20, 20, 20, cycle == 0 ? 150 : 90), 2);
                        dl->AddRectFilled(ImVec2(sliderMin.x, velocityBottom - velocity * velocityHeight), sliderMax,
                                          IM_COL32(240, 240, 240, cycle == 0 ? 215 : 125), 2);
                        if(cycle == 0 && x2 - x1 > 28.0f && velocityHeight >= ImGui::GetTextLineHeight()) {
                            char velocityLabel[16];
                            std::snprintf(velocityLabel, sizeof(velocityLabel), "%.0f", velocity * 100.0f);
                            dl->AddText(ImVec2(sliderMin.x + 2, velocityTop + 1), IM_COL32(35, 35, 35, 230), velocityLabel);
                        }
                    }
                }
            }
        }
    }
    dl->PopClipRect();
    if(chordLane) {
        // The header: each row's chord (number and name), the one playing lit.
        const float headerLeft = canvas.zoneLeft - chordHeaderWidth() + 2.0f;
        const float headerRight = canvas.zoneLeft - 3.0f;
        int playing = -1;
        if(canvas.beatPosition >= clip->startBeat && canvas.beatPosition < clip->startBeat + clip->durationBeats) {
            const double at = timelineToSourceBeat(*clip, canvas.beatPosition);
            for(int r = 0; r < rowCount && playing < 0; ++r)
                for(const auto& region : lane->multiGateRows[r])
                    if(at >= region.startBeat && at < region.end()) { playing = r; break; }
        }
        for(int r = 0; r < rowCount; ++r) {
            const float rTop = rowTopY(r), rBottom = rowBottomY(r);
            const ofColor c = rowColor(r);
            const bool real = r < chordCount;
            dl->AddRectFilled(ImVec2(headerLeft, rTop), ImVec2(headerRight, rBottom),
                              real ? IM_COL32(c.r, c.g, c.b, r == playing ? 255 : 150) : IM_COL32(40, 40, 40, 160), 2);
            if(r == playing) dl->AddRect(ImVec2(headerLeft, rTop), ImVec2(headerRight, rBottom), IM_COL32(255, 255, 255, 230), 2, 0, 1.5f);
            if(rBottom - rTop >= ImGui::GetTextLineHeight() - 2.0f) {
                std::string label = ofToString(r + 1) + "  " + (real ? chordName(r) : std::string("-"));
                const bool locked = real && r < static_cast<int>(chords.rowLocked.size()) && chords.rowLocked[r];
                if(locked) {
                    // a locked chord (Generate keeps it): a small bar at the header's right
                    dl->AddRectFilled(ImVec2(headerRight - 5.0f, rTop + 2.0f), ImVec2(headerRight - 2.0f, rBottom - 2.0f),
                                      IM_COL32(20, 20, 20, 200), 1.0f);
                }
                while(label.size() > 1 && ImGui::CalcTextSize(label.c_str()).x > headerRight - headerLeft - 8.0f) label.pop_back();
                dl->AddText(ImVec2(headerLeft + 4, rTop + std::max(0.0f, (rBottom - rTop - ImGui::GetTextLineHeight()) * 0.5f)),
                            real ? IM_COL32(20, 20, 20, 240) : IM_COL32(150, 150, 150, 200), label.c_str());
            }
            const bool overHeader = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                                    ImGui::IsMouseHoveringRect(ImVec2(headerLeft, rTop), ImVec2(headerRight, rBottom));
            if(overHeader && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) {
                ImGui::SetTooltip(real ? "Chord %d: %s\nDrag in its row to hold it.\nRight-click: change this chord" : "Row %d: no chord in the bank\n(its blocks play nothing).",
                                  r + 1, chordName(r).c_str());
                if(real && chords.rowMenu && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
                    context.focusedLaneId = lane->id;
                    chordMenuLaneId = lane->id;
                    chordMenuRow = r;
                    ImGui::OpenPopup(("##chordRowMenu" + lane->id).c_str());
                }
            }
        }
        if(chordMenuLaneId == lane->id && ImGui::BeginPopup(("##chordRowMenu" + lane->id).c_str())) {
            // the node's own menu for that chord (it may change the chord, never the rows)
            if(chordMenuRow >= 0 && chordMenuRow < chordCount && chords.rowMenu) chords.rowMenu(chordMenuRow);
            else ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
    }
    if(isFocused) {
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const double timelineBeat = beatAtOffset(mouse.x - timelineMin.x);
        const double sourceBeat = timelineToSourceBeat(*clip, timelineBeat);
        int hoveredRow = -1;
        for(int r = 0; r < rowCount; ++r) {
            if(mouse.y >= rowTopY(r) && mouse.y <= rowBottomY(r)) { hoveredRow = r; break; }
        }
        const bool inRegionEditor = editorCanvasHovered && mouse.x >= left && mouse.x <= right &&
            mouse.y >= rowsTop && mouse.y <= rowsBottom;
        const bool inVelocity = showVelocity && editorCanvasHovered && mouse.x >= left && mouse.x <= right &&
            mouse.y >= velocityTop && mouse.y <= velocityBottom;

        auto hitValueRegion = [&](int r, double beat) -> int {
            if(!isValueRow || r < 0 || r >= static_cast<int>(lane->multiValueRows.size())) return -1;
            const auto& regionsInRow = lane->multiValueRows[r];
            for(int i = static_cast<int>(regionsInRow.size()) - 1; i >= 0; --i)
                if(beat >= regionsInRow[i].startBeat && beat <= regionsInRow[i].end()) return i;
            return -1;
        };
        auto hitGateRegion = [&](int r, double beat) -> int {
            if(isValueRow || r < 0 || r >= static_cast<int>(lane->multiGateRows.size())) return -1;
            const auto& regionsInRow = lane->multiGateRows[r];
            for(int i = static_cast<int>(regionsInRow.size()) - 1; i >= 0; --i)
                if(beat >= regionsInRow[i].startBeat && beat <= regionsInRow[i].end()) return i;
            return -1;
        };
        auto hitRegion = [&](int r, double beat) { return isValueRow ? hitValueRegion(r, beat) : hitGateRegion(r, beat); };

        if(inRegionEditor && hoveredRow >= 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            const int hit = hitRegion(hoveredRow, sourceBeat);
            if(hit >= 0) {
                if(isValueRow) lane->multiValueRows[hoveredRow].erase(lane->multiValueRows[hoveredRow].begin() + hit);
                else lane->multiGateRows[hoveredRow].erase(lane->multiGateRows[hoveredRow].begin() + hit);
            }
        }
        if(isValueRow && inRegionEditor && hoveredRow >= 0 && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            const int hit = hitRegion(hoveredRow, sourceBeat);
            if(hit >= 0) {
                multiValueEditRow = hoveredRow;
                multiValueEditIndex = hit;
                multiValueEditNumeric = lane->multiValueInteger
                    ? std::round(lane->multiValueRows[hoveredRow][hit].value)
                    : lane->multiValueRows[hoveredRow][hit].value;
                ImGui::OpenPopup("Multi value block");
            }
        }
        if(inRegionEditor && hoveredRow >= 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
           regionDragMode == RegionDragMode::None) {
            const int hit = hitRegion(hoveredRow, sourceBeat);
            if(hit >= 0) {
                const double regionStart = isValueRow ? lane->multiValueRows[hoveredRow][hit].startBeat : lane->multiGateRows[hoveredRow][hit].startBeat;
                const double regionDuration = isValueRow ? lane->multiValueRows[hoveredRow][hit].durationBeats : lane->multiGateRows[hoveredRow][hit].durationBeats;
                const int hoveredCycle = clip->repeatContent
                    ? std::max(0, static_cast<int>(std::floor(std::max(0.0, timelineBeat - clip->startBeat) / cycleDuration(*clip)))) : 0;
                const float x2 = timelineMin.x + beatOffset(sourceToTimelineBeat(*clip, regionStart + regionDuration, hoveredCycle));
                const bool nearRightEdge = std::abs(mouse.x - x2) <= 6.0f;
                regionDragMode = nearRightEdge ? RegionDragMode::ResizeRight : RegionDragMode::Move;
                regionDragRow = hoveredRow;
                regionDragIndex = hit;
                regionDragAnchorBeat = sourceBeat;
                regionDragOriginalStart = regionStart;
                regionDragOriginalDuration = regionDuration;
            } else {
                const double gridStep = ofxOceanodeTimelineLaneEditorUi::sourceGridBeats(*clip, std::max(1.0 / kPPQ, lane->beatsPerStep));
                const double startBeat = std::max(0.0, std::floor(sourceBeat / gridStep) * gridStep);
                if(isValueRow) {
                    ofxOceanodeTimelineValueRegion newRegion;
                    newRegion.startBeat = startBeat;
                    newRegion.durationBeats = gridStep;
                    newRegion.value = lane->valueMin + ofClamp((rowBottomY(hoveredRow) - mouse.y) / std::max(1.0f, rowHeight), 0.0f, 1.0f) * span;
                    if(lane->multiValueInteger) newRegion.value = std::round(newRegion.value);
                    lane->multiValueRows[hoveredRow].push_back(newRegion);
                    regionDragIndex = static_cast<int>(lane->multiValueRows[hoveredRow].size()) - 1;
                } else {
                    ofxOceanodeTimelineGateRegion newRegion;
                    newRegion.startBeat = startBeat;
                    newRegion.durationBeats = gridStep;
                    lane->multiGateRows[hoveredRow].push_back(newRegion);
                    regionDragIndex = static_cast<int>(lane->multiGateRows[hoveredRow].size()) - 1;
                }
                regionDragMode = RegionDragMode::Create;
                regionDragRow = hoveredRow;
                regionDragAnchorBeat = startBeat;
                regionDragOriginalStart = startBeat;
                regionDragOriginalDuration = gridStep;
            }
        }
        const int regionRowCount = isValueRow ? static_cast<int>(lane->multiValueRows.size()) : static_cast<int>(lane->multiGateRows.size());
        if(regionDragMode != RegionDragMode::None && ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
           regionDragRow >= 0 && regionDragRow < regionRowCount) {
            const int regionCount = isValueRow ? static_cast<int>(lane->multiValueRows[regionDragRow].size())
                                                : static_cast<int>(lane->multiGateRows[regionDragRow].size());
            if(chordLane && regionDragMode == RegionDragMode::Move && hoveredRow >= 0 && hoveredRow != regionDragRow &&
               regionDragIndex >= 0 && regionDragIndex < regionCount) {
                // dragged up or down: the block plays another chord
                auto& from = lane->multiGateRows[regionDragRow];
                const auto region = from[regionDragIndex];
                from.erase(from.begin() + regionDragIndex);
                lane->multiGateRows[hoveredRow].push_back(region);
                regionDragRow = hoveredRow;
                regionDragIndex = static_cast<int>(lane->multiGateRows[hoveredRow].size()) - 1;
            }
            if(regionDragIndex >= 0 && regionDragIndex < static_cast<int>(isValueRow ? lane->multiValueRows[regionDragRow].size()
                                                                                     : lane->multiGateRows[regionDragRow].size())) {
                double newStart = regionDragOriginalStart;
                double newDuration = regionDragOriginalDuration;
                const double gridStep = ofxOceanodeTimelineLaneEditorUi::sourceGridBeats(*clip, std::max(1.0 / kPPQ, lane->beatsPerStep));
                if(regionDragMode == RegionDragMode::Move) {
                    newStart = std::max(0.0, regionDragOriginalStart + (sourceBeat - regionDragAnchorBeat));
                    newStart = std::max(0.0, std::round(newStart / gridStep) * gridStep);
                } else {
                    newDuration = std::max(1.0 / kPPQ, sourceBeat - newStart);
                    newDuration = std::max(gridStep, std::round(newDuration / gridStep) * gridStep);
                }
                if(isValueRow) {
                    auto& region = lane->multiValueRows[regionDragRow][regionDragIndex];
                    region.startBeat = newStart;
                    region.durationBeats = newDuration;
                    const float rTop = rowTopY(regionDragRow), rBottom = rowBottomY(regionDragRow);
                    region.value = lane->valueMin + ofClamp((rBottom - mouse.y) / std::max(1.0f, rBottom - rTop), 0.0f, 1.0f) * span;
                    if(lane->multiValueInteger) region.value = std::round(region.value);
                } else {
                    auto& region = lane->multiGateRows[regionDragRow][regionDragIndex];
                    region.startBeat = newStart;
                    region.durationBeats = newDuration;
                }
            }
        }
        // Velocity: click or sweep across the strip; only gates have a slider.
        if(showVelocity) {
            if(inVelocity && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && regionDragMode == RegionDragMode::None)
                velocityDrag = true;
            if(!ImGui::IsMouseDown(ImGuiMouseButton_Left)) velocityDrag = false;
            if((velocityDrag && ImGui::IsMouseDown(ImGuiMouseButton_Left)) ||
               (inVelocity && ImGui::IsMouseClicked(ImGuiMouseButton_Right))) {
                const int hit = hitGateRegion(0, sourceBeat);
                if(hit >= 0) lane->multiGateRows[0][hit].velocity = ImGui::IsMouseClicked(ImGuiMouseButton_Right) ? 1.0f
                    : ofClamp((velocityBottom - mouse.y) / velocityHeight, 0.0f, 1.0f);
            }
            if(inVelocity) ImGui::SetTooltip("Gate velocity. Right-click: 100%%");
        }
        if(ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
            // A block drawn or moved over others joins them: one block, not
            // stacked copies (which also drew brighter where they overlap).
            if(regionDragMode != RegionDragMode::None && !isValueRow &&
               regionDragRow >= 0 && regionDragRow < static_cast<int>(lane->multiGateRows.size())) {
                auto& row = lane->multiGateRows[regionDragRow];
                if(chordLane && regionDragIndex >= 0 && regionDragIndex < static_cast<int>(row.size()))
                    carveOtherRows(*lane, regionDragRow, row[regionDragIndex].startBeat, row[regionDragIndex].end());
                ofxOceanodeTimelineMergeOverlappingGates(row);
            }
            velocityDrag = false;
            regionDragMode = RegionDragMode::None;
            regionDragRow = -1;
            regionDragIndex = -1;
        }
        if(isValueRow && ImGui::BeginPopup("Multi value block")) {
            if(multiValueEditRow >= 0 && multiValueEditRow < static_cast<int>(lane->multiValueRows.size()) &&
               multiValueEditIndex >= 0 && multiValueEditIndex < static_cast<int>(lane->multiValueRows[multiValueEditRow].size())) {
                ImGui::SetNextItemWidth(110.0f);
                if(ImGui::InputFloat("Value", &multiValueEditNumeric, 0.001f, 0.01f, lane->multiValueInteger ? "%.0f" : "%.6g")) {
                    multiValueEditNumeric = lane->multiValueInteger ? std::round(multiValueEditNumeric) : multiValueEditNumeric;
                    lane->multiValueRows[multiValueEditRow][multiValueEditIndex].value = multiValueEditNumeric;
                }
                if(ImGui::Button("Delete block")) {
                    lane->multiValueRows[multiValueEditRow].erase(lane->multiValueRows[multiValueEditRow].begin() + multiValueEditIndex);
                    multiValueEditRow = -1;
                    multiValueEditIndex = -1;
                    ImGui::CloseCurrentPopup();
                }
            }
            ImGui::EndPopup();
        }
    } // isFocused (multi-value / multi-gate interaction)

}

void ofxOceanodeTimelineRegionEditor::drawPreview(const ofxOceanodeTimelineClipPreview& preview) const {
    const auto& clip = preview.clip;
    const auto* lane = preview.lane;
    const auto& min = preview.min;
    const auto& max = preview.max;
    const float left = preview.left, right = preview.right;
    const int firstVisibleCycle = preview.firstVisibleCycle, lastVisibleCycle = preview.lastVisibleCycle;
    auto beatOffset = [&](double beat) { return preview.view.beatToPixels(beat); };
    ImDrawList* dl = ImGui::GetWindowDrawList();

    const bool isValueRow = lane->type == ofxOceanodeTimelineLaneType::MultiValue;
    // a Chords lane's blocks in their chords' colours
    ofxOceanodeTimelineInstrument chords;
    if(!isValueRow && preview.timeline.chordLaneInstrument(preview.track, *lane, &chords))
        chords.rowColors.resize(std::min(chords.rowColors.size(), static_cast<size_t>(std::max(0, chords.voices))));
    const int rowCount = std::max(1, lane->multiRowCount);
    const int miniCycles = clip.repeatContent
        ? std::max(1, static_cast<int>(std::ceil(clip.durationBeats / cycleDuration(clip)))) : 1;
    const float rowHeight = std::max(2.0f, (max.y - min.y - 10.0f) / rowCount);
    dl->PushClipRect(ImVec2(left + 1.0f, min.y + 3.0f), ImVec2(right - 1.0f, max.y - 3.0f), true);
    for(int r = 0; r < rowCount; ++r) {
        const float rTop = min.y + 5.0f + r * rowHeight;
        const float rBottom = rTop + rowHeight - 1.0f;
        for(int cycle = firstVisibleCycle; cycle < miniCycles && cycle <= lastVisibleCycle; ++cycle) {
            if(isValueRow && r < static_cast<int>(lane->multiValueRows.size())) {
                for(const auto& region : lane->multiValueRows[r]) {
                    const float x1 = min.x + beatOffset(sourceToTimelineBeat(clip, region.startBeat, cycle));
                    const float x2 = min.x + beatOffset(sourceToTimelineBeat(clip, region.end(), cycle));
                    dl->AddRectFilled(ImVec2(x1, rTop), ImVec2(x2, rBottom), previewInk(preview, 170));
                }
            } else if(!isValueRow && r < static_cast<int>(lane->multiGateRows.size())) {
                const bool coloured = r < static_cast<int>(chords.rowColors.size());
                const ImU32 ink = coloured ? IM_COL32(chords.rowColors[r].r, chords.rowColors[r].g, chords.rowColors[r].b, 210)
                                           : previewInk(preview, 170);
                for(const auto& region : lane->multiGateRows[r]) {
                    const float x1 = min.x + beatOffset(sourceToTimelineBeat(clip, region.startBeat, cycle));
                    const float x2 = min.x + beatOffset(sourceToTimelineBeat(clip, region.end(), cycle));
                    dl->AddRectFilled(ImVec2(x1, rTop), ImVec2(x2, rBottom), ink);
                }
            }
        }
    }
    dl->PopClipRect();
    return;

}

float ofxOceanodeTimelineRegionEditor::chordHeaderWidth() {
    return std::max(84.0f, ImGui::GetFontSize() * 7.0f);
}

void ofxOceanodeTimelineRegionEditor::carveOtherRows(ofxOceanodeTimelineLane& lane, int row, double start, double end) {
    constexpr double kEpsilon = 1e-6;
    for(int r = 0; r < static_cast<int>(lane.multiGateRows.size()); ++r) {
        if(r == row) continue;
        std::vector<ofxOceanodeTimelineGateRegion> kept;
        for(const auto& region : lane.multiGateRows[r]) {
            if(region.end() <= start + kEpsilon || region.startBeat >= end - kEpsilon) { kept.push_back(region); continue; }
            if(region.startBeat < start - kEpsilon) {
                auto before = region;
                before.durationBeats = start - region.startBeat;
                kept.push_back(before);
            }
            if(region.end() > end + kEpsilon) {
                auto after = region;
                after.startBeat = end;
                after.durationBeats = region.end() - end;
                kept.push_back(after);
            }
        }
        lane.multiGateRows[r] = std::move(kept);
    }
}
