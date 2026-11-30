#pragma once
#include <set>
#include <string>
#include <unordered_map>

// Shared shell state: focus, folding and row layout. Per-type interaction
// state belongs to the editors themselves. No model pointers survive a frame.
struct ofxOceanodeTimelineClipEditorState {
    std::string editorTrackId;
    std::string editorClipId;
    std::string editorLaneId;
    // Track expansion is independent of the one lane currently being edited.
    std::set<std::string> openTrackIds;
    std::unordered_map<std::string, std::string> lastClipForTrack;
    // Independent expand/collapse state for each lane in a multi-lane
    // clip's editor (keyed by lane id, globally unique). Absence from
    // this set means expanded -- most lanes are expanded most of the
    // time, so "collapsed" is the state worth tracking explicitly.
    std::set<std::string> collapsedLaneIds;
    // LFO control sublanes are the opposite: folded unless their key
    // (ofxOceanodeTimelineLfoControlKey) is here, so an LFO lane opens
    // compact and only the controls being worked on take room.
    std::set<std::string> expandedLfoControlKeys;
    // Per-lane editor height override (keyed by lane id), set by dragging
    // the resize handle at the bottom of a lane's editor row. Absence means
    // "use the type's default height" -- UI-only, not persisted with the
    // preset.
    std::unordered_map<std::string, float> laneEditorHeights;
    // The resize grip is handled from its screen rectangle instead of as an
    // overlapping ImGui item. This keeps the editor canvas/child window from
    // stealing the active id after the drag has started.
    std::string resizingLaneId;
    // Lane ids repeat between timelines, and the lanes of several timelines
    // can show at once (the rows of an unfolded macro track): what goes in
    // resizingLaneId is this tag (which timeline's lanes are being drawn)
    // followed by the lane's key, so one handle resizes one lane.
    std::string laneKeyTag;
    // The lane whose in or out point is being dragged (keyed as
    // resizingLaneId), and which of the two.
    std::string windowDragLaneId;
    bool windowDragOut = false;
    float laneResizeStartMouseY = 0.0f;
    float laneResizeStartHeight = 0.0f;
    bool clipEditorOpen = false;
};
