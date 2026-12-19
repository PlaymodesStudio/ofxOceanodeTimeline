//
//  ofxOceanodeTimelineAudioGraph.h
//  ofxOceanodeTimeline
//
//  Channel tracks (docs/daw-channels-plan.md): a track that owns an
//  instrument node and the audio path from it to a mixer strip. The timeline
//  knows nothing of audio: an audio addon (ofxOceanodeSuperCollider) builds
//  and reads that path through this interface, and registers itself with
//  setProvider() when it is in the project. With no provider the channel
//  menus are not shown and nothing else changes.
//
//  The patch is the only record of a channel: the track keeps its
//  instrument node (ofxOceanodeTimelineTrack::channelSource) and the
//  provider reads the rest from the connections when it is asked.
//
//  Header only, like the rest of the timeline's optional hooks.
//

#pragma once

#include "ofColor.h"
#include "ofJson.h"
#include <functional>
#include <string>
#include <vector>

class ofxOceanodeContainer;
class ofxOceanodeNodeModel;
class ofxOceanodeAbstractParameter;

// A node type the timeline can make a channel from (or, later, put in one).
struct ofxOceanodeTimelineAudioModel {
    enum class Role { Instrument, Drum, Effect };
    std::string name;      // its registry name, as createNodeFromName takes it
    std::string label;     // what the menu shows
    std::string category;  // the menu's submenu ("Analog", "Percussion/808"...); empty: top level
    Role role = Role::Instrument;
};

class ofxOceanodeTimelineAudioGraphProvider {
public:
    virtual ~ofxOceanodeTimelineAudioGraphProvider() = default;

    // What "+ Track > Instrument" offers on `canvas` (whose registry it is).
    virtual std::vector<ofxOceanodeTimelineAudioModel> audioModels(ofxOceanodeContainer& canvas) = 0;

    // Makes a node of `model` as a new channel of `canvas`: inside its Song
    // macro (made the first time, with the mixer and the output it needs,
    // `channels` wide: the project's channel count),
    // playing into a new mixer strip named `name`, of `color`. Called during
    // the root update, never while a canvas draws. Each container it changes
    // gets its own canvas edit. Returns the new node's model, ready to be
    // played (asked for its timeline instrument), or nullptr with `error` set.
    virtual ofxOceanodeNodeModel* createChannel(ofxOceanodeContainer& canvas, const std::string& model,
                                                const std::string& name, const ofColor& color, int channels,
                                                std::string& error) = 0;

    // The node that makes the sound of what createChannel returned: itself,
    // or the synth behind a node the notes go through first (a Piano Roll
    // node). The channel's chain, strip and meter start from it.
    virtual ofxOceanodeNodeModel* soundSource(ofxOceanodeNodeModel& node) { return &node; }

    // The mixer strip `source` plays into, found by following the patch: it
    // takes this name and colour. False when the path reaches no mixer.
    virtual bool setChannelStrip(ofxOceanodeNodeModel& source, const std::string& name, const ofColor& color) = 0;

    // The nodes `source`'s audio goes through on its way to a mixer, in
    // signal order, starting with `source` itself (the track graph's
    // pads). Default: `source` alone.
    virtual std::vector<ofxOceanodeNodeModel*> channelChain(ofxOceanodeNodeModel& source) { return {&source}; }
    // The mixer that path reaches (the panel's last pad opens its window);
    // nullptr when none.
    virtual ofxOceanodeNodeModel* channelMixer(ofxOceanodeNodeModel& /*source*/) { return nullptr; }
    // The level of the strip `source` reaches (0..1 nominal, up to 2), for a
    // track's meter; negative when it reaches none. Asked each frame while a
    // meter shows: keep it cheap.
    virtual float channelLevel(ofxOceanodeNodeModel& /*source*/) { return -1.0f; }

    // A Wave track as a channel: a node in the Song macro that plays only the
    // track keyed `waveTrackKey` (its timeline's time source id, "|", its id)
    // into a new mixer strip. nullptr with `error` empty: nothing needed (a
    // node already plays that track, as a hand-patched mix does).
    virtual ofxOceanodeNodeModel* createWaveChannel(ofxOceanodeContainer& /*canvas*/, const std::string& /*waveTrackKey*/,
                                                    const std::string& /*name*/, const ofColor& /*color*/,
                                                    int /*channels*/, std::string& /*error*/) {
        return nullptr;
    }

    // Effects (the track graph's "+" and its pads' x). Called during
    // the root update, in a canvas edit of the nodes' container.
    // A node of `model` right after `after` in its chain: `after` feeds it,
    // and it feeds what `after` fed. The new node, or nullptr with `error`.
    virtual ofxOceanodeNodeModel* insertEffect(ofxOceanodeNodeModel& /*after*/, const std::string& /*model*/,
                                               std::string& error) {
        error = "This audio addon cannot insert effects.";
        return nullptr;
    }
    // `effect` moved right after `after` in its chain (the panel's drag): out
    // of its place (what fed it feeds what it fed), then in after `after`.
    virtual bool moveEffect(ofxOceanodeNodeModel& /*effect*/, ofxOceanodeNodeModel& /*after*/, std::string& error) {
        error = "This audio addon cannot move effects.";
        return false;
    }
    // `node` (a chain's synth or one of its effects) replaced by a node of
    // `model`, in its place: its cables (audio, and a synth's note inputs by
    // role) and the values whose names match go to the new one, which is
    // prepared as a new channel's would be (`channels` wide). `moved` is told
    // each parameter carried over, old then new, before the old node goes.
    // The new node, or nullptr with `error`.
    virtual ofxOceanodeNodeModel* replaceNode(ofxOceanodeNodeModel& /*node*/, const std::string& /*model*/, int /*channels*/,
            const std::function<void(ofxOceanodeAbstractParameter& from, ofxOceanodeAbstractParameter& to)>& /*moved*/,
            std::string& error) {
        error = "This audio addon cannot replace nodes.";
        return nullptr;
    }
    // The channel count of `source`'s graph: its synth, its effects and its
    // mixer, as far as they have one and no cable sets it. False when nothing
    // took it. Called during the root update.
    virtual bool setChannelWidth(ofxOceanodeNodeModel& /*source*/, int /*channels*/) { return false; }
    // `effect` out of its chain (what fed it feeds what it fed) and deleted.
    // False with `error` when it is not a plain link of a chain.
    virtual bool removeEffect(ofxOceanodeNodeModel& /*effect*/, std::string& error) {
        error = "This audio addon cannot remove effects.";
        return false;
    }

    // Mixer strips, by index in channelMixer's strips (Delete and Duplicate
    // track, and their undo). The strip `source` plays into (-1: none).
    virtual int channelStrip(ofxOceanodeNodeModel& /*source*/) { return -1; }
    virtual int stripCount(ofxOceanodeNodeModel& /*mixer*/) { return 0; }
    // A strip's settings (name, colour, fader, sends...), to put back later.
    virtual bool stripState(ofxOceanodeNodeModel& /*mixer*/, int /*index*/, ofJson& /*state*/) { return false; }
    virtual bool setStripState(ofxOceanodeNodeModel& /*mixer*/, int /*index*/, const ofJson& /*state*/) { return false; }
    // Strip `index` taken out (the ones after it move up, with their
    // sources), or a new one put in at `index` with `state` (the ones from
    // there move down). Outside any canvas edit: the timeline's undo puts
    // them back around the canvas edits it steps.
    virtual bool removeStrip(ofxOceanodeNodeModel& /*mixer*/, int /*index*/) { return false; }
    virtual bool insertStrip(ofxOceanodeNodeModel& /*mixer*/, int /*index*/, const ofJson& /*state*/) { return false; }
    // Delete track: `source`'s graph (its track macro, or its loose synth
    // and effects) and the notes' node feeding it, deleted in one canvas edit
    // of the mixer's canvas. Its strip stays (removeStrip). False with `error`.
    virtual bool removeChannel(ofxOceanodeNodeModel& /*source*/, std::string& error) {
        error = "This audio addon cannot delete a track's graph.";
        return false;
    }
    // Duplicate track: `source`'s graph and notes' node copied (with the
    // cables between them) into a new strip named `name`, of `color`, with
    // the old strip's settings. `copies` is told each copied node of the
    // mixer's canvas, old then new. The copy's sound source, or nullptr with
    // `error`.
    virtual ofxOceanodeNodeModel* duplicateChannel(ofxOceanodeNodeModel& /*source*/, const std::string& /*name*/,
                                                   const ofColor& /*color*/,
                                                   std::vector<std::pair<ofxOceanodeNodeModel*, ofxOceanodeNodeModel*>>& /*copies*/,
                                                   std::string& error) {
        error = "This audio addon cannot copy a track's graph.";
        return nullptr;
    }
};

namespace ofxOceanodeTimelineAudioGraph {
    // One provider for the process: an inline function's static, so every
    // translation unit (and the audio addon) shares it whatever the setup order.
    inline ofxOceanodeTimelineAudioGraphProvider*& providerSlot() {
        static ofxOceanodeTimelineAudioGraphProvider* provider = nullptr;
        return provider;
    }
    inline void setProvider(ofxOceanodeTimelineAudioGraphProvider* provider) { providerSlot() = provider; }
    inline ofxOceanodeTimelineAudioGraphProvider* provider() { return providerSlot(); }
}
