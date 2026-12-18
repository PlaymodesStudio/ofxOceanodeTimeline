#!/usr/bin/env python3
"""Adjacent clips of one instrument share its voices as one clip does.

A chord in the next clip takes the voices that are free, not the ones the
chord before it still holds (whose releases then ring out at their own
pitch). With too few voices, a note taking a voice right where the previous
clip's note ends opens after the retrigger gap, so the instrument sees a new
note instead of a held gate whose pitch jumps."""
import timeline_regression as fixture

CASES = fixture.CASES.split('int main()')[0] + r'''
struct Rig {
    ofxOceanodeContainer owner;
    ofParameter<std::vector<float>> pitches{"Pitch",std::vector<float>(12,60),{0},{127}}, gates{"Gate",std::vector<float>(12,0),{0},{1}};
    ofxOceanodeParameter<std::vector<float>> pt,gt;
    std::unique_ptr<TestTimeline> model;
    std::string track,group,a,b,la,lb;
    Rig(int voices, bool octaves){
        owner.transport->setDriverMode(TransportDriverMode::FrameStep);
        pt.bindParameter(pitches); gt.bindParameter(gates);
        owner.targets[pt.getEscapedName()]=&pt; owner.targets[gt.getEscapedName()]=&gt;
        model=std::make_unique<TestTimeline>(&owner); model->setSchedulingEnabled(false);
        track=model->createTrack("Pad");
        auto pb=model->addBinding(track,pt),gb=model->addBinding(track,gt);
        group=model->createNoteGroup(track,"Notes",pb,gb,"");
        a=model->createNoteGroupClip(track,group,"A",0,4,&la);
        b=model->createNoteGroupClip(track,group,"B",4,4,&lb);
        assert(model->setNoteGroupVoices(track,group,voices));
        std::vector<ofxOceanodeTimelinePianoNote> chord;
        const int keys[6]={72,29,41,53,54,56};
        for(int k:keys) chord.push_back({0,4,k,0.8f,1});
        for(auto* id:{&a,&b}){
            model->getClip(track,*id)->repeatContent=false;
            auto* lane=model->getLane(track,*id,id==&a?la:lb);
            lane->pianoNotes=chord;
            if(octaves){ lane->randomOctave=0.5f; lane->randomOctaveRange=2; lane->randomOctaveDirection=1; }
        }
        model->setLoop(true,0,8);
    }
    void step(){ owner.transport->advanceFrameStep(0.03125); owner.transport->latchFrameState(); model->update(); }
    double beat(){ return std::fmod(owner.transport->getState().beatPosition,8.0); }
};
int main(){
    ofSeedRandom();
    {
        // Twelve voices: clip B's chord on the six voices clip A left free; A's
        // voices close and keep their pitch through B, and the other way round
        // after the loop wraps.
        Rig rig(12,true);
        rig.owner.transport->play(); rig.owner.transport->latchFrameState(); rig.model->update();
        std::vector<float> pitch(12,60.0f), gate(12,0.0f);
        int inA=0,inB=0;
        for(int i=0;i<1200;++i){
            rig.step();
            auto p=rig.pitches.get(), g=rig.gates.get();
            assert(p.size()>=12 && g.size()>=12);
            const double beat=rig.beat();
            if(beat>0.2 && beat<3.8){ for(int v=0;v<6;++v) assert(g[v]>0.0f); for(int v=6;v<12;++v) assert(g[v]==0.0f); ++inA; }
            if(beat>4.2 && beat<7.8){ for(int v=0;v<6;++v) assert(g[v]==0.0f); for(int v=6;v<12;++v) assert(g[v]>0.0f); ++inB; }
            // A voice's pitch only moves where its gate opens.
            for(int v=0;v<12;++v){
                if(p[v]!=pitch[v] && rig.owner.transport->getState().beatPosition>0.1) assert(g[v]>0.0f && gate[v]<=0.0f);
                pitch[v]=p[v]; gate[v]=g[v];
            }
        }
        assert(inA>100 && inB>100);
    }
    {
        // Six voices: B's chord has to take A's voices; each closes for the
        // retrigger gap at the clip boundary, then opens on B's note.
        Rig rig(6,false);
        rig.owner.transport->play(); rig.owner.transport->latchFrameState(); rig.model->update();
        std::vector<float> gate(12,0.0f);
        int reopened=0;
        for(int i=0;i<400;++i){
            rig.step();
            auto g=rig.gates.get();
            const double position=rig.owner.transport->getState().beatPosition;
            for(int v=0;v<6;++v){
                if(position>3.5 && position<4.6 && g[v]>0.0f && gate[v]<=0.0f) ++reopened;
                gate[v]=g[v];
            }
        }
        assert(reopened==6);
    }
    std::cout<<"Piano adjacent clips voices passed: the next clip's chord takes the free voices.\n";
}
'''
fixture.main(cases=CASES)
