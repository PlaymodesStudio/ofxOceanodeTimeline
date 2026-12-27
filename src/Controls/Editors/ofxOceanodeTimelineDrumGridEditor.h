#pragma once
#include "ofxOceanodeTimelineLaneEditor.h"
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

// Drum Grid: one row per kit piece (see ofxOceanodeTimelineDrumRow). Hits sit
// at beat positions; the lane's grid (the timeline's master grid, or its own
// division) is where new hits snap and which columns are drawn. Hits off the
// current grid stay where they are and stay editable.
// Row headers sit left of the timeline zone (where a piano roll has its
// keyboard); a parameter strip under the grid paints the focused row's
// velocity, pitch, probability, ratchet, gate or duration, one bar per hit.
class ofxOceanodeTimelineDrumGridEditor : public ofxOceanodeTimelineLaneEditor {
public:
    void drawPreview(const ofxOceanodeTimelineClipPreview& preview) const override;
    void drawTargets(ofxOceanodeTimelineLaneEditorContext& context) override;
    void drawProperties(ofxOceanodeTimelineLaneEditorContext& context) override;
    void drawCanvas(ofxOceanodeTimelineLaneEditorContext& context,
                    const ofxOceanodeTimelineLaneCanvas& canvas) override;
    // "Row" tab: the focused row's settings and which parameter the strip edits.
    const char* extraTabLabel() const override { return "Row"; }
    void drawExtraTab(ofxOceanodeTimelineLaneEditorContext& context) override;
    // "Mix" tab: a small mixer, a strip per kit pad (the instrument's own
    // level, pan, mute, solo and meter), or the rows' mute / solo without one.
    const char* mixerTabLabel() const override { return "Mix"; }
    void drawMixerTab(ofxOceanodeTimelineLaneEditorContext& context) override;
    // Generators other addons registered (ofxOceanodeTimelineDrumTools): a tab of their own.
    const char* toolTabLabel() const override;
    void drawToolTab(ofxOceanodeTimelineLaneEditorContext& context) override;
    // Width of the row-header column left of the timeline zone.
    static float headerWidth();
    // Width of a row header's length field (between its - and + buttons).
    static float lengthFieldWidth();
    void clearSelection() { drag = Drag::None; popupRow = popupStep = -1; }

    enum class StripMode { Velocity, Pitch, Probability, Ratchet, Gate, Duration, Filter, Stutter, Group };
    static constexpr int kStripModeCount = 9;

    // A kit slot's sound as the instrument reports it (its RowWaveform). With
    // one, the row's hits are drawn as waveforms and Duration is varispeed.
    struct RowSound {
        std::shared_ptr<const std::vector<float>> peaks;
        double seconds = 0.0;   // one pass at pitch 0, duration x1
        bool loops = false, gated = false, mono = false, pitchChangesLength = true;
        bool valid() const { return peaks && !peaks->empty() && seconds > 0.0; }
    };

private:
    int focusedRow(const ofxOceanodeTimelineLane& lane) const;
    void drawRowMenu(ofxOceanodeTimelineLane& lane, double grid);
    void drawStepMenu(ofxOceanodeTimelineLane& lane, double grid, const RowSound& sound);
    // Double-click on a waveform hit: its sound drawn large, and its fields.
    void drawHitEditor(ofxOceanodeTimelineLane& lane, double grid, const RowSound& sound,
                       double secondsPerBeat, bool hasFilter, bool hasStutter);
    // The hit's fields (shared by both popups); false once the hit moved
    // (the popup ends this frame). With variants, a Variant choice replaces
    // the Pitch field (none at all with variantField false: the caller lists them).
    bool drawStepFields(ofxOceanodeTimelineDrumRow& row, double grid, const RowSound& sound,
                        bool hasFilter, bool hasStutter, const std::vector<std::string>* variants = nullptr,
                        bool variantField = true);
    // Header button / Row tab: which variant new hits of a row get.
    void drawVariantPicker(ofxOceanodeTimelineLane& lane);

    // ---- variants (the instrument's rowVariants) ----
    // A row's named sounds, read from the instrument each frame (index = row,
    // for the lane drawCanvas is drawing); empty: none, Pitch is a transpose.
    // Variant k plays at pitch offset k (60 + k).
    const std::vector<std::string>* variantsOf(int rowIndex) const;
    int variantCount(int rowIndex) const;
    // The variant new hits of a row get (0 without variants): session state
    // per lane and kit slot, not saved.
    int currentVariant(const ofxOceanodeTimelineLane& lane, int rowIndex) const;
    void setCurrentVariant(const ofxOceanodeTimelineLane& lane, int rowIndex, int variant);
    std::vector<std::vector<std::string>> frameVariants;
    std::vector<ofColor> frameRowColors;   // each row's colour, same frame
    std::map<std::string, std::map<int, int>> currentVariants;
    void drawRowSettings(ofxOceanodeTimelineLane& lane, int rowIndex, double grid);

    char targetSearch[128] = {};
    // Per lane (session state): the row the parameter strip edits, and its tab.
    std::map<std::string, int> focusedRows;
    std::map<std::string, StripMode> stripModes;
    // Per lane and place (inline, floating window): the rows' height zoom
    // (1: they fill the grid) and their scroll, in pixels.
    std::map<std::string, float> rowZooms, rowScrolls;

    // Pending: pressed, not moved yet (release toggles). Paint / Erase: add
    // hits to empty cells / remove hits along the stroke. Velocity / Move:
    // dragging the grabbed hit. Strip / StripFine: painting bars.
    // Length: dragging a row's end-of-cycle handle. Stretch: Cmd/Ctrl-dragging
    // a waveform hit's end (its duration, as varispeed). Variant: Alt +
    // vertical drag on a hit of a row with variants (steps through them).
    enum class Drag { None, Pending, Paint, Erase, Velocity, Move, Strip, StripFine, Length, Stretch, Variant };
    Drag drag = Drag::None;
    std::string dragLaneId;
    int dragRow = -1;
    int dragStep = -1;            // grabbed hit (index in its row), -1: an empty cell
    double dragCellBeat = 0.0;    // pattern-relative start of the pressed cell
    double dragStartPos = 0.0;    // pattern-relative beat under the press
    double dragStartBeat = 0.0;   // the grabbed hit's position at the press
    float dragStartY = 0.0f;
    float dragStartValue = 0.0f;
    float previousMouseX = 0.0f, previousMouseY = 0.0f;
    int dragLengthCycle = 0;      // the clip repeat whose end line was grabbed
    double dragSubStart = 0.0;    // Stretch: source beat where the grabbed (sub-)hit starts
    double dragPatternStart = 0.0;// Stretch: source beat where its pattern starts

    // The hit a click just removed: a double-click there restores it and
    // opens the hit editor (waveform rows only).
    std::string removedLaneId;
    int removedRow = -1;
    ofxOceanodeTimelineDrumStep removedStep;

    // Context menus: which row / hit they edit.
    std::string popupLaneId;
    int popupRow = -1;
    int popupStep = -1;
    char renameBuffer[128] = {};
    int popupFramesClosed = 0;   // swallow the click that closes a menu

    bool hasClipboard = false;
    ofxOceanodeTimelineDrumRow clipboard;
};
