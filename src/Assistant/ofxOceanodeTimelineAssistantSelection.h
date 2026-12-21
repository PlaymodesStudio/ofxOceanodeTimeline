//
//  ofxOceanodeTimelineAssistantSelection.h
//  ofxOceanodeTimeline
//
//  What the user has selected in a Timeline window, for the composition
//  assistant's context: the editor last focused publishes it every frame it
//  draws (ofxOceanodeTimelineController::draw). Header only.
//

#pragma once

#include "../Timeline/ofxOceanodeTimelineModel.h"
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace ofxOceanodeTimelineAssistant {

struct Selection {
    ofxOceanodeTimelineRef ref;
    bool valid = false;
    std::set<std::string> trackIds;
    std::set<std::pair<std::string, std::string>> clips;   // track id, clip id
};
inline Selection& publishedSelection() { static Selection selection; return selection; }

// Undo steps the assistant recorded (ofxOceanodeTimelineAssistantEdits.h), for
// the editor's undo order: a timeline's sequence, or nullptr for the global
// transport's settings. The Timeline window showing that timeline takes them,
// so Cmd+Z there undoes the assistant's request.
inline std::vector<const ofxOceanodeTimelineSequence*>& recordedSteps() {
    static std::vector<const ofxOceanodeTimelineSequence*> steps;
    return steps;
}
// Bumped whenever the assistant replaces content an editor may hold indices
// into (a note selection): editors drop that state when it changes.
inline uint64_t& contentSerial() { static uint64_t serial = 0; return serial; }

}  // namespace ofxOceanodeTimelineAssistant
