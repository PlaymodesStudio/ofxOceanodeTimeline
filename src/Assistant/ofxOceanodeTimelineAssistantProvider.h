//
//  ofxOceanodeTimelineAssistantProvider.h
//  ofxOceanodeTimeline
//
//  What an audio addon tells the composition assistant (docs/assistant.md).
//  The timeline knows nothing of sound: an addon such as
//  ofxOceanodeSuperCollider registers one provider with setProvider() and
//  adds its node notes, its mixer as text and its sample libraries. With no
//  provider the assistant still reads the timeline, names nodes from the
//  saved patch and lists node controls generically.
//
//  Header only, like the timeline's other optional hooks
//  (ofxOceanodeTimelineAudioGraph.h).
//

#pragma once

#include <map>
#include <string>
#include <vector>

class ofxOceanodeNodeModel;

class ofxOceanodeTimelineAssistantProvider {
public:
    virtual ~ofxOceanodeTimelineAssistantProvider() = default;

    // Knowledge files (absolute paths of Markdown files), read when a
    // conversation starts and put in its cached prefix, in this order:
    // node notes, library notes.
    virtual std::vector<std::string> knowledgeFiles() { return {}; }

    // A mixer node as text: strips with level in dB, pan, mute/solo, sends,
    // sidechain, adapt mode, inserts that are on; only what differs from a
    // fresh strip. `trackOfStrip` names the timeline track that plays each
    // track strip (index from 0). Empty: not a mixer this addon knows.
    virtual std::string describeMixer(ofxOceanodeNodeModel& /*mixer*/, const std::map<int, std::string>& /*trackOfStrip*/) {
        return "";
    }

    // What a node's parameters do not show (a Box's window: oscillators,
    // filters, envelopes, matrix routes, a kit's pads), added after the
    // generic listing of its parameters. Empty: nothing more.
    virtual std::string describeNode(ofxOceanodeNodeModel& /*node*/) { return ""; }

    // Folders of sounds to search, best first (rank 0 first).
    struct LibraryRoot {
        std::string path;   // absolute
        std::string label;  // how results name it
        int rank = 0;
    };
    virtual std::vector<LibraryRoot> sampleRoots() { return {}; }
};

namespace ofxOceanodeTimelineAssistantProviders {
    inline ofxOceanodeTimelineAssistantProvider*& providerSlot() {
        static ofxOceanodeTimelineAssistantProvider* provider = nullptr;
        return provider;
    }
    inline void setProvider(ofxOceanodeTimelineAssistantProvider* provider) { providerSlot() = provider; }
    inline ofxOceanodeTimelineAssistantProvider* provider() { return providerSlot(); }
}
