//
//  ofxOceanodeTimelineAssistantProvider.h
//  ofxOceanodeTimeline
//
//  What an audio addon tells the composition assistant (docs/assistant.md).
//  The timeline knows nothing of sound: an addon such as
//  ofxOceanodeSuperCollider registers one provider with setProvider() and
//  adds its node notes, its mixer as text, its sample libraries and the
//  sound sources it can search (Splice, Freesound). With no
//  provider the assistant still reads the timeline, names nodes from the
//  saved patch and lists node controls generically.
//
//  Header only, like the timeline's other optional hooks
//  (ofxOceanodeTimelineAudioGraph.h).
//

#pragma once

#include "ofJson.h"
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

class ofxOceanodeNodeModel;
class ofAbstractParameter;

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

    // ---- Building sound (phase 3): what the assistant may set ----
    // A window control of `node` by its saved key (a Box keeps most of its
    // sound in its window, not on the node): the real parameter, so setting
    // it is what typing in the window does. pad 0: the node's own; 1..: a
    // kit pad's. nullptr: none (the node's own parameters are tried next).
    virtual ofAbstractParameter* soundControl(ofxOceanodeNodeModel& /*node*/, const std::string& /*key*/, int /*pad*/) { return nullptr; }
    virtual std::vector<std::string> soundControlKeys(ofxOceanodeNodeModel& /*node*/, int /*pad*/) { return {}; }
    // A kit's pad count (0: not a kit), and a sample file onto one of its pads
    // (`previous`: what it played). False with `error`.
    virtual int kitPads(ofxOceanodeNodeModel& /*node*/) { return 0; }
    // A node that plays a pattern of its own (a step sequencer Box): one of
    // its tracks set from `request` (plain values: track, type, steps, beats,
    // steps_per_beat, sample, name, mute, volume, swing). `result`: what is
    // there now; `undo` puts it back. False with `error` (empty: not such a node).
    virtual bool setStepPattern(ofxOceanodeNodeModel& /*node*/, const nlohmann::json& /*request*/, std::string& /*result*/,
                                std::string& /*error*/, std::function<void()>& /*undo*/) { return false; }
    // How many pads the kit can have (loadSample onto a pad past its last adds the pads up to it).
    virtual int kitPadLimit(ofxOceanodeNodeModel& node) { return kitPads(node); }
    virtual bool loadSample(ofxOceanodeNodeModel& /*node*/, int /*pad*/, const std::string& /*path*/, std::string& /*previous*/,
                            std::string& error) {
        error = "No audio addon loads samples.";
        return false;
    }
    // A synth's modulation matrix: its target names in order (empty: none),
    // its source names, and one route set (`previous`: its amount before).
    virtual std::vector<std::string> routeTargets(ofxOceanodeNodeModel& /*node*/) { return {}; }
    virtual std::vector<std::string> routeSources(ofxOceanodeNodeModel& /*node*/) { return {}; }
    virtual bool setRoute(ofxOceanodeNodeModel& /*node*/, int /*source*/, int /*target*/, float /*amount*/, float& /*previous*/) { return false; }
    // One strip of a mixer changed by named settings in musical units
    // ("level" "-3 dB", "duck_by" "Kick"...). `result`: what changed and the
    // strip as it is now; `undo` puts the mixer back. False with `error`,
    // nothing changed.
    virtual bool editMixer(ofxOceanodeNodeModel& /*mixer*/, const std::string& /*strip*/,
                           const std::vector<std::pair<std::string, std::string>>& /*settings*/,
                           std::function<void()>& /*undo*/, std::string& /*result*/, std::string& error) {
        error = "No audio addon edits this mixer.";
        return false;
    }

    // ---- Hearing (phase 4): an offline render of a range, to measure ----
    // Starts a render of [inBeat, outBeat) of the timeline to `path` (a .wav;
    // with `stems`, each mixer strip beside it as <name>_<stem>.wav). It takes
    // over the transport until it ends. False with `error`.
    virtual bool startRender(const std::string& /*timelineName*/, double /*inBeat*/, double /*outBeat*/, double /*beatsPerBar*/,
                             float /*bpm*/, bool /*stems*/, const std::string& /*path*/, std::string& error) {
        error = "No audio addon renders in this build.";
        return false;
    }
    // Whether the render ended; then `ok` and what it said.
    virtual bool renderEnded(bool& ok, std::string& message) { ok = false; message = "No render."; return true; }
    // Stops a running render and gives the transport back.
    virtual void cancelRender() {}

    // Folders of sounds to search, best first (rank 0 first).
    struct LibraryRoot {
        std::string path;   // absolute
        std::string label;  // how results name it
        int rank = 0;
    };
    virtual std::vector<LibraryRoot> sampleRoots() { return {}; }

    // ---- Sound sources beyond the folders: the user's Splice library, freesound.org ----
    // Work that takes a moment (a database read, a web request, a download):
    // the addon fills it on a worker and sets `done` last; the assistant
    // polls it every frame. A job may outlive the request that asked for it.
    struct SoundJob {
        std::atomic<bool> done{false};
        std::string text;    // search: the listing; fetch: the file's absolute path
        std::string note;    // fetch: what to tell the user (a licence, a credit)
        std::string error;   // "" when it worked
    };
    // The sources there are ("splice", "freesound"); none: no such tools.
    virtual std::vector<std::string> soundSources() { return {}; }
    // A search of one source. `query`: text (words), type ("oneshot", "loop"
    // or ""), bpm (0 any), key ("" any, "F#", "Am"), max_seconds (0 any),
    // page (1..). Each listed sound has an id ("splice:123", "freesound:456").
    virtual std::shared_ptr<SoundJob> searchSounds(const std::string& /*source*/, const nlohmann::json& /*query*/) { return nullptr; }
    // A listed sound made a file of this app's sample folder (downloaded,
    // or copied out of the Splice folder). nullptr: unknown id.
    virtual std::shared_ptr<SoundJob> fetchSound(const std::string& /*id*/) { return nullptr; }
};

namespace ofxOceanodeTimelineAssistantProviders {
    inline ofxOceanodeTimelineAssistantProvider*& providerSlot() {
        static ofxOceanodeTimelineAssistantProvider* provider = nullptr;
        return provider;
    }
    inline void setProvider(ofxOceanodeTimelineAssistantProvider* provider) { providerSlot() = provider; }
    inline ofxOceanodeTimelineAssistantProvider* provider() { return providerSlot(); }
}
