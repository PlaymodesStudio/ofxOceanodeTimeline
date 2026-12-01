#!/usr/bin/env python3
"""Lane in/out points, the piano roll's chance curve, a Wave track's filter and
snapping inside stretched clips."""
import timeline_regression as fixture
from of_environment import of_root

CASES = fixture.CASES.split('int main()')[0] + r'''
#include "Controls/Editors/ofxOceanodeTimelineLaneEditorUi.h"
struct FilterProbe : ofxOceanodeTimelineWaveAudioProvider {
    int type = -1; float hz = 0, resonance = -1; bool filterFirst = false, filterSeen = false;
    void setWaveClipFilter(const std::string&, const std::string&, int t, float h, float r) override {
        type = t; hz = h; resonance = r; filterSeen = true;
    }
    void updateWaveClip(const std::string&, const std::string&, const std::string&,
        float, float, int, double, double, double, double, float, bool, float,
        bool, bool, bool) override { filterFirst = filterSeen; filterSeen = false; }
    void releaseWaveClip(const std::string&, const std::string&) override {}
};
int main() {
    ofSeedRandom();
    ofxOceanodeContainer owner;
    owner.transport->setDriverMode(TransportDriverMode::FrameStep);
    ofParameter<float> output("Output",0,0,1), heldOutput("Held",0,0,1);
    ofxOceanodeParameter<float> target, heldTarget;
    target.bindParameter(output); heldTarget.bindParameter(heldOutput);
    owner.targets[target.getEscapedName()]=&target; owner.targets[heldTarget.getEscapedName()]=&heldTarget;
    TestTimeline model(&owner); model.setSchedulingEnabled(false);
    using Type=ofxOceanodeTimelineLaneType;
    auto at=[&](double beat) { owner.transport->seekToBeat(beat); owner.transport->play(); model.update(); model.applyAutomation(); };

    // ---- In and out points: a window over the clip. Outside it a step lane
    // rests and a number lane holds; the content does not move.
    const auto t=model.createTrack("Window"), bind=model.addBinding(t,target), heldBind=model.addBinding(t,heldTarget);
    const auto c=model.createClip(t,"Clip",4,8);
    const auto l=model.createLane(t,c,"Steps",Type::Step), n=model.createLane(t,c,"Number",Type::Number);
    model.addBindingToLane(t,c,l,bind); model.addBindingToLane(t,c,n,heldBind);
    {
        auto& lane=*model.getLane(t,c,l);
        lane.stepCount=8; lane.beatsPerStep=1; lane.step.steps={{0,8,"",1,1}};
        model.setClipNumber(t,c,n,0,0.8f);
    }
    at(5); const float playing=output; assert(playing>0); near(heldOutput,0.8f);
    assert(!ofxOceanodeTimelineLaneHasWindow(*model.getLane(t,c,l)));
    for(const auto& id:{l,n}) { model.getLane(t,c,id)->windowInBeats=2; model.getLane(t,c,id)->windowOutBeats=6; }
    double from=0,to=0; ofxOceanodeTimelineLaneWindow(*model.getClip(t,c),*model.getLane(t,c,l),from,to);
    near(from,6); near(to,10);
    at(5); near(output,0); heldOutput=0.3f; at(5.5); near(heldOutput,0.3f);   // before In: rest / hold
    at(7); near(output,playing); near(heldOutput,0.8f);                       // inside
    at(10.5); near(output,0);                                                // past Out, still in the clip
    // An out point past the clip's end is the clip's end.
    model.getLane(t,c,l)->windowOutBeats=100; ofxOceanodeTimelineLaneWindow(*model.getClip(t,c),*model.getLane(t,c,l),from,to);
    near(to,12); model.getLane(t,c,l)->windowOutBeats=6;
    // Saved, and absent in older files.
    const auto saved=model.toJson(); model.fromJson(saved);
    near(model.getLane(t,c,l)->windowInBeats,2); near(model.getLane(t,c,l)->windowOutBeats,6);
    auto legacy=saved;
    for(auto& tr:legacy["tracks"]) for(auto& cl:tr["clips"]) for(auto& ln:cl["lanes"]) { ln.erase("windowIn"); ln.erase("windowOut"); }
    model.fromJson(legacy); assert(!ofxOceanodeTimelineLaneHasWindow(*model.getLane(t,c,l)));
    model.fromJson(saved);
    // Split at 9 (5 into the clip): the points stay where they are on the timeline.
    const auto right=model.splitClip(t,c,9); assert(!right.empty());
    const auto& rightLane=model.getClip(t,right)->lanes.front();
    near(rightLane.windowInBeats,0); near(rightLane.windowOutBeats,1);
    at(9.5); near(output,playing); at(10.5); near(output,0); at(7); near(output,playing); at(5); near(output,0);
    // Reverse swaps the ends: [2, 5) of a 5 beat clip becomes [0, 3).
    assert(model.reverseClip(t,c));
    near(model.getLane(t,c,l)->windowInBeats,0); near(model.getLane(t,c,l)->windowOutBeats,3);
    // Stretching the clip to twice its length stretches the window with it.
    assert(model.resizeClipEnd(t,c,10,ofxOceanodeTimelineEndEdit::Stretch));
    near(model.getLane(t,c,l)->windowInBeats,0); near(model.getLane(t,c,l)->windowOutBeats,6);
    model.removeTrack(t);

    // ---- The piano roll's chance curve multiplies each note's probability.
    ofParameter<float> pitchValue("Pitch",0,0,127), gateValue("Gate",0,0,1);
    ofxOceanodeParameter<float> pitch,gate; pitch.bindParameter(pitchValue); gate.bindParameter(gateValue);
    owner.targets[pitch.getEscapedName()]=&pitch; owner.targets[gate.getEscapedName()]=&gate;
    const auto pt=model.createTrack("Piano"), pb=model.addBinding(pt,pitch), gb=model.addBinding(pt,gate);
    const auto group=model.createNoteGroup(pt,"Synth",pb,gb,"");
    std::string pl; const auto pc=model.createNoteGroupClip(pt,group,"Phrase",0,4,&pl);
    model.getLane(pt,pc,pl)->pianoNotes={{0,4,60,0.8f,1}};
    at(1); near(gateValue,1);
    near(ofxOceanodeTimelinePianoChanceAt(*model.getLane(pt,pc,pl),0),1);
    {
        auto& curve=ofxOceanodeTimelineEnsurePianoChanceCurve(*model.getLane(pt,pc,pl),4);
        assert(curve.curvePoints.size()==2 && curve.curvePoints[0].value==1);
        curve.curvePoints={{0,0.0f},{4,1.0f}}; curve.curveTensions.assign(1,{});
    }
    near(ofxOceanodeTimelinePianoChanceAt(*model.getLane(pt,pc,pl),0),0);
    near(ofxOceanodeTimelinePianoChanceAt(*model.getLane(pt,pc,pl),2),0.5f);
    near(ofxOceanodeTimelinePianoChanceAt(*model.getLane(pt,pc,pl),9),1);
    at(1); near(gateValue,0);                       // the note starts where the curve is 0
    model.getLane(pt,pc,pl)->pianoChanceCurve.front().curvePoints[0].value=1;
    at(1); near(gateValue,1);
    // Half way, about half the starts play.
    model.getLane(pt,pc,pl)->pianoChanceCurve.front().curvePoints={{0,0.5f},{4,0.5f}};
    int plays=0;
    for(int start=0;start<400;++start) { at(1); plays+=gateValue>0.5f; owner.transport->stop(); model.update(); }
    assert(plays>120 && plays<280);
    const auto pianoSaved=model.toJson(); model.fromJson(pianoSaved);
    assert(ofxOceanodeTimelineHasPianoChanceCurve(*model.getLane(pt,pc,pl)));
    near(ofxOceanodeTimelinePianoChanceAt(*model.getLane(pt,pc,pl),1),0.5f);
    auto pianoLegacy=pianoSaved;
    for(auto& tr:pianoLegacy["tracks"]) for(auto& cl:tr["clips"]) for(auto& ln:cl["lanes"]) ln.erase("pianoChanceCurve");
    model.fromJson(pianoLegacy); assert(!ofxOceanodeTimelineHasPianoChanceCurve(*model.getLane(pt,pc,pl)));
    model.fromJson(pianoSaved);
    // Split and reverse carry the curve with the notes.
    model.getLane(pt,pc,pl)->pianoChanceCurve.front().curvePoints={{0,0.0f},{4,1.0f}};
    const auto pianoRight=model.splitClip(pt,pc,2); assert(!pianoRight.empty());
    near(ofxOceanodeTimelinePianoChanceAt(model.getClip(pt,pianoRight)->lanes.front(),0),0.5f);
    near(ofxOceanodeTimelinePianoChanceAt(*model.getLane(pt,pc,pl),2),0.5f);
    // (The left part repeats: it keeps its 4 beat content, mirrored whole.)
    assert(model.reverseClip(pt,pc));
    near(ofxOceanodeTimelinePianoChanceAt(*model.getLane(pt,pc,pl),0),1);
    near(ofxOceanodeTimelinePianoChanceAt(*model.getLane(pt,pc,pl),3),0.25f);
    near(ofxOceanodeTimelinePianoChanceAt(*model.getLane(pt,pc,pl),4),0);
    model.removeTrack(pt);

    // ---- A Wave track's filter reaches the audio backend before each clip.
    FilterProbe audio; model.addWaveAudioProvider(&audio);
    const auto wt=model.createWaveTrack("Audio"); model.createClip(wt,"Sample",0,8);
    at(1); assert(audio.filterFirst && audio.type==0); near(audio.resonance,0); assert(std::abs(audio.hz-20000)<1);
    {
        auto& track=*model.getTrack(wt);
        track.waveFilterType=1; track.waveFilterCutoff=0.5f; track.waveFilterResonance=0.4f;
    }
    at(1); assert(audio.type==1); near(audio.resonance,0.4f);
    assert(std::abs(audio.hz-ofxOceanodeTimelineWaveFilter::cutoffHz(0.5f))<1 && std::abs(audio.hz-632.5f)<1);
    {
        auto& track=*model.getTrack(wt);
        track.waveFilterCutoffPoints={{0,0.0f},{8,1.0f}}; track.waveFilterCutoffTensions.assign(1,{});
        track.waveFilterCutoffAutomation=true;
    }
    at(4); assert(std::abs(audio.hz-ofxOceanodeTimelineWaveFilter::cutoffHz(0.5f))<2);
    at(2); assert(std::abs(audio.hz-ofxOceanodeTimelineWaveFilter::cutoffHz(0.25f))<2);
    model.getTrack(wt)->waveFilterCutoffAutomation=false;
    at(2); assert(std::abs(audio.hz-632.5f)<1);
    model.getTrack(wt)->waveFilterCutoffAutomation=true;
    const auto waveSaved=model.toJson(); model.fromJson(waveSaved);
    {
        const auto& track=*model.getTrack(wt);
        assert(track.waveFilterType==1 && track.waveFilterCutoffAutomation && !track.waveFilterResonanceAutomation);
        near(track.waveFilterCutoff,0.5f); near(track.waveFilterResonance,0.4f);
        assert(track.waveFilterCutoffPoints.size()==2 && track.waveFilterCutoffTensions.size()==1);
    }
    auto waveLegacy=waveSaved;
    for(auto& tr:waveLegacy["tracks"]) tr.erase("waveFilter");
    model.fromJson(waveLegacy); assert(model.getTrack(wt)->waveFilterType==0 && model.getTrack(wt)->waveFilterCutoff==1);
    model.removeWaveAudioProvider(&audio);

    // ---- Snapping inside a stretched clip stays on the timeline's grid.
    {
        ofxOceanodeTimelineClip clip; clip.startBeat=0; clip.durationBeats=8; clip.contentDurationBeats=4; clip.contentStretch=2;
        ofxOceanodeTimelineEditorView view(model,120,16,true,0.25);
        // Source beat 1.05 is timeline beat 2.1: the nearest 1/16 is 2.0, source beat 1.0.
        near(ofxOceanodeTimelineLaneEditorUi::snapSourceBeat(view,clip,1.05),1.0);
        // Source beat 0.3 is timeline 0.6 -> 0.5 -> source 0.25 (a 1/16 of the timeline is 1/32 of the source).
        near(ofxOceanodeTimelineLaneEditorUi::snapSourceBeat(view,clip,0.3),0.25);
        near(ofxOceanodeTimelineLaneEditorUi::snapSourceBeat(view,clip,0.10),0.125);   // timeline 0.2 -> 0.25
        near(ofxOceanodeTimelineLaneEditorUi::sourceGridBeats(clip,0.25),0.125);
        clip.contentStretch=1; clip.contentDurationBeats=8;
        near(ofxOceanodeTimelineLaneEditorUi::snapSourceBeat(view,clip,1.05),1.0);
    }
    std::cout<<"Lane window passed: in/out rests and holds, split, reverse, stretch, persistence; chance curve rolls, split, reverse, persistence; wave filter to the backend, curve, persistence; stretched snap.\n";
}
'''

if __name__ == '__main__':
    fixture.main(cases=CASES, extra_includes=[of_root() / "addons/ofxImGui/libs/imgui/src", of_root() / "addons/ofxImGui/src"])
