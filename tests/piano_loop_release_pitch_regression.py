#!/usr/bin/env python3
"""A voice releasing across the timeline loop wrap keeps the pitch it played.

After the wrap a voice that has not opened a note of the new pass is still
releasing its last note: its pitch must not move to the note it will play
later in this pass (the slot's first note, or what random deviation rolls for
this pass), or a long release is heard jumping to another pitch."""
import timeline_regression as fixture

CASES = fixture.CASES.split('int main()')[0] + r'''
struct Rig {
    ofxOceanodeContainer owner;
    ofParameter<std::vector<float>> pitches{"Pitch",{60},{0},{127}}, gates{"Gate",{0},{0},{1}};
    ofxOceanodeParameter<std::vector<float>> pt,gt;
    std::unique_ptr<TestTimeline> model;
    std::string track,group,clip,lane;
    Rig(int voices){
        owner.transport->setDriverMode(TransportDriverMode::FrameStep);
        pt.bindParameter(pitches); gt.bindParameter(gates);
        owner.targets[pt.getEscapedName()]=&pt; owner.targets[gt.getEscapedName()]=&gt;
        model=std::make_unique<TestTimeline>(&owner); model->setSchedulingEnabled(false);
        track=model->createTrack("Pad");
        auto pb=model->addBinding(track,pt),gb=model->addBinding(track,gt);
        group=model->createNoteGroup(track,"Notes",pb,gb,"");
        clip=model->createNoteGroupClip(track,group,"Phrase",0,4,&lane);
        assert(model->setNoteGroupVoices(track,group,voices));
        model->getClip(track,clip)->repeatContent=false;
        model->setLoop(true,0,4);
    }
    void update(){ owner.transport->latchFrameState(); model->update(); }
};
int main(){
    ofSeedRandom();
    {
        // One voice, two notes: after the wrap the voice keeps the second
        // note's pitch until the first opens again.
        Rig rig(1);
        rig.model->getLane(rig.track,rig.clip,rig.lane)->pianoNotes={{1,1,60,0.8f,1},{3,0.5,72,0.8f,1}};
        rig.owner.transport->play(); rig.update();
        int checked=0;
        for(int i=0;i<400;++i){
            rig.owner.transport->advanceFrameStep(0.03125); rig.update();
            // (The transport's beat runs on; the timeline wraps it into the loop.)
            const double position=rig.owner.transport->getState().beatPosition;
            const double beat=std::fmod(position,4.0);
            if(position>4.0 && beat>0.1 && beat<0.9){ assert(rig.pitches.get().at(0)==72.0f); ++checked; }
            if(position<4.0 && beat>0.1 && beat<0.9) assert(rig.pitches.get().at(0)==60.0f);
            if(beat>1.1 && beat<2.9) assert(rig.pitches.get().at(0)==60.0f);
        }
        assert(checked>20);
    }
    {
        // Two chords on four voices, each note rolled an octave up or not on
        // every pass: a voice's pitch only moves when its gate opens.
        Rig rig(4);
        auto* lane=rig.model->getLane(rig.track,rig.clip,rig.lane);
        lane->pianoNotes={{0,2,60,0.8f,1},{0,2,64,0.8f,1},{2,2,67,0.8f,1},{2,2,71,0.8f,1}};
        lane->randomOctave=0.5f; lane->randomOctaveRange=2; lane->randomOctaveDirection=1;
        rig.owner.transport->play(); rig.update();
        std::vector<float> pitch=rig.pitches.get(), gate=rig.gates.get();
        pitch.resize(4,60.0f); gate.resize(4,0.0f);
        int moves=0;
        for(int i=0;i<3000;++i){
            rig.owner.transport->advanceFrameStep(0.03125); rig.update();
            auto p=rig.pitches.get(), g=rig.gates.get();
            assert(p.size()>=4 && g.size()>=4);
            for(size_t v=0;v<4;++v){
                if(p[v]!=pitch[v]){ assert(g[v]>0.0f && gate[v]<=0.0f); ++moves; }
                pitch[v]=p[v]; gate[v]=g[v];
            }
        }
        assert(moves>8); // the deviation did roll different octaves
    }
    std::cout<<"Piano loop release pitch passed: a releasing voice keeps its pitch across the loop wrap.\n";
}
'''
fixture.main(cases=CASES)
