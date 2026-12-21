#!/usr/bin/env python3
"""Linked clip chance (ofxOceanodeTimelineClip::chanceLink): a clip that follows another shares its roll and its
chance, so the two play or rest together on every start; the chance follows the leader's; setting the follower's
own chance unlinks it; no chains; saved and loaded."""
import timeline_regression as fixture

CASES = fixture.CASES.split('int main()')[0] + r'''
int main() {
    ofSeedRandom();
    ofxOceanodeContainer owner;
    owner.transport->setDriverMode(TransportDriverMode::External);
    ofParameter<float> hitValue("Hit",0,0,1), gapValue("Gap",0,0,1);
    ofxOceanodeParameter<float> hit, gap; hit.bindParameter(hitValue); gap.bindParameter(gapValue);
    owner.targets[hit.getEscapedName()]=&hit; owner.targets[gap.getEscapedName()]=&gap;
    TestTimeline model(&owner);
    model.setSchedulingEnabled(false);
    auto make=[&](const std::string& name, ofxOceanodeParameter<float>& p, double start, double length) {
        const auto t=model.createTrack(name);
        const auto b=model.addBinding(t,p);
        const auto c=model.createClip(t,name,start,length);
        const auto l=model.createLane(t,c,name,ofxOceanodeTimelineLaneType::Number);
        model.addBindingToLane(t,c,l,b); model.setClipNumber(t,c,l,0,0.5f);
        return std::make_pair(t,c);
    };
    const auto [hitTrack,hitClip]=make("Hit",hit,0,4);       // the hit: the whole loop
    const auto [gapTrack,gapClip]=make("Gap",gap,3,1);       // the gap around it: its last beat
    assert(model.setClipChance(hitTrack,hitClip,0.5f));
    assert(model.setClipChanceLink(gapTrack,gapClip,hitClip));
    assert(model.getClip(gapTrack,gapClip)->chance==0.5f);   // it took the leader's chance
    assert(!model.setClipChanceLink(hitTrack,hitClip,gapClip)); // no chains (the gap follows already)
    owner.transport->play();
    int played=0, together=0;
    for(int start=0;start<200;++start) {
        owner.transport->seekToBeat(3.5);                       // a new start: a new roll
        hitValue=0.9f; gapValue=0.9f; model.update(); model.applyAutomation();
        const bool h=std::abs(hitValue.get()-0.5f)<1e-4f, g=std::abs(gapValue.get()-0.5f)<1e-4f;
        together+=(h==g); played+=h;
    }
    assert(together==200);
    assert(played>70 && played<130);
    // The leader's chance: the follower's too.
    model.setClipChance(hitTrack,hitClip,0.25f);
    assert(model.getClip(gapTrack,gapClip)->chance==0.25f && model.getClip(gapTrack,gapClip)->chanceLink==hitClip);
    // Saved and loaded.
    const auto saved=model.toJson();
    model.fromJson(saved);
    assert(model.getClip(gapTrack,gapClip)!=nullptr && model.getClip(gapTrack,gapClip)->chanceLink==hitClip);
    // Its own chance set by hand: unlinked.
    model.setClipChance(gapTrack,gapClip,0.5f);
    assert(model.getClip(gapTrack,gapClip)->chanceLink.empty());
    model.setClipChance(hitTrack,hitClip,0.5f);
    int differ=0;
    for(int start=0;start<200;++start) {
        owner.transport->seekToBeat(3.5);
        hitValue=0.9f; gapValue=0.9f; model.update(); model.applyAutomation();
        differ+=(std::abs(hitValue.get()-0.5f)<1e-4f)!=(std::abs(gapValue.get()-0.5f)<1e-4f);
    }
    assert(differ>40);   // independent again (about half)
    std::cout<<"Clip chance links passed: shared roll ("<<played<<"/200 played together), leader's chance followed, no chains, saved/loaded, unlinked by hand.\n";
    return 0;
}
'''

if __name__ == '__main__':
    fixture.main(cases=CASES)
