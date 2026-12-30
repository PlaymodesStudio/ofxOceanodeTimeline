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
#include <utility>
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
    // A node patched by hand whose sound reaches no strip: its audio out
    // routed to a new strip of a Mixer Pro in its canvas (one made, with its
    // output, when there is none). Cables from that out straight into an
    // output node go (the mixer's output takes over). In one canvas edit.
    virtual bool routeToMixer(ofxOceanodeNodeModel& /*source*/, const std::string& /*name*/, const ofColor& /*color*/,
                              int /*channels*/, std::string& error) {
        error = "No audio engine to route it.";
        return false;
    }

    // An instrument inside a track macro of its own, played by the timeline
    // directly: a notes node (a Timeline Piano Roll) is made beside the macro
    // and cabled to it through new Pitch, Gate and Velocity pins, as
    // createChannel makes a new track's. Returns that node (the track then
    // plays it); nullptr when the instrument takes none (a kit), with `error`
    // when it should have.
    virtual ofxOceanodeNodeModel* feedNotesThroughNode(ofxOceanodeNodeModel& /*instrument*/, std::string& /*error*/) { return nullptr; }

    // The nodes `source`'s audio goes through on its way to a mixer, in
    // signal order, starting with `source` itself (the track graph's
    // pads). Default: `source` alone.
    virtual std::vector<ofxOceanodeNodeModel*> channelChain(ofxOceanodeNodeModel& source) { return {&source}; }
    // Whether that path is a straight line (no split or merge on the way):
    // when not, the track graph says it is patched by hand.
    virtual bool channelPathPlain(ofxOceanodeNodeModel& /*source*/) { return true; }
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
    // ---- The mixer's structure: returns, groups, the master ----
    // kind: 0 a track strip, 1 a bus (a group), 2 an aux return, 3 the master.
    // The Song's mixer on `canvas` (made, with the Song, when `make`,
    // `channels` wide); nullptr when none. During the root update.
    virtual ofxOceanodeNodeModel* songMixer(ofxOceanodeContainer& /*canvas*/, bool /*make*/, int /*channels*/) { return nullptr; }
    // The Song macro's controls on `canvas`: routers inside it (pins on it)
    // the timeline reads each update. bpm (float): the tempo of the timeline
    // whose tracks it holds, both ways; trackSwitch (int vector): one value
    // per channel track in track order, 0 silences it (past the end: on).
    // pattern (int, from 1): the pattern the Song's timeline plays
    // (ofxOceanodeTimelineSequence::pattern), both ways.
    // The transpose (float, semitones) is the audio addon's own: it moves
    // the notes its notes' nodes pass on. Their Values; nullptr for one the
    // Song lacks (a Song made before them), all nullptr with no Song.
    // Never makes anything: cheap enough to ask each update.
    struct SongControls {
        ofxOceanodeAbstractParameter* bpm = nullptr;
        ofxOceanodeAbstractParameter* transpose = nullptr;
        ofxOceanodeAbstractParameter* trackSwitch = nullptr;
        ofxOceanodeAbstractParameter* pattern = nullptr;
    };
    virtual SongControls songControls(ofxOceanodeContainer& /*canvas*/) { return {}; }
    // A new bus or return at the end, named and coloured (a return: a shared
    // reverb, its reverb on and fully wet). Its index; -1 when it can't.
    virtual int addMixerStrip(ofxOceanodeNodeModel& /*mixer*/, int /*kind*/, const std::string& /*name*/,
                              const ofColor& /*color*/) { return -1; }
    virtual int mixerStripCount(ofxOceanodeNodeModel& /*mixer*/, int /*kind*/) { return 0; }
    // The order the mixer's window shows its track strips in (the timeline's
    // track order): only the view, no strip moves.
    virtual void setStripDisplayOrder(ofxOceanodeNodeModel& /*mixer*/, const std::vector<int>& /*order*/) {}
    // Selection both ways: the selected track's strip outlined in the mixer's
    // window (-1: none), and the track strip last clicked there (taken once).
    virtual void setHighlightedStrip(ofxOceanodeNodeModel& /*mixer*/, int /*index*/) {}
    virtual int takeClickedStrip(ofxOceanodeNodeModel& /*mixer*/) { return -1; }
    // The last bus or return out (undo), or back with its settings (redo).
    virtual bool removeLastMixerStrip(ofxOceanodeNodeModel& /*mixer*/, int /*kind*/) { return false; }
    virtual bool appendMixerStrip(ofxOceanodeNodeModel& /*mixer*/, int /*kind*/, const ofJson& /*state*/) { return false; }
    virtual bool mixerStripState(ofxOceanodeNodeModel& /*mixer*/, int /*kind*/, int /*index*/, ofJson& /*state*/) { return false; }
    // Where track strip `strip` plays: 0 the master, k bus k (1-based).
    virtual int stripOutput(ofxOceanodeNodeModel& /*mixer*/, int /*strip*/) { return 0; }
    virtual bool setStripOutput(ofxOceanodeNodeModel& /*mixer*/, int /*strip*/, int /*output*/) { return false; }
    // A strip's control by name ("Level", "Pan", "Mute", "Solo", "Send N",
    // "Reverb", "Reverb Mix", "Decay", "Size", "Predelay"; the master's
    // "Level"): its value and range, set it, and the parameter that automates
    // it (made on demand: use it at once, never keep it).
    struct StripControl { float value = 0.0f, minimum = 0.0f, maximum = 1.0f, reset = 0.0f; bool toggle = false; };
    virtual bool stripControl(ofxOceanodeNodeModel& /*mixer*/, int /*kind*/, int /*index*/, const std::string& /*control*/,
                              StripControl& /*out*/) { return false; }
    virtual bool setStripControl(ofxOceanodeNodeModel& /*mixer*/, int /*kind*/, int /*index*/, const std::string& /*control*/,
                                 float /*value*/) { return false; }
    virtual ofxOceanodeAbstractParameter* stripControlParameter(ofxOceanodeNodeModel& /*mixer*/, int /*kind*/, int /*index*/,
                                                                const std::string& /*control*/) { return nullptr; }
    // Mute tracks (ofxOceanodeTimelineMuteTracks.inl): a strip's mute gate, a
    // number parameter (0 open .. 1 silent) the timeline drives like any
    // other: made on demand and kept while its strip lives, never saved,
    // gliding by setStripMuteGlide (ms) in the audio. Best given a backend
    // that takes timestamped values (ofxOceanodeScheduling), so the gaps land
    // on the grid. nullptr: this mixer has none.
    virtual ofxOceanodeAbstractParameter* stripMuteGate(ofxOceanodeNodeModel& /*mixer*/, int /*kind*/, int /*index*/) { return nullptr; }
    virtual bool setStripMuteGlide(ofxOceanodeNodeModel& /*mixer*/, int /*kind*/, int /*index*/, float /*milliseconds*/) { return false; }
    // FX tracks (ofxOceanodeTimelineFxTracks.inl). An FX track's sound path:
    // the strips it targets write into the mixer's FX output `slot` instead
    // of the master; that output feeds a return node (a one-block bridge, so
    // the effects can play back into the same mixer) whose audio goes to a
    // dry strip and to each effect, each effect into a strip of its own. The
    // track crossfades between those strips with their mute gates.
    // The return, made beside `mixer` (its FX output made if need be,
    // `channels` wide), playing into a new strip named and coloured: the dry
    // one. During the root update, in one canvas edit. nullptr with `error`.
    virtual ofxOceanodeNodeModel* createFxReturn(ofxOceanodeNodeModel& /*mixer*/, int /*slot*/, const std::string& /*name*/,
                                                 const ofColor& /*color*/, int /*channels*/, std::string& error) {
        error = "This audio addon has no FX returns.";
        return nullptr;
    }
    // A new effect node of `model` fed by `fxReturn`, playing into a new
    // strip (an effect's: it rests closed until the track opens it).
    virtual ofxOceanodeNodeModel* addFxEffect(ofxOceanodeNodeModel& /*fxReturn*/, const std::string& /*model*/,
                                              const std::string& /*name*/, const ofColor& /*color*/, std::string& error) {
        error = "This audio addon has no FX returns.";
        return nullptr;
    }
    // An effect's nodes (`first` and the ones after it up to its strip)
    // deleted; its strip stays, unpatched, as an ordinary strip.
    virtual bool removeFxEffect(ofxOceanodeNodeModel& /*first*/, std::string& error) {
        error = "This audio addon has no FX returns.";
        return false;
    }
    // The strips (kind 0 a track, 1 a bus) that play into FX output `slot`
    // now: exactly these. Not saved: the timeline sets them again.
    virtual bool setFxRoutes(ofxOceanodeNodeModel& /*mixer*/, int /*slot*/, const std::vector<std::pair<int, int>>& /*strips*/) {
        return false;
    }
    // A number that changes each time `mixer` drops its routes by itself (a
    // preset loaded into it): the FX tracks set theirs again.
    virtual uint64_t fxRouteEpoch(ofxOceanodeNodeModel& /*mixer*/) { return 0; }
    // A strip's part in an FX track: 0 none, 1 dry, 2 an effect's.
    virtual bool setFxStripRole(ofxOceanodeNodeModel& /*mixer*/, int /*kind*/, int /*index*/, int /*role*/) { return false; }
    virtual bool setMixerStripLook(ofxOceanodeNodeModel& /*mixer*/, int /*kind*/, int /*index*/, const std::string& /*name*/,
                                   const ofColor& /*color*/) { return false; }
    // Its level, as channelLevel (negative: none).
    virtual float mixerStripLevel(ofxOceanodeNodeModel& /*mixer*/, int /*kind*/, int /*index*/) { return -1.0f; }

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
