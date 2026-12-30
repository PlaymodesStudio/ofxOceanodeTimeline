#!/usr/bin/env python3
"""Exercise the complete production controller with native core and headless ImGui.

Optional OCEANODE_TIMELINE_CAPTURE_DIR writes CPU-rendered PPM screenshots for
visual inspection. No GPU, audio backend or application window is required.
"""
import attachment_regression as native
from pathlib import Path

native.fixture.CASES = r'''
#include "ofxOceanodeTimeline.h"
#include "Nodes/ofxOceanodeNodeMacro.h"
// Inspect transient shell state only; all drawing and mutations use production code.
#define private public
#include "Controls/ofxOceanodeTimelineController.h"
#undef private
#include "imgui_internal.h"
#include "Controls/Editors/ofxOceanodeTimelineEditorUi.h"
#include "Controls/Editors/ofxOceanodeTimelinePianoRollEditor.h"
#include "Timeline/ofxOceanodeTimelineMidiFile.h"
#include <cstdlib>
class ClarityProbe : public ofxOceanodeNodeModel {
public:
    ClarityProbe() : ofxOceanodeNodeModel("Synth") {}
    ofParameter<float> pitch, gate, cutoff;
    void setup() override {
        addParameter(pitch.set("Pitch", 60, 0, 127));
        addParameter(gate.set("Gate", 0, 0, 1));
        addParameter(cutoff.set("Cutoff", 0.5, 0, 1));
    }
};
void capture(const char* name, unsigned char* atlas, int aw, int ah) {
    const char* folder = std::getenv("OCEANODE_TIMELINE_CAPTURE_DIR");
    if(folder == nullptr) return;
    auto* data = ImGui::GetDrawData();
    const int w = static_cast<int>(data->DisplaySize.x), h = static_cast<int>(data->DisplaySize.y);
    std::vector<unsigned char> pixels(w*h*3, 25);
    for(int listIndex=0; listIndex<data->CmdListsCount; ++listIndex) {
        const auto* list = data->CmdLists[listIndex];
        for(const auto& command : list->CmdBuffer) {
            if(command.UserCallback) continue;
            for(unsigned i=0; i+2<command.ElemCount; i+=3) {
                const auto& a=list->VtxBuffer[list->IdxBuffer[command.IdxOffset+i]+command.VtxOffset];
                const auto& b=list->VtxBuffer[list->IdxBuffer[command.IdxOffset+i+1]+command.VtxOffset];
                const auto& c=list->VtxBuffer[list->IdxBuffer[command.IdxOffset+i+2]+command.VtxOffset];
                const float area=(b.pos.x-a.pos.x)*(c.pos.y-a.pos.y)-(b.pos.y-a.pos.y)*(c.pos.x-a.pos.x);
                if(std::abs(area)<0.00001f) continue;
                const int x0=std::max(0,static_cast<int>(std::max(command.ClipRect.x,std::floor(std::min({a.pos.x,b.pos.x,c.pos.x})))));
                const int y0=std::max(0,static_cast<int>(std::max(command.ClipRect.y,std::floor(std::min({a.pos.y,b.pos.y,c.pos.y})))));
                const int x1=std::min(w,static_cast<int>(std::min(command.ClipRect.z,std::ceil(std::max({a.pos.x,b.pos.x,c.pos.x})))));
                const int y1=std::min(h,static_cast<int>(std::min(command.ClipRect.w,std::ceil(std::max({a.pos.y,b.pos.y,c.pos.y})))));
                for(int y=y0;y<y1;++y) for(int x=x0;x<x1;++x) {
                    const float px=x+0.5f, py=y+0.5f;
                    const float v=((px-a.pos.x)*(c.pos.y-a.pos.y)-(py-a.pos.y)*(c.pos.x-a.pos.x))/area;
                    const float z=((b.pos.x-a.pos.x)*(py-a.pos.y)-(b.pos.y-a.pos.y)*(px-a.pos.x))/area;
                    const float u=1-v-z;
                    if(u<0 || v<0 || z<0) continue;
                    const int tx=std::clamp(static_cast<int>((u*a.uv.x+v*b.uv.x+z*c.uv.x)*aw),0,aw-1);
                    const int ty=std::clamp(static_cast<int>((u*a.uv.y+v*b.uv.y+z*c.uv.y)*ah),0,ah-1);
                    const float alpha=(u*((a.col>>24)&255)+v*((b.col>>24)&255)+z*((c.col>>24)&255))/255.f * atlas[(ty*aw+tx)*4+3]/255.f;
                    for(int channel=0;channel<3;++channel) {
                        const float color=u*((a.col>>(8*channel))&255)+v*((b.col>>(8*channel))&255)+z*((c.col>>(8*channel))&255);
                        auto& pixel=pixels[(y*w+x)*3+channel]; pixel=static_cast<unsigned char>(pixel*(1-alpha)+color*alpha);
                    }
                }
            }
        }
    }
    std::filesystem::create_directories(folder);
    std::ofstream file(std::string(folder)+"/"+name+".ppm",std::ios::binary);
    file<<"P6\n"<<w<<" "<<h<<"\n255\n"; file.write(reinterpret_cast<char*>(pixels.data()),pixels.size());
}
int main() {
    ofDisableDataPath(); ofSeedRandom();
    auto window=std::make_shared<ofAppNoWindow>(); ofGetMainLoop()->setCurrentWindow(window);
    auto registry=std::make_shared<ofxOceanodeNodeRegistry>();
    auto types=std::make_shared<ofxOceanodeTypesRegistry>();
    auto owner=std::make_shared<ofxOceanodeContainer>(registry,types);
    owner->setCanvasID("Canvas");
    auto& model=ofxOceanodeTimeline::attach(*owner);
    model.setEditTarget(model.addTimeline("", "Timeline 1"));
    // A macro's timeline (its first), made on first use as the macro's own one was.
    auto macroTimelineOf = [&](ofxOceanodeContainer& canvas) -> ofxOceanodeTimelineSequence* {
        auto* list = model.getMacroTimelines(canvas);
        if(list == nullptr) return nullptr;
        if(list->timelines.empty()) model.createTimeline(canvas.getCanvasID(), model.getMacroSequenceLabel(canvas));
        return list->timelines.empty() ? nullptr : list->timelines.front().get();
    };
    auto& node=owner->createNode(std::make_unique<ClarityProbe>(),1);
    auto bind=[&](const std::string& track,const char* name) {
        return model.addBinding(track,static_cast<ofxOceanodeAbstractParameter&>(node.getParameters().get(name)));
    };
    const auto t=model.createTrack("Synth phrases");
    const auto pitch=bind(t,"Pitch"), gate=bind(t,"Gate"), cutoff=bind(t,"Cutoff");
    const auto c=model.createClip(t,"Intro",0,4);
    const auto piano=model.createLane(t,c,"Melody",ofxOceanodeTimelineLaneType::PianoRoll);
    model.addBindingToLane(t,c,piano,pitch); model.addBindingToLane(t,c,piano,gate);
    model.getLane(t,c,piano)->pianoNotes={{0,1,60,0.8f,1},{1,1,64,0.7f,1},{2,1,67,0.8f,1}};
    const auto curve=model.createLane(t,c,"Filter sweep",ofxOceanodeTimelineLaneType::Curve);
    model.addBindingToLane(t,c,curve,cutoff);
    const auto step=model.createLane(t,c,"Rhythm",ofxOceanodeTimelineLaneType::Step);
    model.addBindingToLane(t,c,step,gate); model.setClipStep(t,c,step,0,"1",0.25);
    const auto wt=model.createWaveTrack("Samples");
    const auto wc=model.createClip(wt,"Audio slice",4,4);
    const auto lc=[&]{ const auto lfoClipId=model.createClip(t,"Filter modulation",5,4); const auto lfoLaneId=model.createLane(t,lfoClipId,"LFO",ofxOceanodeTimelineLaneType::Lfo); const std::string lfoTarget=cutoff; if(!lfoTarget.empty()) model.addBindingToLane(t,lfoClipId,lfoLaneId,lfoTarget); return lfoClipId; }();
    ImGui::CreateContext(); auto& io=ImGui::GetIO();
    io.IniFilename=nullptr; io.DisplaySize=ImVec2(1280,1000); io.DeltaTime=1.f/60;
    unsigned char* atlas; int aw,ah; io.Fonts->GetTexDataAsRGBA32(&atlas,&aw,&ah);
    // Tracks start at the minimum height; the fixed screen points below
    // were laid out for 80px rows.
    assert(std::abs(model.getViewState().trackHeight-kMinTrackHeight)<0.01f);
    model.getViewState().trackHeight=80.0f;
    ofxOceanodeTimelineController ui(owner);
    auto frame=[&](float width=1250,ImVec2 mouse=ImVec2(-100,-100),bool down=false,const char* screenshot=nullptr) {
        // These coordinate-based scenarios keep one track editor open. The
        // separate lane-view suite exercises simultaneous track expansion.
        ui.editorState.openTrackIds.clear();
        io.AddMousePosEvent(mouse.x,mouse.y); io.AddMouseButtonEvent(0,down);
        ImGui::NewFrame();
        ui.drawBeforeWindows();
        ImGui::SetNextWindowPos(ImVec2(0,0)); ImGui::SetNextWindowSize(ImVec2(width,980));
        ImGui::Begin("Timeline",nullptr,ImGuiWindowFlags_NoDecoration);
        ui.draw(); ImGui::End(); ImGui::Render();
        if(screenshot) capture(screenshot,atlas,aw,ah);
    };
    frame(); frame();
    // The scope bar at the top of the window moves everything below it down
    // (its row, padding and spacing); fixed screen points add this.
    const float kScopeBar=31.0f;
    assert(!ui.targetsView && ui.clipScreenRects.size()==3);
    {
        // The main timeline's colour: its kind's (black) by default, its own
        // once set (the scope bar tinted with it), saved with the timeline.
        const auto mainRef=model.getEditTarget();
        ofColor color;
        assert(!model.customTimelineColor(mainRef,color));
        model.setTimelineColor(mainRef,ofColor(200,40,90)); frame();
        bool tinted=false;
        for(const auto* list:ImGui::GetDrawData()->CmdLists) for(const auto& v:list->VtxBuffer) tinted |= v.col==IM_COL32(200,40,90,255);
        assert(tinted);
        const auto saved=model.toJson();
        model.resetTimelineColor(mainRef); assert(!model.customTimelineColor(mainRef,color));
        model.fromJson(saved);
        assert(model.customTimelineColor(mainRef,color) && color==ofColor(200,40,90));
        model.resetTimelineColor(mainRef); frame();
    }
    frame(1250,ImVec2(-100,-100),false,"clips");
    // Track pads own a separate selection; modifiers toggle tracks without
    // selecting their clips or mutating the preset. Both track types participate.
    // (Shift: a range from the last one clicked; Cmd/Ctrl: one in or out.)
    const auto selectionModel=model.toJson();
    auto padClick=[&](const std::string& track) {
        const auto row=std::find_if(ui.clipDropRows.begin(),ui.clipDropRows.end(),
            [&](const auto& r){return r.trackId==track;});
        assert(row!=ui.clipDropRows.end());
        const ImVec2 pos(ui.fileDropBounds.x-180,(row->top+row->bottom)*0.5f);
        frame(1250,pos,false); frame(1250,pos,true); frame(1250,pos,false);
    };
    padClick(t);
    assert(ui.selectedTracks==std::set<std::string>{t} && ui.selectedClips.empty());
    bool outlined=false;
    for(const auto* list:ImGui::GetDrawData()->CmdLists)
        for(const auto& vertex:list->VtxBuffer)
            outlined |= vertex.col==IM_COL32(150,190,255,255);
    assert(outlined);
    capture("track-selected",atlas,aw,ah);
    io.AddKeyEvent(ImGuiMod_Shift,true); padClick(wt);
    assert((ui.selectedTracks==std::set<std::string>{t,wt}));
    for(int i=0;i<25;++i) frame(); // separate pad clicks from double-click rename
    // Shift adds a range (here the same two); Cmd/Ctrl takes one out. (Cmd
    // as a macOS backend sends it: Super, read by ImGui as its Ctrl.)
    padClick(wt); assert((ui.selectedTracks==std::set<std::string>{t,wt}));
    io.AddKeyEvent(ImGuiMod_Shift,false);
#ifdef __APPLE__
    const ImGuiKey command=ImGuiMod_Super;
#else
    const ImGuiKey command=ImGuiMod_Ctrl;
#endif
    for(int i=0;i<25;++i) frame();
    io.AddKeyEvent(command,true); padClick(wt); assert(ui.selectedTracks==std::set<std::string>{t});
    io.AddKeyEvent(command,false);
    for(int i=0;i<25;++i) frame();
    padClick(wt); assert(ui.selectedTracks==std::set<std::string>{wt});
    const auto firstRect=ui.clipScreenRects.front();
    const ImVec2 clipPos((firstRect.x1+firstRect.x2)*0.5f,(firstRect.y1+firstRect.y2)*0.5f);
    frame(1250,clipPos,false); frame(1250,clipPos,true); frame(1250,clipPos,false);
    assert(ui.selectedTracks.empty() && ui.selectedClips.count({t,c}));
    padClick(t); assert(ui.selectedClips.empty());
    const ImVec2 emptyPos(ui.fileDropBounds.getRight()-20,(firstRect.y1+firstRect.y2)*0.5f);
    frame(1250,emptyPos,false); frame(1250,emptyPos,true); frame(1250,emptyPos,false);
    assert(ui.selectedTracks.empty() && ui.selectedClips.empty());
    assert(model.toJson()==selectionModel);

    {
        // Cmd+drag with several clips selected copies every one of them: each
        // onto its own track, all moved by the same beats, left selected.
        auto rectOf=[&](const std::string& clip) {
            const auto it=std::find_if(ui.clipScreenRects.begin(),ui.clipScreenRects.end(),[&](const auto& r){return r.clipId==clip;});
            assert(it!=ui.clipScreenRects.end()); return *it;
        };
        const auto grab=rectOf(c);
        const ImVec2 from((grab.x1+grab.x2)*0.5f,(grab.y1+grab.y2)*0.5f);
        auto cmdDrag=[&](ImVec2 to) {
            for(int i=0;i<25;++i) frame(); // apart from the press before: not a double-click
            ui.selectedClips={{t,c},{wt,wc}};
            // Cmd: the key that arrives as io.KeyCtrl (ImGui swaps the two on macOS,
            // where the other one would turn the click into a right click).
            const ImGuiKey cmd=io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl;
            io.AddKeyEvent(cmd,true); frame(); // (ImGui holds a mouse move back behind a key event)
            frame(1250,from,false); frame(1250,from,true);
            assert(ui.clipDragMode==ofxOceanodeTimelineController::ClipDragMode::Duplicate && ui.groupDragSnapshot.size()==2);
            frame(1250,ImVec2((from.x+to.x)*0.5f,(from.y+to.y)*0.5f),true); frame(1250,to,true); frame(1250,to,false);
            io.AddKeyEvent(cmd,false); frame();
            assert(ui.clipDragMode==ofxOceanodeTimelineController::ClipDragMode::None);
        };
        const auto clipCount=[&](const std::string& track){ return model.getTrack(track)->clips.size(); };
        // Straight down, no beats moved: nothing is copied.
        cmdDrag(ImVec2(from.x,from.y+40));
        assert(clipCount(t)==2 && clipCount(wt)==1 && model.toJson()==selectionModel);
        cmdDrag(ImVec2(from.x+(grab.x2-grab.x1)*3.0f,from.y)); // 12 beats to the right
        assert(clipCount(t)==3 && clipCount(wt)==2);
        assert(ui.selectedClips.size()==2 && !ui.selectedClips.count({t,c}) && !ui.selectedClips.count({wt,wc}));
        double synthStart=-1, waveStart=-1;
        for(const auto& selected : ui.selectedClips) {
            const auto* copy=model.getClip(selected.first,selected.second);
            assert(copy);
            if(selected.first==t) { synthStart=copy->startBeat; assert(copy->durationBeats==4 && copy->lanes.size()==3); }
            else { assert(selected.first==wt); waveStart=copy->startBeat; assert(copy->durationBeats==4); }
        }
        assert(synthStart>4 && std::abs((waveStart-synthStart)-4.0)<1e-6); // the spacing of the originals
        assert(model.getClip(t,c)->startBeat==0 && model.getClip(wt,wc)->startBeat==4);
        for(const auto selected : std::vector<std::pair<std::string,std::string>>(ui.selectedClips.begin(),ui.selectedClips.end()))
            model.removeClip(selected.first,selected.second);
        ui.selectedClips.clear(); frame(); frame();
        assert(clipCount(t)==2 && clipCount(wt)==1);
    }

    // Real track M/S buttons work on automation and audio tracks.
    auto trackToggle=[&](const std::string& track,float offset) {
        const auto row=std::find_if(ui.clipDropRows.begin(),ui.clipDropRows.end(),[&](const auto& r){return r.trackId==track;});
        assert(row!=ui.clipDropRows.end());
        // On the pad's first row: 6 px down from its top, as tall as the font.
        const ImVec2 point(ui.fileDropBounds.x+offset,row->top+6.0f+ImGui::GetTextLineHeight()*0.5f);
        frame(1250,point,false); frame(1250,point,true); frame(1250,point,false);
    };
    // M and S end the pad's first row at the column's edge, 6px in.
    const float spacing=ImGui::GetStyle().ItemSpacing.x, padX=ImGui::GetStyle().FramePadding.x;
    const float soloWidth=ImGui::CalcTextSize("S").x+padX*2, muteWidth=ImGui::CalcTextSize("M").x+padX*2;
    const float soloOffset=-6-soloWidth*0.5f;
    const float muteOffset=-6-soloWidth-spacing-muteWidth*0.5f;
    for(const auto& track : {t,wt}) {
        trackToggle(track,muteOffset); assert(model.getTrack(track)->muted);
        trackToggle(track,muteOffset); assert(!model.getTrack(track)->muted);
        trackToggle(track,soloOffset); assert(model.getTrack(track)->solo);
        trackToggle(track,soloOffset); assert(!model.getTrack(track)->solo);
    }

    // Wheel zoom keeps the time under the pointer fixed, including the right
    // edge where the old scroll limit would incorrectly clamp a zoom-in.
    const auto originalView=model.getViewState();
    auto& zoomView=model.getViewState();
    ui.followPlayhead=false;
    zoomView.pixelsPerSecond=200; frame();
    const float zoomVisible=ImGui::FindWindowByName("Timeline")->WorkRect.GetWidth()-ofxOceanodeTimelineEditorUi::labelWidth;
    const float oldZoomMax=std::max(0.0f,static_cast<float>(model.beatToSeconds(ui.getContentEndBeat(model),120)*200)-zoomVisible);
    zoomView.scrollX=oldZoomMax; frame();
    const ImVec2 zoomPoint(ui.fileDropBounds.x+700,ui.fileDropBounds.y+25);
    frame(1250,zoomPoint,false);
    const double timeAtPointer=(zoomView.scrollX+700)/zoomView.pixelsPerSecond;
    io.AddMouseWheelEvent(0,1); frame(1250,zoomPoint,false);
    assert(zoomView.pixelsPerSecond>200 && zoomView.scrollX>oldZoomMax);
    assert(std::abs((zoomView.scrollX+700)/zoomView.pixelsPerSecond-timeAtPointer)<0.0001);
    assert(ui.zoomAnchorUntil>ImGui::GetTime());
    bool zoomGuide=false;
    for(const auto* list:ImGui::GetDrawData()->CmdLists) for(const auto& v:list->VtxBuffer)
        zoomGuide |= v.col==IM_COL32(245,195,90,160);
    assert(zoomGuide);
    const auto afterWheel=zoomView;
    frame(1250,zoomPoint,false); assert(zoomView.scrollX==afterWheel.scrollX);
    // The pinned ruler uses exactly the same anchor and wheel handling.
    const ImVec2 rulerZoom(zoomPoint.x,ui.fileDropBounds.y-15);
    frame(1250,rulerZoom,false);
    const double rulerTime=(zoomView.scrollX+700)/zoomView.pixelsPerSecond;
    io.AddMouseWheelEvent(0,-1); frame(1250,rulerZoom,false);
    assert(std::abs((zoomView.scrollX+700)/zoomView.pixelsPerSecond-rulerTime)<0.0001);
    {
        // A two-finger swipe locks to the axis it mostly moves along: a
        // horizontal one with some vertical drift scrolls without zooming,
        // a vertical one with some sideways drift zooms without scrolling.
        for(int i=0;i<15;++i) frame(1250,zoomPoint,false);   // the last swipe has ended
        zoomView.scrollX=0; frame(1250,zoomPoint,false);
        const float swipeScale=zoomView.pixelsPerSecond;
        for(int i=0;i<6;++i) { io.AddMouseWheelEvent(-0.3f,i%2?0.08f:0.0f); frame(1250,zoomPoint,false); }
        assert(zoomView.pixelsPerSecond==swipeScale && zoomView.scrollX>0);
        for(int i=0;i<15;++i) frame(1250,zoomPoint,false);
        const double swipeTime=(zoomView.scrollX+700)/zoomView.pixelsPerSecond;
        for(int i=0;i<6;++i) { io.AddMouseWheelEvent(i%2?0.08f:0.0f,0.3f); frame(1250,zoomPoint,false); }
        assert(zoomView.pixelsPerSecond>swipeScale);
        assert(std::abs((zoomView.scrollX+700)/zoomView.pixelsPerSecond-swipeTime)<0.0001);
        // Shift turns a vertical swipe into scrolling the tracks; Cmd zooms
        // at the playhead.
        for(int i=0;i<15;++i) frame(1250,zoomPoint,false);
        model.getViewState().trackHeight=kMaxTrackHeight;   // tall enough to scroll
        std::vector<std::string> extraTracks;
        for(int i=0;i<4;++i) extraTracks.push_back(model.createTrack("Scroll filler"));
        zoomView.scrollX=0; frame(1250,zoomPoint,false); frame(1250,zoomPoint,false);
        ImGuiWindow* viewport=nullptr;
        for(auto* window:ImGui::GetCurrentContext()->Windows)
            if(window->ParentWindow==ImGui::FindWindowByName("Timeline") &&
               std::string(window->Name).find("##TimelineViewport")!=std::string::npos) viewport=window;
        assert(viewport && viewport->ScrollMax.y>0 && viewport->Scroll.y==0);
        const float shiftScale=zoomView.pixelsPerSecond;
        io.AddKeyEvent(ImGuiMod_Shift,true); frame(1250,zoomPoint,false);
        for(int i=0;i<3;++i) { io.AddMouseWheelEvent(0,-0.5f); frame(1250,zoomPoint,false); }
        io.AddKeyEvent(ImGuiMod_Shift,false); frame(1250,zoomPoint,false);
        assert(zoomView.pixelsPerSecond==shiftScale && zoomView.scrollX==0 && viewport->Scroll.y>0);
        ImGui::SetScrollY(viewport,0.0f); model.getViewState().trackHeight=80.0f;
        for(const auto& extra:extraTracks) model.removeTrack(extra);
        for(int i=0;i<15;++i) frame(1250,zoomPoint,false);
        // Over the track column on the left, a swipe neither zooms nor scrolls the time.
        const ImVec2 trackColumn(ui.fileDropBounds.x-100,zoomPoint.y);
        zoomView.scrollX=50; frame(1250,trackColumn,false);
        for(int i=0;i<3;++i) { io.AddMouseWheelEvent(-0.5f,0); frame(1250,trackColumn,false); }
        for(int i=0;i<15;++i) frame(1250,trackColumn,false);
        io.AddMouseWheelEvent(0,1); frame(1250,trackColumn,false);
        assert(zoomView.pixelsPerSecond==shiftScale && zoomView.scrollX==50);
        for(int i=0;i<15;++i) frame(1250,zoomPoint,false);
        for(int i=0;i<15;++i) frame(1250,zoomPoint,false);
        // With Cmd the playhead is brought to the middle of the view and
        // zoomed there, whether it was in view (left of the middle) or not.
        owner->getTransport()->seekToBeat(6); zoomView.pixelsPerSecond=400;
        const double playheadAt=model.beatToSeconds(6,120);
        for(const float startScroll : {900.0f, 0.0f}) {
            for(int i=0;i<15;++i) frame(1250,zoomPoint,false);
            zoomView.scrollX=startScroll; frame(1250,zoomPoint,false);
            const double before=playheadAt*zoomView.pixelsPerSecond-zoomView.scrollX;
            assert(startScroll==0 ? before>zoomVisible : before>0 && before<zoomVisible*0.5-100);
            const float startScale=zoomView.pixelsPerSecond;
            io.AddKeyEvent(ImGuiMod_Ctrl,true); frame(1250,zoomPoint,false);
            io.AddMouseWheelEvent(0,1); frame(1250,zoomPoint,false);
            io.AddKeyEvent(ImGuiMod_Ctrl,false); frame(1250,zoomPoint,false);
            assert(zoomView.pixelsPerSecond>startScale);
            assert(std::abs(playheadAt*zoomView.pixelsPerSecond-zoomView.scrollX-zoomVisible*0.5)<2.0);
        }
        owner->getTransport()->seekToBeat(0);
        // Alt+Z zooms to fit.
        zoomView.pixelsPerSecond=500; zoomView.scrollX=300; frame(1250,zoomPoint,false);
        io.AddKeyEvent(ImGuiMod_Alt,true); frame(1250,zoomPoint,false);
        io.AddKeyEvent(ImGuiKey_Z,true); frame(1250,zoomPoint,false);
        io.AddKeyEvent(ImGuiKey_Z,false); io.AddKeyEvent(ImGuiMod_Alt,false); frame(1250,zoomPoint,false);
        assert(zoomView.pixelsPerSecond<500 && zoomView.scrollX==0);
        {
            // The time scrollbar: dragging an end of its thumb zooms with the
            // other end staying put; dragging its middle scrolls.
            zoomView.pixelsPerSecond=140; zoomView.scrollX=0;
            for(int i=0;i<15;++i) frame();
            auto drag=[&](ImVec2 from,float dx) {
                frame(1250,from,false); frame(1250,from,true);
                for(int i=1;i<=8;++i) frame(1250,ImVec2(from.x+dx*i/8.0f,from.y),true);
                frame(1250,ImVec2(from.x+dx,from.y),false); frame(); frame();
            };
            const float barY=(ui.scrollbarThumb.y1+ui.scrollbarThumb.y2)*0.5f;
            auto thumb=ui.scrollbarThumb;
            assert(thumb.x2-thumb.x1>60);
            float scale=zoomView.pixelsPerSecond;
            drag(ImVec2(thumb.x2-2,barY),-80);                    // end handle, inwards: zoom in
            assert(zoomView.pixelsPerSecond>scale && std::abs(ui.scrollbarThumb.x1-thumb.x1)<1.5f);
            assert(std::abs(ui.scrollbarThumb.x2-(thumb.x2-82))<1.5f);   // the end follows the mouse
            thumb=ui.scrollbarThumb; scale=zoomView.pixelsPerSecond;
            drag(ImVec2(thumb.x1+2,barY),40);                     // start handle, inwards: zoom in
            assert(zoomView.pixelsPerSecond>scale && std::abs(ui.scrollbarThumb.x2-thumb.x2)<1.5f);
            thumb=ui.scrollbarThumb; scale=zoomView.pixelsPerSecond;
            const float scrollBefore=zoomView.scrollX;
            drag(ImVec2((thumb.x1+thumb.x2)*0.5f,barY),60);       // middle: scroll only
            assert(zoomView.pixelsPerSecond==scale && zoomView.scrollX>scrollBefore);
            thumb=ui.scrollbarThumb;
            drag(ImVec2(thumb.x2-2,barY),120);                    // end handle, outwards: zoom out
            assert(zoomView.pixelsPerSecond<scale && std::abs(ui.scrollbarThumb.x1-thumb.x1)<1.5f);
            zoomView.pixelsPerSecond=140; zoomView.scrollX=0; for(int i=0;i<15;++i) frame();
        }
    }
    // The zoom slider sits under the track headers, level with the scrollbar.
    // A click along it sets the zoom; both clicks land above the current one.
    auto clickZoom=[&](float along) {
        const float left=ImGui::FindWindowByName("Timeline")->WorkRect.Min.x;
        const ImVec2 point(left+ofxOceanodeTimelineEditorUi::labelWidth*along,
                           (ui.scrollbarThumb.y1+ui.scrollbarThumb.y2)*0.5f);
        const float before=zoomView.pixelsPerSecond;
        frame(1250,point,false); frame(1250,point,true); frame(1250,point,false);
        assert(zoomView.pixelsPerSecond>before);
    };
    owner->getTransport()->seekToBeat(8); zoomView.pixelsPerSecond=140; zoomView.scrollX=100; frame();
    const double playheadSeconds=model.beatToSeconds(8,120);
    const double playheadScreen=playheadSeconds*zoomView.pixelsPerSecond-zoomView.scrollX;
    clickZoom(0.85f);
    assert(std::abs(playheadSeconds*zoomView.pixelsPerSecond-zoomView.scrollX-playheadScreen)<0.001);
    // With the playhead offscreen, the zoom slider keeps the viewport center fixed.
    owner->getTransport()->seekToBeat(0); zoomView.scrollX=200; frame();
    const double centerTime=(zoomView.scrollX+zoomVisible*0.5)/zoomView.pixelsPerSecond;
    clickZoom(0.95f);
    assert(std::abs((zoomView.scrollX+zoomVisible*0.5)/zoomView.pixelsPerSecond-centerTime)<0.0001);
    model.getViewState()=originalView; ui.zoomAnchorUntil=0; frame();
    // Open the real import modal, remap saved targets, and confirm using the
    // mouse. Import stays deferred until confirmation and remains undoable.
    const auto beforeImport=model.toJson()["timelines"][0]["tracks"];
    const auto originalCount=model.getTrack(t)->clips.size();
    ui.clipImportDocument=model.exportClip(t,c);
    ui.clipFileTrackId=t; ui.clipImportBeat=20;
    ui.clipImportTargetPaths={{pitch,model.getBinding(t,pitch)->parameterPath},
        {gate,model.getBinding(t,gate)->parameterPath},{cutoff,model.getBinding(t,cutoff)->parameterPath}};
    ui.requestClipImportPopup=true;
    frame(); frame(1250,ImVec2(-100,-100),false,"import-clip");
    assert(model.toJson()["timelines"][0]["tracks"]==beforeImport);
    auto* importWindow=ImGui::FindWindowByName("Load reusable clip"); assert(importWindow && importWindow->Active);
    const ImVec2 confirm(importWindow->Pos.x+ImGui::GetStyle().WindowPadding.x+25,
        importWindow->Pos.y+importWindow->Size.y-ImGui::GetStyle().WindowPadding.y-ImGui::GetFrameHeight()*0.5f);
    frame(1250,confirm,false); frame(1250,confirm,true); frame(1250,confirm,false);
    assert(model.getTrack(t)->clips.size()==originalCount+1);
    const auto importedId=ui.editorState.editorClipId;
    assert(importedId!=c && model.getClip(t,importedId)->lanes.size()==3);
    assert(model.getClip(t,importedId)->startBeat==20);
    assert(model.undoTimelineEdit()); assert(model.getTrack(t)->clips.size()==originalCount);
    assert(model.redoTimelineEdit()); assert(model.getTrack(t)->clips.size()==originalCount+1);
    model.removeClip(t,importedId);
    ui.editorState.clipEditorOpen=false; frame();
    assert(model.toJson()["timelines"][0]["tracks"]==beforeImport);
    ui.clipImportDocument=model.exportClip(t,c); ui.clipImportTargetPaths.clear();
    ui.requestClipImportPopup=true; frame();
    io.AddKeyEvent(ImGuiKey_Escape,true); frame(); io.AddKeyEvent(ImGuiKey_Escape,false); frame();
    assert(ImGui::GetCurrentContext()->OpenPopupStack.empty() && model.toJson()["timelines"][0]["tracks"]==beforeImport);
    ui.editorState.editorTrackId=t; ui.editorState.editorClipId=c;
    ui.editorState.editorLaneId=curve; ui.editorState.clipEditorOpen=true;
    // A piano roll shown for the first time in a session centres its key
    // range on its notes: that first view comes before the comparison.
    frame();
    const auto before=model.toJson()["timelines"][0]["tracks"];
    frame(); frame(1250,ImVec2(-100,-100),false,"clip-editor");
    assert(ui.editorState.clipEditorOpen && ui.editorState.editorClipId==c && model.toJson()["timelines"][0]["tracks"]==before);
    auto selectTab=[&](const char* name) {
        for(int i=0;i<ImGui::GetCurrentContext()->TabBars.GetMapSize();++i) {
            auto* bar=ImGui::GetCurrentContext()->TabBars.TryGetMapData(i);
            if(!bar) continue;
            for(auto& tab:bar->Tabs)
                if(std::string(ImGui::TabBarGetTabName(bar,&tab))==name) bar->NextSelectedTabId=tab.ID;
        }
    };
    selectTab("Lane");
    frame(); frame(1250,ImVec2(-100,-100),false,"content-properties");
    assert(model.toJson()["timelines"][0]["tracks"]==before);
    selectTab("Clip");
    frame(); frame(1250,ImVec2(-100,-100),false,"clip-properties");
    assert(model.toJson()["timelines"][0]["tracks"]==before);
    {
        // Mutation: MUT strip handles, outlines and the Mutate tab.
        auto* melody=model.getLane(t,c,piano);
        melody->pianoNotes[1].mutation=0.6f; melody->mutation.scaleMask=0xAB5; melody->mutation.pitchDirection=1;
        selectTab("Mutate");
        frame(); frame(1250,ImVec2(-100,-100),false,"mutation");
        assert(model.getLane(t,c,piano)->mutation.scaleMask==0xAB5);
        {
            // Right-clicking Range opens its direction menu, not the lane menu.
            // Found by hovering the lane's properties panel for its id.
            ImGuiWindow* panel=nullptr;
            for(auto* window:ImGui::GetCurrentContext()->Windows)
                if(window->Active && std::string(window->Name).find("##clipProperties"+t+c+piano)!=std::string::npos) panel=window;
            assert(panel);
            ImGuiID mutateTab=0;
            for(int i=0;i<ImGui::GetCurrentContext()->TabBars.GetMapSize();++i)
                if(auto* bar=ImGui::GetCurrentContext()->TabBars.TryGetMapData(i))
                    for(auto& tab:bar->Tabs)
                        if(std::string(ImGui::TabBarGetTabName(bar,&tab))=="Mutate") mutateTab=tab.ID;
            assert(mutateTab);
            ImVec2 range(-1,-1);
            for(float y=panel->Pos.y;y<panel->Pos.y+panel->Size.y && range.x<0;y+=2) {
                frame(1250,ImVec2(150,y),false);
                if(ImGui::GetCurrentContext()->HoveredId==ImHashStr("##mutationPitchRange",0,mutateTab)) range=ImVec2(150,y);
            }
            assert(range.x>=0);
            frame(1250,range,false);
            io.AddMouseButtonEvent(1,true); frame(1250,range,false);
            io.AddMouseButtonEvent(1,false); frame(1250,range,false);
            frame();
            assert(!ImGui::GetCurrentContext()->OpenPopupStack.empty());
            auto* popup=ImGui::GetCurrentContext()->OpenPopupStack.back().Window; assert(popup);
            const ImVec2 downOnly(popup->Pos.x+30,popup->Pos.y+ImGui::GetStyle().WindowPadding.y+
                ImGui::GetTextLineHeight()*0.5f+2*ImGui::GetTextLineHeightWithSpacing());
            frame(1250,downOnly,false); frame(1250,downOnly,true); frame(1250,downOnly,false); frame();
            assert(model.getLane(t,c,piano)->mutation.pitchDirection==2);
            assert(model.getClip(t,c)->lanes.size()==3); // no lane duplicated
        }
        {
            // Rndm tab: right-clicking a deviation slider opens its direction
            // menu, not the lane menu; the pad around it still opens the lane's.
            const auto focusedLane=ui.editorState.editorLaneId;
            selectTab("Rndm");
            frame(); frame(1250,ImVec2(-100,-100),false,"random");
            ImGuiWindow* panel=nullptr;
            for(auto* window:ImGui::GetCurrentContext()->Windows)
                if(window->Active && std::string(window->Name).find("##clipProperties"+t+c+piano)!=std::string::npos) panel=window;
            assert(panel);
            // The tab's content is in the tab's id scope.
            ImGuiID randomTab=0;
            for(int i=0;i<ImGui::GetCurrentContext()->TabBars.GetMapSize();++i)
                if(auto* bar=ImGui::GetCurrentContext()->TabBars.TryGetMapData(i))
                    for(auto& tab:bar->Tabs)
                        if(std::string(ImGui::TabBarGetTabName(bar,&tab))=="Rndm") randomTab=tab.ID;
            assert(randomTab);
            const ImGuiID slider=ImHashStr("##randomOctave",0,randomTab);
            ImVec2 point(-1,-1);
            for(float y=panel->Pos.y;y<panel->Pos.y+panel->Size.y && point.x<0;y+=3) {
                const ImVec2 probe(panel->Pos.x+panel->Size.x-30,y);
                frame(1250,probe,false);
                if(ImGui::GetCurrentContext()->HoveredId==slider) point=probe;
            }
            assert(point.x>=0);
            io.AddMouseButtonEvent(1,true); frame(1250,point,false);
            io.AddMouseButtonEvent(1,false); frame(1250,point,false);
            frame();
            assert(ImGui::GetCurrentContext()->OpenPopupStack.size()==1);
            auto* popup=ImGui::GetCurrentContext()->OpenPopupStack.back().Window; assert(popup);
            assert(ImGui::GetCurrentContext()->OpenPopupStack.back().PopupId==ImHashStr("##randomOctaveDirection",0,randomTab));
            const ImVec2 upOnly(popup->Pos.x+30,popup->Pos.y+ImGui::GetStyle().WindowPadding.y+
                ImGui::GetTextLineHeight()*0.5f+1*ImGui::GetTextLineHeightWithSpacing());
            frame(1250,upOnly,false); frame(1250,upOnly,true); frame(1250,upOnly,false); frame();
            assert(model.getLane(t,c,piano)->randomOctaveDirection==1);
            assert(ImGui::GetCurrentContext()->OpenPopupStack.empty());
            assert(model.getClip(t,c)->lanes.size()==3); // no lane duplicated
            // Over the lane's summary line: the lane menu.
            const ImVec2 pad(panel->Pos.x+35,panel->Pos.y+36);
            frame(1250,pad,false);
            io.AddMouseButtonEvent(1,true); frame(1250,pad,false);
            io.AddMouseButtonEvent(1,false); frame(1250,pad,false);
            frame();
            assert(ImGui::GetCurrentContext()->OpenPopupStack.size()==1);
            assert(ImGui::GetCurrentContext()->OpenPopupStack.back().PopupId==ImHashStr(("##laneMenu"+piano).c_str(),0,panel->ID));
            ImGui::ClosePopupToLevel(0,true); frame();
            assert(ImGui::GetCurrentContext()->OpenPopupStack.empty() && model.getClip(t,c)->lanes.size()==3);
            model.getLane(t,c,piano)->randomOctaveDirection=0;
            ui.editorState.editorLaneId=focusedLane;
            selectTab("Mutate"); frame(); frame();
        }
        // Group B: its own keys, the second and third notes in it, edited in the tab.
        {
            auto* lane=model.getLane(t,c,piano);
            ofxOceanodeTimelineMutationGroup b; b.rules=lane->mutation; b.rules.scaleMask=0x295;
            b.rules.lengthStrength=0.5f; b.overrides=ofxOceanodeTimelineMutationRules::ScaleMask|ofxOceanodeTimelineMutationRules::LengthStrength;
            lane->mutationGroups={b};
            lane->pianoNotes[1].mutationGroup=1; lane->pianoNotes[2].mutationGroup=1; lane->pianoNotes[2].mutation=0.3f;
            auto& pianoEditor=static_cast<ofxOceanodeTimelinePianoRollEditor&>(ui.laneEditors.forType(ofxOceanodeTimelineLaneType::PianoRoll));
            pianoEditor.mutationEditGroup=1;
            frame(); frame(1250,ImVec2(-100,-100),false,"mutation-group");
            lane=model.getLane(t,c,piano);
            assert(lane->mutationGroups.size()==1 && lane->mutationGroups[0].overrides==b.overrides);
            lane->mutationGroups.clear(); lane->pianoNotes[1].mutationGroup=0; lane->pianoNotes[2].mutationGroup=0;
            lane->pianoNotes[2].mutation=0.0f; pianoEditor.mutationEditGroup=0;
        }
        // Scale overlay in the Lane tab and the roll.
        {
            auto* lane=model.getLane(t,c,piano);
            lane->pianoScaleEnabled=true; lane->pianoScaleMask=0x5AD;
            selectTab("Lane");
            frame(); frame(1250,ImVec2(-100,-100),false,"scale");
            lane=model.getLane(t,c,piano);
            assert(lane->pianoScaleEnabled && lane->pianoScaleMask==0x5AD);
            lane->pianoScaleEnabled=false; lane->pianoScaleMask=0xAB5;
        }
        // The piano roll's key scrollbar and zoom buttons work on an
        // unfocused lane too (another lane being edited).
        {
            assert(ui.editorState.editorLaneId!=piano);
            auto click=[&](ImVec2 at){ frame(1250,at,false); frame(1250,at,true); frame(1250,at,false); for(int i=0;i<25;++i) frame(); };
            // The clicks below are placed for a piano roll 480 high (a lane opens
            // lower than that): give it that height for this check only.
            ui.editorState.laneEditorHeights[piano]=480.0f;
            for(int i=0;i<3;++i) frame();
            const int low=model.getLane(t,c,piano)->pianoLowPitch, high=model.getLane(t,c,piano)->pianoHighPitch;
            // The keys' scrollbar is the first control down this column, beside the
            // lane's panel; "-" and "+" share the top of the keyboard right of it.
            ImGuiWindow* pianoPanel=nullptr;
            for(auto* window:ImGui::GetCurrentContext()->Windows)
                if(window->Active && std::string(window->Name).find("##clipProperties"+t+c+piano)!=std::string::npos) pianoPanel=window;
            assert(pianoPanel);
            ImVec2 zoomIn(-1,-1);
            for(float y=pianoPanel->Pos.y;y<pianoPanel->Pos.y+pianoPanel->Size.y && zoomIn.x<0;y+=2) {
                frame(1250,ImVec2(240,y),false);
                if(ImGui::GetCurrentContext()->HoveredId!=0) zoomIn=ImVec2(240,y+2);
            }
            assert(zoomIn.x>=0);
            {
                ImGuiID bar=0, minus=0;
                for(float x=240;x<360 && zoomIn.x<=240;x+=2) {
                    frame(1250,ImVec2(x,zoomIn.y),false);
                    const ImGuiID hovered=ImGui::GetCurrentContext()->HoveredId;
                    if(hovered==0) continue;
                    if(bar==0) bar=hovered;
                    else if(hovered!=bar && minus==0) minus=hovered;
                    else if(hovered!=bar && hovered!=minus) zoomIn.x=x+4;
                }
            }
            assert(zoomIn.x>240);
            click(zoomIn); // "+": zoom in
            auto* lane=model.getLane(t,c,piano);
            assert(lane->pianoHighPitch-lane->pianoLowPitch < high-low);
            const int zoomedLow=lane->pianoLowPitch;
            click(ImVec2(240,zoomIn.y+298)); // track near the bottom: jump down
            lane=model.getLane(t,c,piano);
            assert(lane->pianoLowPitch < zoomedLow);
            assert(ui.editorState.editorLaneId!=piano);
            lane->pianoLowPitch=low; lane->pianoHighPitch=high;
            ui.editorState.laneEditorHeights.erase(piano);
            for(int i=0;i<3;++i) frame();
        }
        model.getLane(t,c,piano)->pianoNotes[1].mutation=0.0f; model.getLane(t,c,piano)->mutation.scaleMask=0xFFF; model.getLane(t,c,piano)->mutation.pitchDirection=0;
    }
    {
        // The track header's arrow closes and reopens the clip editor (no
        // clip header row of its own); its + opens the add-lane popup, and
        // opens the editor first when it is closed. Rows move when the
        // editor's breadcrumb line above the ruler comes and goes, so the
        // points are found again each time.
        frame();
        const float padLeft=ui.fileDropBounds.x-ofxOceanodeTimelineEditorUi::labelWidth;
        auto rowY=[&]() {
            const auto row=std::find_if(ui.trackHeaderRows.begin(),ui.trackHeaderRows.end(),
                [&](const auto& r){return r.trackId==t && !r.isFolder;});
            assert(row!=ui.trackHeaderRows.end());
            return (row->minY+row->maxY)*0.5f;
        };
        auto arrow=[&]() { return ImVec2(padLeft+12,rowY()); };
        // The pad's buttons are on its first row, at the top of the pad:
        // 6 px down, as tall as the font. The hamburger and + follow the name.
        auto buttonRowY=[&]() {
            const auto row=std::find_if(ui.trackHeaderRows.begin(),ui.trackHeaderRows.end(),
                [&](const auto& r){return r.trackId==t && !r.isFolder;});
            assert(row!=ui.trackHeaderRows.end());
            return row->minY+12.0f;
        };
        auto plus=[&]() {   // find + specifically; the hamburger precedes it
            const float y=buttonRowY();
            for(float x=padLeft;x<padLeft+ofxOceanodeTimelineEditorUi::labelWidth;x+=2) {
                frame(1250,ImVec2(x,y),false);
                auto* hovered=ImGui::GetCurrentContext()->HoveredWindow;
                if(hovered && ImGui::GetCurrentContext()->HoveredId==
                   ImHashStr(("+##addLane"+t).c_str(),0,hovered->ID)) return ImVec2(x,y);
            }
            assert(false && "+ not found"); return ImVec2();
        };
        auto click=[&](ImVec2 at){ frame(1250,at,false); frame(1250,at,true); frame(1250,at,false); frame(); };
        ImGuiWindow* viewport=nullptr;
        for(auto* window:ImGui::GetCurrentContext()->Windows)
            if(window->ParentWindow==ImGui::FindWindowByName("Timeline") &&
               std::string(window->Name).find("##TimelineViewport")!=std::string::npos) viewport=window;
        assert(viewport);
        auto addLanePopupOpen=[&]() {
            return ImGui::GetCurrentContext()->OpenPopupStack.size()==1 &&
                   ImGui::GetCurrentContext()->OpenPopupStack.back().PopupId==ImHashStr("##addLaneTypePopup",0,viewport->ID);
        };
        assert(ui.editorState.clipEditorOpen && ui.editorState.editorTrackId==t);
        // The hamburger opens a separate, closeable window with a clip picker.
        const ImGuiID settingsId=ImHashStr(("   ##clipSettings"+t).c_str(),0,viewport->ID);
        ImVec2 settingsAt(-1,-1);
        for(float x=padLeft;x<padLeft+ofxOceanodeTimelineEditorUi::labelWidth && settingsAt.x<0;x+=2) {
            frame(1250,ImVec2(x,buttonRowY()),false);
            if(ImGui::GetCurrentContext()->HoveredId==settingsId) settingsAt=ImVec2(x,buttonRowY());
        }
        assert(settingsAt.x>=0);
        const auto beforeSettings=model.toJson();
        click(settingsAt);
        assert(ui.clipSettingsOpen && ui.clipSettingsTrackId==t && ui.clipSettingsClipId==c);
        auto* settings=ImGui::FindWindowByName(("###timelineClipSettings"+ofToString(ui.windowId)).c_str());
        assert(settings && settings->Active && !(settings->Flags & ImGuiWindowFlags_ChildWindow));
        capture("clip-settings",atlas,aw,ah);
        assert(model.toJson()==beforeSettings);
        ui.clipSettingsOpen=false; frame();
        const auto lanesBefore=model.getClip(t,c)->lanes.size();
        const ImVec2 plusAt=plus();
        {
            // It opens at its final size: the first frame it shows is the
            // same as a few frames later (no wrapped text settling its width).
            frame(1250,plusAt,false); frame(1250,plusAt,true); frame(1250,plusAt,false);
            std::vector<ImVec2> shown;
            for(int i=0;i<6;++i) {
                frame();
                const auto* opened=ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
                if(!opened->Hidden) shown.push_back(opened->Size);
            }
            assert(shown.size()>=4);
            for(const auto& size:shown) assert(size.x==shown.back().x && size.y==shown.back().y);
        }
        assert(addLanePopupOpen());
        {
            // It opens 20px right of the +, centred on its height.
            const auto* popup=ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
            const float gap=popup->Pos.x-plusAt.x;   // plusAt: the +'s left edge (found from the left)
            assert(gap>20.0f && gap<20.0f+ImGui::CalcTextSize("+").x+ImGui::GetStyle().FramePadding.x*2.0f+3.0f);
            assert(std::abs(popup->Pos.y+popup->Size.y*0.5f-plusAt.y)<1.5f);
        }
        {
            // Two tabs, New Lane shown first; New Clip makes a clip on the
            // track (opened in the editor), in one undo step.
            auto tabBar=[&]() -> ImGuiTabBar* {
                for(int i=0;i<ImGui::GetCurrentContext()->TabBars.GetMapSize();++i)
                    if(auto* bar=ImGui::GetCurrentContext()->TabBars.TryGetMapData(i))
                        for(auto& tab:bar->Tabs) if(std::string(ImGui::TabBarGetTabName(bar,&tab))=="New Clip") return bar;
                return nullptr;
            };
            auto tabId=[&](const char* name) { ImGuiID id=0;
                for(auto& tab:tabBar()->Tabs) if(std::string(ImGui::TabBarGetTabName(tabBar(),&tab))==name) id=tab.ID;
                return id; };
            assert(tabBar() && tabBar()->SelectedTabId==tabId("New Lane"));
            selectTab("New Clip"); frame(); frame(1250,ImVec2(-100,-100),false,"track-plus-new-clip");
            assert(addLanePopupOpen() && tabBar()->SelectedTabId==tabId("New Clip"));
            const auto editorBefore=ui.editorState;
            const auto plusTracks=model.toJson()["timelines"][0]["tracks"];
            const auto clipsBefore=model.getTrack(t)->clips.size();
            std::strcpy(ui.pendingClipName,"From plus");
            auto* popup=ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
            const ImGuiID create=ImHashStr("Create Clip",0,tabId("New Clip"));
            bool created=false;
            for(float y=popup->Pos.y;y<popup->Pos.y+popup->Size.y && !created;y+=2) {
                const ImVec2 at(popup->Pos.x+ImGui::GetStyle().WindowPadding.x+6,y);
                frame(1250,at,false);
                if(ImGui::GetCurrentContext()->HoveredId!=create) continue;
                click(at); created=true;
            }
            assert(created && ImGui::GetCurrentContext()->OpenPopupStack.empty());
            assert(model.getTrack(t)->clips.size()==clipsBefore+1);
            const auto* made=model.getClip(t,ui.editorState.editorClipId);
            assert(made && made->name=="From plus" && ui.editorState.clipEditorOpen);
            assert(model.undoTimelineEdit() && model.toJson()["timelines"][0]["tracks"]==plusTracks);
            ui.editorState=editorBefore; frame();
            click(plus());
            assert(addLanePopupOpen() && tabBar()->SelectedTabId==tabId("New Lane"));   // New Lane again on reopening
        }
        ImGui::ClosePopupToLevel(0,true); frame();
        assert(model.getClip(t,c)->lanes.size()==lanesBefore && ui.selectedTracks.empty());
        click(arrow());
        assert(!ui.editorState.clipEditorOpen && ui.selectedTracks.empty());
        click(plus());
        assert(ui.editorState.clipEditorOpen && ui.editorState.editorClipId==c && addLanePopupOpen());
        ImGui::ClosePopupToLevel(0,true); frame();
        click(arrow());
        assert(!ui.editorState.clipEditorOpen);
        click(arrow());
        assert(ui.editorState.clipEditorOpen && ui.editorState.editorTrackId==t && ui.editorState.editorClipId==c);
    }
    selectTab("Targets"); frame();
    ui.targetsView=true;
    frame(); frame(1250,ImVec2(-100,-100),false,"targets");
    assert(ui.editorState.clipEditorOpen && ui.clipScreenRects.size()>3);
    // A collapsed track keeps its open editor anchored below its clip row.
    model.getTrack(t)->collapsed=true; frame(); assert(ui.editorState.clipEditorOpen);
    model.getTrack(t)->collapsed=false;
    frame(460); frame(460,ImVec2(-100,-100),false,"narrow");
    {
        // A sideways swipe moves only the clips area, never the window around it.
        auto* window=ImGui::FindWindowByName("Timeline");
        assert(window && window->ScrollMax.x>0 && window->Scroll.x==0);
        const ImVec2 clips(ui.fileDropBounds.x+40,ui.fileDropBounds.y+25);
        for(int i=0;i<15;++i) frame(460,clips,false);
        for(int i=0;i<6;++i) { io.AddMouseWheelEvent(-0.5f,0); frame(460,clips,false); }
        assert(window->Scroll.x==0);
        model.getViewState().scrollX=0; for(int i=0;i<15;++i) frame(460);
    }
    ui.targetsView=false;
    ui.editorState.editorClipId=lc; ui.editorState.editorLaneId=model.getClip(t,lc)->lanes.front().id;
    frame(); frame(1250,ImVec2(-100,-100),false,"lfo");
    ui.editorState.editorTrackId=wt; ui.editorState.editorClipId=wc;
    frame(); frame(1250,ImVec2(-100,-100),false,"audio");
    {
        // The track's volume curve is made of sigmoid segments: the handle on
        // one bends it (sideways: where; up: how sharply), undone as a step.
        auto* volumeTrack=model.getTrack(wt);
        assert(volumeTrack->waveVolumeInterpolation=="Sigmoid" && volumeTrack->waveVolumePoints.size()==2 && volumeTrack->waveVolumeTensions.size()==1);
        assert(volumeTrack->waveVolumeTensions[0].inflection==0.5f && volumeTrack->waveVolumeTensions[0].steepness==1.0f);
        ImVec2 sum(0,0); int count=0; float left=1e9f, right=-1e9f;
        for(const auto* list:ImGui::GetDrawData()->CmdLists) for(const auto& v:list->VtxBuffer) {
            if(v.col==IM_COL32(30,32,40,255)) { sum.x+=v.pos.x; sum.y+=v.pos.y; ++count; }
            if(v.col==IM_COL32(255,220,90,235)) { left=std::min(left,v.pos.x); right=std::max(right,v.pos.x); }
        }
        assert(count>0 && right-left>60.0f);
        const ImVec2 handle(sum.x/count,sum.y/count);
        assert(handle.x>left && handle.x<right);
        frame(1250,handle,false); frame(1250,handle,true);
        for(int i=1;i<=5;++i) frame(1250,ImVec2(handle.x+(right-left)*0.2f*i/5.0f,handle.y-30.0f*i/5.0f),true);
        frame(1250,ImVec2(handle.x+(right-left)*0.2f,handle.y-30.0f),false); frame();
        volumeTrack=model.getTrack(wt);
        assert(volumeTrack->waveVolumeTensions[0].inflection>0.55f && volumeTrack->waveVolumeTensions[0].steepness>1.1f);
        assert(volumeTrack->waveVolumePoints.size()==2);
        assert(model.undoTimelineEdit());
        volumeTrack=model.getTrack(wt);
        assert(volumeTrack->waveVolumeTensions[0].inflection==0.5f && volumeTrack->waveVolumeTensions[0].steepness==1.0f);
        frame(1250,ImVec2(-100,-100),false);
    }
    ui.editorState.clipEditorOpen=false;
    ui.targetInspectorOpen=true; ui.inspectedTargetPath=model.getBinding(t,cutoff)->parameterPath;
    frame(); frame(1250,ImVec2(-100,-100),false,"inspector");
    assert(model.toJson()["timelines"][0]["tracks"]==before);
    ui.targetInspectorOpen=false;
    // Exercise real mouse gestures with the explicit tool, checking shared
    // source mapping rather than merely calling the model API.
    for(int tool=0;tool<3;++tool) {
        auto* clip=model.getClip(t,c); clip->durationBeats=4; clip->contentDurationBeats=4;
        clip->contentStretch=1; clip->repeatContent=true;
        ui.endEditTool=tool; ui.snapEnabled=false;
        // Separate clicks by more than ImGui's double-click interval.
        for(int settle=0; settle<25; ++settle) frame();
        const auto rect=ui.clipScreenRects.front();
        const float x=rect.x2-2, y=(rect.y1+rect.y2)*0.5f;
        frame(1250,ImVec2(x,y),false); frame(1250,ImVec2(x,y),true);
        frame(1250,ImVec2(x+70,y),true); frame(1250,ImVec2(x+70,y),false);
        clip=model.getClip(t,c);
        assert(clip->durationBeats>4.5);
        if(tool==0) { assert(clip->repeatContent); assert(clip->contentDurationBeats==4); }
        // Trim of a clip that shows one pass (no repeats to keep): more
        // content, a one-shot. One that shows repeats keeps them.
        if(tool==1) {
            assert(!clip->repeatContent); assert(clip->contentDurationBeats>4.5);
            clip->durationBeats=4; clip->contentDurationBeats=2; clip->contentStretch=1; clip->repeatContent=true;
            for(int settle=0; settle<25; ++settle) frame();
            const auto looped=ui.clipScreenRects.front();
            const float lx=looped.x2-2, ly=(looped.y1+looped.y2)*0.5f;
            frame(1250,ImVec2(lx,ly),false); frame(1250,ImVec2(lx,ly),true);
            frame(1250,ImVec2(lx+70,ly),true); frame(1250,ImVec2(lx+70,ly),false);
            clip=model.getClip(t,c);
            assert(clip->durationBeats>4.5);
            assert(clip->repeatContent); assert(clip->contentDurationBeats==2);
        }
        // Stretch scales the clip as it plays (its repeat setting kept): one cycle, slower.
        if(tool==2) { assert(clip->repeatContent); assert(clip->contentDurationBeats==4); assert(clip->contentStretch>1);
                      assert(std::abs(clip->contentStretch*4-clip->durationBeats)<1e-6); }
    }
    // Cmd+drag (stretch) of the right edge back past the start: the clip
    // flips to the left of its start and plays backwards, stretched there.
    {
        // (beats 2-4: clear of the LFO clip on this track, which would take the click)
        auto* clip=model.getClip(t,c); clip->startBeat=2; clip->durationBeats=2; clip->contentDurationBeats=2;
        clip->contentStretch=1; clip->repeatContent=true; clip->contentOffsetBeats=0;
        const auto curveBefore=*model.getLane(t,c,curve);
        ui.endEditTool=2; ui.snapEnabled=false; // the Stretch tool (with another tool selected, Cmd+drag picks it)
        for(int settle=0;settle<25;++settle) frame();
        const auto rect=*std::find_if(ui.clipScreenRects.begin(),ui.clipScreenRects.end(),[&](const auto& r){return r.clipId==c;});
        const float beatPixels=(rect.x2-rect.x1)/2.0f;
        const float x=rect.x2-2, y=(rect.y1+rect.y2)*0.5f;
        frame(1250,ImVec2(x,y),false); frame(1250,ImVec2(x,y),true);
        for(int i=1;i<=6;++i) frame(1250,ImVec2(x+(rect.x1-beatPixels-x)*i/6.0f,y),true); // to one beat before the start
        frame(1250,ImVec2(rect.x1-beatPixels,y),false); frame();
        clip=model.getClip(t,c);
        assert(std::abs(clip->startBeat-1.0)<0.05 && std::abs(clip->durationBeats-1.0)<0.05); // left of the old start
        const auto& curveAfter=*model.getLane(t,c,curve);
        const float endValue=ofxOceanodeTimelineCurve::valueAtBeat(curveBefore.curvePoints,curveBefore.curveTensions,curveBefore.curveInterpolation,2.0,0.0f);
        assert(std::abs(curveAfter.curvePoints.front().value-endValue)<1e-4f); // starts where it ended: backwards
        assert(model.reverseClip(t,c)); // and back, for the tests below
        clip=model.getClip(t,c); clip->startBeat=0; clip->durationBeats=4; clip->contentDurationBeats=4;
    }
    // A one-shot's effective mapping is derived from its length, even when
    // an external producer left an old stretch field. Drag and numeric edits
    // must both preserve that effective mapping when enabling repeats.
    {
        auto* oneShot=model.getClip(t,c);
        oneShot->durationBeats=4; oneShot->contentDurationBeats=2;
        oneShot->contentStretch=1; oneShot->repeatContent=false;
        ui.endEditTool=0;
        for(int settle=0;settle<25;++settle) frame();
        const auto rect=ui.clipScreenRects.front();
        const float x=rect.x2-2, y=(rect.y1+rect.y2)*0.5f;
        frame(1250,ImVec2(x,y),false); frame(1250,ImVec2(x,y),true);
        frame(1250,ImVec2(x+70,y),true); frame(1250,ImVec2(x+70,y),false);
        oneShot=model.getClip(t,c);
        assert(oneShot->repeatContent && oneShot->contentDurationBeats==2);
        assert(std::abs(oneShot->contentStretch-2)<0.00001);
    }
    // Clip menus use the same timing panel and remain balanced in an
    // auto-sized popup, including when the main window is narrow.
    for(int settle=0;settle<25;++settle) frame();
    auto menuRect=ui.clipScreenRects.front();
    ImVec2 menuPoint(menuRect.x1+30,(menuRect.y1+menuRect.y2)*0.5f);
    frame(1250,menuPoint,false);
    io.AddMouseButtonEvent(1,true); frame(1250,menuPoint,false);
    io.AddMouseButtonEvent(1,false); frame(1250,menuPoint,false,"clip-menu");
    io.AddKeyEvent(ImGuiKey_Escape,true); frame();
    io.AddKeyEvent(ImGuiKey_Escape,false); frame();
    // With keyboard navigation disabled, dismiss the menu by clicking outside.
    frame(1250,ImVec2(1100,900),false); frame(1250,ImVec2(1100,900),true);
    frame(1250,ImVec2(1100,900),false); frame();
    assert(ImGui::GetCurrentContext()->OpenPopupStack.empty());
    // Cross-track groups keep their source mappings on repeated drag frames;
    // audio members follow the tool like the rest: with Repeat their slice loops.
    auto* grouped=model.getClip(t,c); grouped->durationBeats=4; grouped->contentDurationBeats=4;
    grouped->contentStretch=1; grouped->repeatContent=true;
    auto* audio=model.getClip(wt,wc); audio->startBeat=4; audio->durationBeats=4;
    audio->contentDurationBeats=4; audio->waveFileDurationBeats=4;
    assert(!model.groupClips({{t,c},{wt,wc}}).empty());
    ui.endEditTool=0;
    for(int settle=0;settle<25;++settle) frame();
    auto groupRect=ui.clipScreenRects.front();
    const float gx=groupRect.x2-2, gy=(groupRect.y1+groupRect.y2)*0.5f;
    frame(1250,ImVec2(gx,gy),false); frame(1250,ImVec2(gx,gy),true);
    frame(1250,ImVec2(gx+35,gy),true); frame(1250,ImVec2(gx+70,gy),true);
    frame(1250,ImVec2(gx+70,gy),false);
    assert(model.getClip(t,c)->repeatContent && model.getClip(t,c)->contentDurationBeats==4);
    assert(model.getClip(wt,wc)->durationBeats>4.5 && model.getClip(wt,wc)->repeatContent);
    assert(model.getClip(wt,wc)->contentDurationBeats==4 && std::abs(model.getClip(wt,wc)->contentStretch-1.0)<1e-9);
    model.getClip(wt,wc)->repeatContent=false; // a one-shot again, for the tests below
    model.ungroupClip(t,c);
    // Structural edits stay deferred, retaining the selected target.
    ui.editorState.editorTrackId=t; ui.editorState.editorClipId=c; ui.editorState.clipEditorOpen=true;
    ui.pendingAddLaneType=1; ui.pendingAddLaneTarget=cutoff; ui.requestAddLane=true;
    frame();
    const auto added=ui.editorState.editorLaneId;
    assert(model.getLane(t,c,added)->bindingIds==std::vector<std::string>{cutoff});
    assert(model.getClip(t,c)->lanes.size()==4);
    ui.pendingRemoveLaneId=added; ui.requestRemoveLane=true; frame();
    assert(model.getClip(t,c)->lanes.size()==3);
    // Right-click the properties pad below its header, including over a
    // control, then activate both menu actions using actual mouse events.
    auto laneAction = [&](const std::string& laneId, int action) {
        frame(); frame();
        const std::string key="##clipProperties"+t+c+laneId;
        ImGuiWindow* panel=nullptr;
        for(auto* window:ImGui::GetCurrentContext()->Windows)
            if(window->Active && std::string(window->Name).find(key)!=std::string::npos) panel=window;
        assert(panel);
        const ImVec2 point(panel->Pos.x+35,panel->Pos.y+36);
        frame(1250,point,false);
        io.AddMouseButtonEvent(1,true); frame(1250,point,false);
        io.AddMouseButtonEvent(1,false); frame(1250,point,false);
        frame();
        assert(!ImGui::GetCurrentContext()->OpenPopupStack.empty());
        auto* popup=ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
        assert(popup);
        const ImVec2 item(popup->Pos.x+30,popup->Pos.y+ImGui::GetStyle().WindowPadding.y+
            ImGui::GetTextLineHeight()*0.5f+action*ImGui::GetTextLineHeightWithSpacing());
        frame(1250,item,false); frame(1250,item,true); frame(1250,item,false);
        frame();
    };
    laneAction(piano,0);
    assert(model.getClip(t,c)->lanes.size()==4);
    const auto duplicate=ui.editorState.editorLaneId;
    assert(duplicate!=piano && model.getLane(t,c,duplicate)->bindingIds==model.getLane(t,c,piano)->bindingIds);
    laneAction(duplicate,1);
    assert(model.getClip(t,c)->lanes.size()==3 && !model.getLane(t,c,duplicate));
    // Deliver an actual OF file-drag event, then let the production draw
    // import it. The WAV fixture contains one second of mono PCM silence.
    const auto samplePath=std::filesystem::temp_directory_path() /
        ("timeline-drop-"+ofToString(ofGetElapsedTimeMicros())+".WAV");
    {
        std::ofstream sample(samplePath,std::ios::binary);
        auto le=[&](uint32_t value,int bytes) {
            for(int i=0;i<bytes;++i) sample.put(static_cast<char>((value>>(i*8))&255));
        };
        sample.write("RIFF",4); le(16036,4); sample.write("WAVEfmt ",8);
        le(16,4); le(1,2); le(1,2); le(8000,4); le(16000,4); le(2,2); le(16,2);
        sample.write("data",4); le(16000,4);
        for(int i=0;i<16000;++i) sample.put(0);
    }
    ui.editorState.clipEditorOpen=false;
    ui.snapEnabled=true;
    model.getViewState().scrollX=80;
    frame();
    auto dropAt=[&](float x,float y,const std::string& path) {
        // A Finder drag can arrive while ImGui still has no mouse position
        // or hovered window. Only the OS drop coordinates identify its target.
        frame(1250,ImVec2(-FLT_MAX,-FLT_MAX));
        frame(1250,ImVec2(-FLT_MAX,-FLT_MAX));
        assert(ImGui::GetCurrentContext()->HoveredWindow==nullptr);
        ofDragInfo event; event.files={path};
        const auto origin=ImGui::GetMainViewport()->Pos;
        event.position=glm::vec2(x-origin.x,y-origin.y);
        ofNotifyEvent(ofEvents().fileDragEvent,event);
        // A dropped file goes through the conversion pass first (a WAV or a
        // MIDI file passes as it is): run here, as the next edit pass would.
        ui.serviceAudioConversions(model);
    };
    auto waveRow=std::find_if(ui.clipDropRows.begin(),ui.clipDropRows.end(),
        [&](const auto& row){return row.trackId==wt;});
    assert(waveRow!=ui.clipDropRows.end());
    const float dx=ui.fileDropBounds.x+100, dy=(waveRow->top+waveRow->bottom)*0.5f;
    const auto originalClips=model.getTrack(wt)->clips.size();
    dropAt(dx,dy,samplePath.string());
    assert(ui.pendingAudioDrops.size()==1);
    const double expectedBeat=ui.pendingAudioDrops.front().beat;
    frame();
    assert(model.getTrack(wt)->clips.size()==originalClips+1);
    const auto imported=model.getTrack(wt)->clips.back();
    assert(imported.waveFilePath==samplePath.string() && imported.waveNumChannels==1);
    assert(imported.waveFileDurationMs==1000 && !imported.repeatContent);
    assert(std::abs(imported.startBeat-expectedBeat)<1e-6);
    assert(std::abs(imported.durationBeats-owner->getTransportState().bpm/60.0)<1e-6);
    {
        // Its waveform: one shape in the clip's ink a channel, in the plot
        // area under the title, with a warm cap where the gain clips it.
        auto* shown=&model.getTrack(wt)->clips.back();
        const auto kept=*shown;
        shown->waveNumChannels=2; shown->waveformPeaks.assign(2*512*2,0.0f);
        for(int ch=0;ch<2;++ch) for(int bin=0;bin<512;++bin) {
            const float level=std::exp(-bin/(ch==0?140.0f:60.0f))*(0.55f+0.45f*std::sin(bin*0.37f+ch));
            shown->waveformPeaks[(ch*512+bin)*2]=-level*0.8f; shown->waveformPeaks[(ch*512+bin)*2+1]=level;
        }
        shown->waveGain=1.4f;
        auto inked=[&](ImU32 color) {
            int count=0;
            for(const auto* list:ImGui::GetDrawData()->CmdLists) for(const auto& v:list->VtxBuffer) count+=v.col==color;
            return count;
        };
        const auto c=model.getTrack(wt)->color;
        // The dropped clip is selected: its ink is lifted like its fill.
        auto lit=[](unsigned char v) { return static_cast<int>(v+(255-v)*0.45f); };
        assert(ui.selectedClips.count({wt,shown->id})>0);
        const ImU32 ink=IM_COL32(lit(c.r),lit(c.g),lit(c.b),235), cap=IM_COL32(255,132,92,235);
        frame(1250,ImVec2(-100,-100),false,"waveform");
        const int forward=inked(ink);
        assert(forward>=2*2*20 && inked(cap)>0);
        float titleBottom=0, top=1e9f;
        for(const auto& rect:ui.clipScreenRects) if(rect.clipId==shown->id) titleBottom=rect.y1+6.0f+ImGui::GetTextLineHeight();
        for(const auto* list:ImGui::GetDrawData()->CmdLists) for(const auto& v:list->VtxBuffer) if(v.col==ink) top=std::min(top,v.pos.y);
        assert(titleBottom>0 && top>=titleBottom);
        shown->waveReverse=true; frame(1250,ImVec2(-100,-100),false,"waveform_reversed");
        assert(inked(ink)==forward);
        shown->waveReverse=false;
        {
            // Fade handles in the plot area's top corners: dragged inward they
            // set the fades, which the clip's volume then goes through.
            auto clipRect=[&] { for(const auto& rect:ui.clipScreenRects) if(rect.clipId==shown->id) return rect; assert(false); return ui.clipScreenRects.front(); };
            frame();
            const auto rect=clipRect();
            const float plotTop=rect.y1+6.0f+ImGui::GetTextLineHeight()+1.0f;
            auto drag=[&](ImVec2 from,ImVec2 to) {
                frame(1250,from,false); frame(1250,from,true);
                for(int i=1;i<=5;++i) frame(1250,ImVec2(from.x+(to.x-from.x)*i/5.0f,from.y+(to.y-from.y)*i/5.0f),true);
                frame(1250,to,false); frame();
            };
            const float clipWidth=rect.x2-rect.x1;
            // The highest the waveform's ink reaches in a slice of the clip (fractions of its width).
            auto inkTop=[&](float from,float to) {
                float top=1e9f;
                for(const auto* list:ImGui::GetDrawData()->CmdLists) for(const auto& v:list->VtxBuffer)
                    if(v.col==ink && v.pos.x>rect.x1+clipWidth*from && v.pos.x<rect.x1+clipWidth*to) top=std::min(top,v.pos.y);
                return top;
            };
            const float unfaded=inkTop(0.01f,0.1f);
            drag(ImVec2(rect.x1+3.0f,plotTop+4.0f),ImVec2(rect.x1+3.0f+clipWidth*0.3f,plotTop+20.0f));
            assert(ui.fadeDragClipId.empty());
            const double length=shown->durationBeats, in=shown->waveFadeInBeats;
            assert(in>length*0.15 && in<length*0.45 && shown->waveFadeOutBeats==0.0);
            drag(ImVec2(rect.x2-3.0f,plotTop+4.0f),ImVec2(rect.x2-3.0f-clipWidth*0.4f,plotTop+4.0f));
            const double out=shown->waveFadeOutBeats;
            assert(out>length*0.25 && out<length*0.55 && shown->waveFadeInBeats==in);
            const auto* waveTrack=model.getTrack(wt);
            const float flat=model.evaluateWaveTrackVolume(*waveTrack,shown->startBeat);
            assert(model.evaluateWaveClipVolume(*waveTrack,*shown,shown->startBeat)==0.0f);
            assert(std::abs(model.evaluateWaveClipVolume(*waveTrack,*shown,shown->startBeat+in*0.5)-flat*0.5f)<1e-4f);
            assert(std::abs(model.evaluateWaveClipVolume(*waveTrack,*shown,shown->startBeat+(in+length-out)*0.5)-flat)<1e-6f);
            // An S by default: slower than a line near silence.
            const float nearEnd=model.evaluateWaveClipVolume(*waveTrack,*shown,shown->startBeat+length-out*0.25);
            assert(nearEnd>0.0f && nearEnd<flat*0.2f);
            // The fades shape the waveform, whatever the track's volume does.
            frame();
            assert(inkTop(0.01f,0.1f)>unfaded+3.0f);
            // The bend handle on a fade's curve: sideways moves the bend, up sharpens it; double-click straightens.
            {
                const float x1=rect.x1-1.0f, inX=x1+(clipWidth+2.0f)*static_cast<float>(in/length);
                const ImVec2 bend(x1+(inX-x1)*0.5f,(plotTop+rect.y2)*0.5f);
                drag(bend,ImVec2(bend.x+(inX-x1)*0.2f,bend.y-15.0f));
                assert(ui.fadeDragClipId.empty() && !ui.fadeTensionDrag);
                assert(std::abs(shown->waveFadeInTension.inflection-0.7f)<0.03f && shown->waveFadeInTension.steepness>2.2f);
                assert(shown->waveFadeInBeats==in && shown->waveFadeOutTension.steepness==2.0f);
                const ImVec2 moved(x1+(inX-x1)*shown->waveFadeInTension.inflection,
                    rect.y2-ofxOceanodeTimelineCurve::sigmoidFlex(shown->waveFadeInTension.inflection,shown->waveFadeInTension.inflection,shown->waveFadeInTension.steepness)*(rect.y2-plotTop));
                frame(1250,ImVec2(-100,-100),false); io.MouseClickedTime[0]=-1.0;
                frame(1250,moved,true); frame(1250,moved,false); frame(1250,moved,true); frame(1250,moved,false); frame();
                assert(shown->waveFadeInTension.inflection==0.5f && shown->waveFadeInTension.steepness==1.0f);
                assert(std::abs(model.evaluateWaveClipVolume(*waveTrack,*shown,shown->startBeat+in*0.25)-flat*0.25f)<1e-4f);
            }
            // A fade cannot cross the other.
            assert(model.setWaveClipFades(model.editSequence(),wt,shown->id,length,out) && std::abs(shown->waveFadeInBeats-(length-out))<1e-9);
            model.setWaveClipFades(model.editSequence(),wt,shown->id,in,out);
            // The gain knob, left of the chance knob: dragged up, louder.
            const float knobY=rect.y1+(6.0f+ImGui::GetTextLineHeight())*0.5f;
            const ImVec2 gainKnob(rect.x2+1.0f-31.0f,knobY);
            const float gainBefore=shown->waveGain;
            drag(gainKnob,ImVec2(gainKnob.x,gainKnob.y-30.0f));
            assert(ui.gainDragClipId.empty() && shown->waveGain>gainBefore+0.5f && shown->chance==1.0f);
            // Pressed again at once: a double-click, back to unity.
            frame(1250,gainKnob,true); frame(1250,gainKnob,false); frame();
            assert(shown->waveGain==1.0f && ui.gainDragClipId.empty());
            // The track's volume curve over the clip, and the waveform drawn
            // as loud as it plays when asked to.
            auto* editTrack=model.getTrack(wt);
            const auto keptTrack=*editTrack;
            editTrack->waveVolumePoints={{shown->startBeat,1.0f},{shown->startBeat+length*0.5,0.3f},{shown->startBeat+length,0.9f}};
            editTrack->waveVolumeTensions.assign(2,ofxOceanodeTimelineCurveTension{});
            frame(1250,ImVec2(-100,-100),false,"waveform_fades");
            assert(inked(IM_COL32(255,220,90,220))>0);
            const float asFile=inkTop(0.0f,1.0f);
            editTrack->waveVolumeShapesWaveform=true;
            frame(1250,ImVec2(-100,-100),false,"waveform_played");
            assert(inkTop(0.0f,1.0f)>asFile+1.0f); // the volume curve pulls it down
            {
                // A second clip over this one's end: the two crossfade over
                // the overlap, in the crossfade's own colour, with no handles there.
                editTrack->waveVolumeShapesWaveform=false;
                const auto firstId=shown->id;
                auto copy=*shown;
                const auto secondId=model.createClip(wt,"Second",copy.startBeat+length*0.7,length);
                auto* second=model.getClip(wt,secondId);
                const auto placed=*second;
                *second=copy; second->id=placed.id; second->name=placed.name; second->startBeat=placed.startBeat;
                second->waveFadeInBeats=0.0; second->waveFadeOutBeats=0.0;
                shown=model.getClip(wt,firstId);
                const auto* crossTrack=model.getTrack(wt);
                const auto a=ofxOceanodeTimelineWaveform::resolveFades(*crossTrack,*shown), b=ofxOceanodeTimelineWaveform::resolveFades(*crossTrack,*second);
                assert(a.crossOut && !a.crossIn && b.crossIn && a.crossOutClipId==secondId); // (the track's other clip may follow the second)
                assert(std::abs(a.out-length*0.3)<1e-9 && std::abs(b.in-length*0.3)<1e-9);
                frame(1250,ImVec2(-100,-100),false,"waveform_crossfade");
                assert(inked(IM_COL32(255,150,200,230))>0);
                {
                    // A right-click in the overlap: the clip menu, with the crossfade's curve.
                    const auto r=clipRect();
                    const ImVec2 inOverlap(r.x2-8.0f,(plotTop+r.y2)*0.5f);
                    frame(1250,inOverlap,false);
                    io.AddMouseButtonEvent(1,true); frame(1250,inOverlap,false);
                    io.AddMouseButtonEvent(1,false); frame(1250,inOverlap,false); frame(1250,inOverlap,false,"waveform_crossfade_menu");
                    ImGui::ClosePopupsOverWindow(nullptr,false); frame();
                }
                model.removeClip(wt,secondId);
                shown=model.getClip(wt,firstId);
                editTrack=model.getTrack(wt);
                editTrack->waveVolumeShapesWaveform=true;
                frame();
            }
            const auto saved=model.toJson();
            const auto fadeIn=shown->waveFadeInBeats, fadeOut=shown->waveFadeOutBeats;
            const auto shownId=shown->id;
            *editTrack=keptTrack;
            shown=&model.getTrack(wt)->clips.back();
            // Fades and the flag are saved.
            bool savedFades=false, savedFlag=false;
            for(const auto& trackJson:saved["timelines"][0]["tracks"]) {
                savedFlag|=trackJson.value("waveVolumeShapesWaveform",false);
                for(const auto& clipJson:trackJson["clips"]) if(clipJson["id"]==shownId)
                    savedFades=clipJson.value("waveFadeInBeats",0.0)==fadeIn && clipJson.value("waveFadeOutBeats",0.0)==fadeOut;
            }
            assert(savedFades && savedFlag);
            // Each drag was a step of its own: undone, back to the clip without fades.
            int steps=0;
            do { assert(model.undoTimelineEdit()); shown=&model.getTrack(wt)->clips.back(); ++steps; } while(shown->waveFadeInBeats>0.0);
            assert(steps>=3 && shown->waveFadeOutBeats==0.0 && shown->waveGain==gainBefore);
        }
        // A cache of another shape draws nothing rather than reading past it.
        shown->waveformPeaks.resize(7); frame();
        assert(inked(ink)==0);
        *shown=kept; frame();
    }
    assert(model.undoTimelineEdit()); assert(model.getTrack(wt)->clips.size()==originalClips);
    assert(model.redoTimelineEdit()); assert(model.getTrack(wt)->clips.size()==originalClips+1);
    const auto trackCount=model.editSequence().tracks.size();
    auto normalRow=std::find_if(ui.clipDropRows.begin(),ui.clipDropRows.end(),
        [&](const auto& row){return row.trackId==t;});
    assert(normalRow!=ui.clipDropRows.end());
    const float normalY=(normalRow->top+normalRow->bottom)*0.5f;
    dropAt(dx,normalY,samplePath.string()); frame();
    assert(model.editSequence().tracks.size()==trackCount+1);
    {
        // The new Wave track opens right under the track the file was dropped on.
        const auto& tracks=model.editSequence().tracks;
        const auto under=std::find_if(tracks.begin(),tracks.end(),[&](const auto& track){return track.id==t;});
        assert(under!=tracks.end() && under+1!=tracks.end());
        assert((under+1)->isWaveTrack && (under+1)->clips.size()==1 && (under+1)->parentId==under->parentId);
    }
    assert(model.undoTimelineEdit()); assert(model.editSequence().tracks.size()==trackCount);
    {
        // A MIDI file dropped where no instrument row is: a new track named
        // after it, right under the track it was dropped on, with one piano
        // roll clip holding its notes, as long as the file in whole bars.
        namespace midi=ofxOceanodeTimelineMidiFile;
        const auto stamp=ofToString(ofGetElapsedTimeMicros());
        const auto midiPath=std::filesystem::temp_directory_path()/("timeline-drop-"+stamp+".MID");
        const std::vector<ofxOceanodeTimelinePianoNote> phrase={{0,1,38,0.8f,1},{2,1.5,90,0.5f,1},{5,0.5,60,1.0f,1}};
        assert(midi::save(midiPath.string(),phrase,6.0));
        const double bar=model.getBeatsPerBar();
        const double expectedLength=std::ceil(6.0/bar-1e-6)*bar;
        const auto clipsOnT=model.getTrack(t)->clips.size();
        dropAt(dx,normalY,midiPath.string());
        assert(ui.pendingAudioDrops.size()==1 && ui.pendingAudioDrops.front().noteTrackId.empty());
        const double midiBeat=ui.pendingAudioDrops.front().beat;
        frame();
        assert(model.editSequence().tracks.size()==trackCount+1 && model.getTrack(t)->clips.size()==clipsOnT);
        {
            const auto& tracks=model.editSequence().tracks;
            const auto under=std::find_if(tracks.begin(),tracks.end(),[&](const auto& track){return track.id==t;});
            assert(under!=tracks.end() && under+1!=tracks.end());
            const auto& made=*(under+1);
            assert(!made.isWaveTrack && made.parentId==under->parentId && made.clips.size()==1);
            assert(made.name==ofFilePath::getBaseName(midiPath.string()));
            const auto& clip=made.clips.front();
            assert(std::abs(clip.startBeat-midiBeat)<1e-6 && std::abs(clip.durationBeats-expectedLength)<1e-6);
            assert(std::abs(clip.contentDurationBeats-expectedLength)<1e-6);
            assert(clip.lanes.size()==1 && clip.lanes.front().type==ofxOceanodeTimelineLaneType::PianoRoll);
            const auto& notes=clip.lanes.front().pianoNotes;
            assert(notes.size()==3 && notes[0].pitch==38 && notes[1].pitch==90 && notes[2].pitch==60);
            assert(std::abs(notes[1].startBeat-2.0)<1e-6 && std::abs(notes[1].durationBeats-1.5)<1e-6);
            assert(clip.lanes.front().pianoHighPitch>=90 && clip.lanes.front().pianoLowPitch<=38);
            assert(ui.selectedClips.count({made.id,clip.id})==1);
        }
        assert(model.undoTimelineEdit()); assert(model.editSequence().tracks.size()==trackCount);
        // Not MIDI inside, and a file with no notes: nothing is made.
        const auto badPath=std::filesystem::temp_directory_path()/("timeline-drop-bad-"+stamp+".mid");
        { std::ofstream bad(badPath,std::ios::binary); bad<<"not a midi file"; }
        dropAt(dx,normalY,badPath.string()); frame();
        assert(midi::save(badPath.string(),{},4.0));
        dropAt(dx,normalY,badPath.string()); frame();
        assert(model.editSequence().tracks.size()==trackCount && model.getTrack(t)->clips.size()==clipsOnT);
        // Hover feedback: an outline as long as the clip will be, the model untouched.
        frame();
        const auto hoverModel=model.toJson();
        ui.updateAudioDropPreview({midiPath.string(),badPath.string()},dx,normalY);
        assert(ui.audioDropPreviewActive && ui.audioDropPreviewFiles.size()==1);
        assert(ui.audioDropPreviewFiles.front().midi && ui.audioDropPreviewFiles.front().midiBeats==expectedLength);
        frame(1250,ImVec2(-FLT_MAX,-FLT_MAX));
        {
            float previewLeft=FLT_MAX, previewRight=-FLT_MAX;
            for(const auto* list : ImGui::GetDrawData()->CmdLists)
                for(const auto& vertex : list->VtxBuffer)
                    if(vertex.col==IM_COL32(100,210,255,240)) {
                        previewLeft=std::min(previewLeft,vertex.pos.x);
                        previewRight=std::max(previewRight,vertex.pos.x);
                    }
            const double previewBeat=ui.audioDropTarget.beat;
            const float expectedLeft=ui.fileDropOriginX+ui.beatToPixels(model,previewBeat,ui.fileDropBpm);
            const float expectedRight=ui.fileDropOriginX+ui.beatToPixels(model,previewBeat+expectedLength,ui.fileDropBpm);
            assert(std::abs(previewLeft-expectedLeft)<2 && std::abs(previewRight-expectedRight)<2);
        }
        assert(model.toJson()==hoverModel && ui.pendingAudioDrops.empty());
        ui.updateAudioDropPreview({},dx,normalY);
        assert(!ui.audioDropPreviewActive);
        frame();
        // A Wave file and a MIDI file dropped together: a track each, one undo step.
        ui.queueAudioDrop({samplePath.string(),midiPath.string()},dx,normalY); ui.serviceAudioConversions(model);
        assert(ui.pendingAudioDrops.size()==1 && ui.pendingAudioDrops.front().files.size()==2);
        frame();
        assert(model.editSequence().tracks.size()==trackCount+2);
        assert(model.undoTimelineEdit()); assert(model.editSequence().tracks.size()==trackCount);
        // On an instrument's row: a clip of its note routing group, on that
        // track, playing what the group plays. No new track.
        assert(model.getTrack(t)->bindings.size()>=2);
        frame();
        auto rowOfT=std::find_if(ui.clipDropRows.begin(),ui.clipDropRows.end(),[&](const auto& row){return row.trackId==t;});
        assert(rowOfT!=ui.clipDropRows.end());
        const std::string pitchId=rowOfT->bindingId.empty() ? model.getTrack(t)->bindings[0].id : rowOfT->bindingId;
        std::string gateId;
        for(const auto& binding : model.getTrack(t)->bindings) if(binding.id!=pitchId && gateId.empty()) gateId=binding.id;
        const auto beforeGroup=model.toJson();
        const auto groupId=model.createNoteGroup(t,"Drop notes",pitchId,gateId,std::string());
        assert(!groupId.empty());
        frame();
        rowOfT=std::find_if(ui.clipDropRows.begin(),ui.clipDropRows.end(),[&](const auto& row){
            return row.trackId==t && (row.bindingId.empty() || row.bindingId==pitchId || row.bindingId==gateId);});
        assert(rowOfT!=ui.clipDropRows.end());
        dropAt(dx,(rowOfT->top+rowOfT->bottom)*0.5f,midiPath.string());
        assert(ui.pendingAudioDrops.size()==1 && ui.pendingAudioDrops.front().noteTrackId==t);
        assert(ui.pendingAudioDrops.front().noteGroupId==groupId);
        frame();
        assert(model.editSequence().tracks.size()==trackCount && model.getTrack(t)->clips.size()==clipsOnT+1);
        {
            const ofxOceanodeTimelineClip* made=nullptr;
            for(const auto& clip : model.getTrack(t)->clips)
                if(clip.name==ofFilePath::getBaseName(midiPath.string())) made=&clip;
            assert(made!=nullptr && made->lanes.size()==1);
            const auto& lane=made->lanes.front();
            assert(lane.type==ofxOceanodeTimelineLaneType::PianoRoll && lane.pianoNotes.size()==3);
            assert(lane.pianoPitchBindingId==pitchId && lane.pianoGateBindingId==gateId);
            // The whole file is its content; its end stops at the track's next clip.
            assert(std::abs(made->contentDurationBeats-expectedLength)<1e-6);
            double room=expectedLength;
            for(const auto& other : model.getTrack(t)->clips)
                if(other.id!=made->id && other.startBeat>made->startBeat+1e-9) room=std::min(room,other.startBeat-made->startBeat);
            assert(std::abs(made->durationBeats-std::max(bar,room))<1e-6);
        }
        assert(model.undoTimelineEdit()); assert(model.getTrack(t)->clips.size()==clipsOnT);
        // (The group was this block's own: the timeline goes on as it was.)
        model.removeNoteGroup(t,groupId,false);
        assert(model.toJson()==beforeGroup);
        frame();
        std::filesystem::remove(midiPath); std::filesystem::remove(badPath);
    }
    // Unsupported files, unreadable WAVs, and drops outside the canvas leave
    // no empty tracks or placeholder clips behind.
    dropAt(dx,normalY,"/tmp/not-audio.txt"); frame();
    dropAt(dx,normalY,"/tmp/missing-timeline-drop.wav"); frame();
    dropAt(ui.fileDropBounds.x-40,normalY,samplePath.string()); frame();
    assert(model.editSequence().tracks.size()==trackCount);
    assert(model.getTrack(wt)->clips.size()==originalClips+1);
    // A secondary platform viewport supplies desktop coordinates directly;
    // it never emits the main OF window's fileDragEvent.
    frame();
    ui.fileDropMainViewport=false;
    ui.queueAudioDrop({samplePath.string()},dx,normalY); ui.serviceAudioConversions(model);
    assert(ui.pendingAudioDrops.size()==1);
    frame();
    assert(model.editSequence().tracks.size()==trackCount+1);
    assert(model.undoTimelineEdit());
    // Hover feedback uses the file's duration and the same snap/zoom mapping
    // as the import, while leaving the model and undo history untouched.
    frame();
    const auto hoverModel=model.toJson();
    const auto previewRow=std::find_if(ui.clipDropRows.begin(),ui.clipDropRows.end(),
        [&](const auto& row){return row.trackId==wt;});
    assert(previewRow!=ui.clipDropRows.end());
    const float px=ui.fileDropBounds.x+100, py=(previewRow->top+previewRow->bottom)*0.5f;
    ui.updateAudioDropPreview({samplePath.string()},px,py);
    assert(ui.audioDropPreviewActive && ui.audioDropPreviewFiles.size()==1);
    assert(ui.audioDropPreviewFiles.front().durationSeconds==1.0);
    frame(1250,ImVec2(-FLT_MAX,-FLT_MAX),false,"audio-drop-preview");
    float previewLeft=FLT_MAX, previewRight=-FLT_MAX;
    for(const auto* list : ImGui::GetDrawData()->CmdLists)
        for(const auto& vertex : list->VtxBuffer)
            if(vertex.col==IM_COL32(100,210,255,240)) {
                previewLeft=std::min(previewLeft,vertex.pos.x);
                previewRight=std::max(previewRight,vertex.pos.x);
            }
    const double previewBeat=std::max(0.0,ui.snapBeat(ui.pixelsToBeat(model,
        px-ui.fileDropOriginX,ui.fileDropBpm,ui.fileDropEndBeat)));
    const float expectedLeft=ui.fileDropOriginX+ui.beatToPixels(model,previewBeat,ui.fileDropBpm);
    const float expectedRight=ui.fileDropOriginX+ui.beatToPixels(model,
        previewBeat+ui.fileDropBpm/60.0,ui.fileDropBpm);
    assert(std::abs(previewLeft-expectedLeft)<2 && std::abs(previewRight-expectedRight)<2);
    assert(model.toJson()==hoverModel && ui.pendingAudioDrops.empty());
    // The drop lands where its outline was, whatever position comes with it.
    ui.queueAudioDrop({samplePath.string()},px+37,ui.fileDropBounds.y+2); ui.serviceAudioConversions(model);
    assert(ui.pendingAudioDrops.size()==1 && ui.pendingAudioDrops.front().trackId==wt);
    assert(ui.pendingAudioDrops.front().beat==previewBeat);
    ui.pendingAudioDrops.clear();
    {
        // A Wave clip moves to another Wave track as it is, and to no other kind.
        const auto wt2=model.createWaveTrack("Other");
        const auto movedId=model.getTrack(wt)->clips.back().id;
        const auto count=model.getTrack(wt)->clips.size();
        assert(model.moveClipToTrack(wt,movedId,wt2));
        assert(model.getTrack(wt)->clips.size()==count-1 && model.getClip(wt2,movedId)!=nullptr);
        assert(!model.moveClipToTrack(wt2,movedId,t) && !model.moveClipToTrack(wt2,movedId,wt2));
        assert(model.moveClipToTrack(wt2,movedId,wt) && model.getTrack(wt)->clips.size()==count);
        assert(model.removeTrack(wt2));
        assert(model.toJson()==hoverModel);
    }
    {
        // Dragged onto another Wave track's row, the clip goes there, still
        // selected, at the beat it is dragged to; one undo brings it back.
        const auto wt2=model.createWaveTrack("Other");
        frame();
        const auto movedId=model.getTrack(wt)->clips.back().id;
        const double startBefore=model.getClip(wt,movedId)->startBeat;
        const auto from=std::find_if(ui.clipScreenRects.begin(),ui.clipScreenRects.end(),[&](const auto& r){return r.clipId==movedId;});
        const auto to=std::find_if(ui.clipDropRows.begin(),ui.clipDropRows.end(),[&](const auto& r){return r.trackId==wt2;});
        assert(from!=ui.clipScreenRects.end() && to!=ui.clipDropRows.end());
        const ImVec2 a((from->x1+from->x2)*0.5f,from->y2-6.0f), b(a.x,(to->top+to->bottom)*0.5f);
        frame(1250,a,false); frame(1250,a,true);
        for(int i=1;i<=5;++i) frame(1250,ImVec2(a.x,a.y+(b.y-a.y)*i/5.0f),true);
        assert(ui.draggingTrackId==wt2);
        frame(1250,b,false); frame();
        assert(model.getClip(wt,movedId)==nullptr && model.getClip(wt2,movedId)!=nullptr);
        assert(std::abs(model.getClip(wt2,movedId)->startBeat-startBefore)<1e-9);
        assert(ui.selectedClips.count({wt2,movedId})==1);
        assert(model.undoTimelineEdit());
        assert(model.getClip(wt,movedId)!=nullptr && model.getClip(wt2,movedId)==nullptr);
        assert(model.redoTimelineEdit());
        assert(model.getClip(wt,movedId)==nullptr && model.getClip(wt2,movedId)!=nullptr);
        // Not onto a track of another kind: it stays on a Wave track (the last one crossed).
        frame();
        const auto back=std::find_if(ui.clipScreenRects.begin(),ui.clipScreenRects.end(),[&](const auto& r){return r.clipId==movedId;});
        const auto other=std::find_if(ui.clipDropRows.begin(),ui.clipDropRows.end(),[&](const auto& r){return r.trackId==t;});
        assert(back!=ui.clipScreenRects.end() && other!=ui.clipDropRows.end());
        const ImVec2 c((back->x1+back->x2)*0.5f,back->y2-6.0f), d(c.x,(other->top+other->bottom)*0.5f);
        frame(1250,c,false); frame(1250,c,true);
        for(int i=1;i<=5;++i) frame(1250,ImVec2(c.x,c.y+(d.y-c.y)*i/5.0f),true);
        frame(1250,d,false); frame();
        assert(model.getClip(t,movedId)==nullptr);
        assert((model.getClip(wt,movedId)!=nullptr)!=(model.getClip(wt2,movedId)!=nullptr));
        if(model.getClip(wt2,movedId)!=nullptr) assert(model.moveClipToTrack(wt2,movedId,wt));
        assert(model.removeTrack(wt2));
        frame();
    }
    ui.updateAudioDropPreview({"/tmp/missing-timeline-preview.wav"},px,py);
    assert(!ui.audioDropPreviewActive && ui.audioDropPreviewFiles.empty());
    ui.updateAudioDropPreview({samplePath.string()},px,py);
    assert(ui.audioDropPreviewActive);
    ui.updateAudioDropPreview({},px,py); // cancelled/exited drag
    assert(!ui.audioDropPreviewActive);
    std::filesystem::remove(samplePath);
    // Duplicate track through its real context menu, with the mutation deferred
    // until after track drawing. Its new row is selected and the edit is undoable.
    frame();
    const auto trackBefore=model.toJson()["timelines"][0]["tracks"];
    const auto row=std::find_if(ui.clipDropRows.begin(),ui.clipDropRows.end(),[&](const auto& r){return r.trackId==t;});
    assert(row!=ui.clipDropRows.end());
    const ImVec2 pad(ui.fileDropBounds.x-180,(row->top+row->bottom)*0.5f);
    frame(1250,pad,false);io.AddMouseButtonEvent(1,true);frame(1250,pad,false);
    io.AddMouseButtonEvent(1,false);frame(1250,pad,false);frame();
    assert(!ImGui::GetCurrentContext()->OpenPopupStack.empty());
    auto* trackMenu=ImGui::GetCurrentContext()->OpenPopupStack.back().Window;assert(trackMenu);
    // "Duplicate track", wherever the menu has it (other entries follow it):
    // found by hovering up from the bottom.
    const ImGuiID duplicateId=trackMenu->GetID("Duplicate track");
    ImVec2 duplicatePoint(-1,-1);
    for(float y=trackMenu->Pos.y+trackMenu->Size.y-4.0f;y>trackMenu->Pos.y && duplicatePoint.x<0;y-=4.0f) {
        frame(1250,ImVec2(trackMenu->Pos.x+50,y),false);
        if(ImGui::GetCurrentContext()->HoveredId==duplicateId) duplicatePoint=ImVec2(trackMenu->Pos.x+50,y);
    }
    assert(duplicatePoint.x>=0);
    frame(1250,duplicatePoint,false);frame(1250,duplicatePoint,true);frame(1250,duplicatePoint,false);
    assert(model.editSequence().tracks.size()==trackBefore.size()+1 && ui.selectedTracks.size()==1);
    const auto duplicatedTrack=*ui.selectedTracks.begin();assert(duplicatedTrack!=t);
    assert(model.getTrack(duplicatedTrack)->clips.size()==model.getTrack(t)->clips.size());
    assert(model.undoTimelineEdit() && model.toJson()["timelines"][0]["tracks"]==trackBefore);frame();
    model.beginTimelineEdit();ui.breakClipLanesRequest={t,c};frame();
    assert(!model.getClip(t,c) && ui.selectedTracks.size()==3);
    for(const auto& id:ui.selectedTracks) {
        const auto* track=model.getTrack(id);assert(track && track->clips.size()==1 && track->clips[0].lanes.size()==1);
    }
    assert(model.undoTimelineEdit() && model.toJson()["timelines"][0]["tracks"]==trackBefore);
    // Reproduce the reported restriction: bind to a second node parameter
    // that has never been published to this track or any other track.
    auto& otherNode=owner->createNode(std::make_unique<ClarityProbe>(),2);
    const auto newTarget=owner->getTimelineParameterPath(static_cast<ofxOceanodeAbstractParameter&>(otherNode.getParameters().get("Cutoff")));
    const auto paths=ui.patchTargetPaths();
    const auto pathIndex=std::find(paths.begin(),paths.end(),newTarget)-paths.begin();
    assert(pathIndex<paths.size());
    ui.editorState.editorTrackId=t;ui.editorState.editorClipId=c;ui.editorState.editorLaneId=curve;ui.editorState.clipEditorOpen=true;
    frame();
    for(int i=0;i<ImGui::GetCurrentContext()->TabBars.GetMapSize();++i) {
        auto* bar=ImGui::GetCurrentContext()->TabBars.TryGetMapData(i);if(!bar)continue;
        for(auto& tab:bar->Tabs)if(std::string(ImGui::TabBarGetTabName(bar,&tab))=="Targets")bar->NextSelectedTabId=tab.ID;
    }
    frame();frame();
    ImGuiWindow* targetPanel=nullptr;
    const std::string targetPanelKey="##clipProperties"+t+c+curve;
    for(auto* window:ImGui::GetCurrentContext()->Windows)
        if(window->Active && std::string(window->Name).find(targetPanelKey)!=std::string::npos)targetPanel=window;
    assert(targetPanel);
    // (The lane's summary line above the tabs is gone: one text line higher.)
    const ImVec2 addTargetPoint(targetPanel->Pos.x+40,targetPanel->Pos.y+66-ImGui::GetTextLineHeightWithSpacing());
    frame(1250,addTargetPoint,false);frame(1250,addTargetPoint,true);frame(1250,addTargetPoint,false);
    frame(1250,ImVec2(-100,-100),false,"patch-targets");
    assert(!ImGui::GetCurrentContext()->OpenPopupStack.empty());
    auto* targetPopup=ImGui::GetCurrentContext()->OpenPopupStack.back().Window;assert(targetPopup);
    const auto beforeTargets=model.toJson()["timelines"][0]["tracks"];
    const ImVec2 targetItem(targetPopup->Pos.x+40,targetPopup->Pos.y+targetPopup->WindowPadding.y+
        ImGui::GetFrameHeight()+ImGui::GetStyle().ItemSpacing.y+
        pathIndex*ImGui::GetTextLineHeightWithSpacing()+ImGui::GetTextLineHeight()*0.5f);
    frame(1250,targetItem,false);frame(1250,targetItem,true);frame(1250,targetItem,false);
    assert(model.getTrack(t)->bindings.size()==4);
    std::string newBinding;
    for(const auto& binding:model.getTrack(t)->bindings)if(binding.parameterPath==newTarget)newBinding=binding.id;
    assert(!newBinding.empty());
    const auto& routed=model.getLane(t,c,curve)->bindingIds;
    assert(std::find(routed.begin(),routed.end(),newBinding)!=routed.end());
    assert(model.undoTimelineEdit() && model.toJson()["timelines"][0]["tracks"]==beforeTargets);

    // Parameter menus add a lane to the selected clip, reusing a binding
    // if it already exists on the track, and focus the visible lane editor.
    auto& addedParameter=static_cast<ofxOceanodeAbstractParameter&>(otherNode.getParameters().get("Pitch"));
    ui.targetsView=false; ui.selectedClips={{t,c}};
    const auto laneCount=model.getClip(t,c)->lanes.size();
    const auto clipCount=model.getTrack(t)->clips.size();
    assert(model.requestParameterLane(t,addedParameter)); frame(); frame();
    assert(model.getClip(t,c)->lanes.size()==laneCount+1 && model.getTrack(t)->clips.size()==clipCount);
    const auto addedLane=ui.editorState.editorLaneId;
    assert(ui.editorState.clipEditorOpen && ui.editorState.editorClipId==c);
    assert(model.getLane(t,c,addedLane)->bindingIds.size()==1);
    assert(model.requestParameterLane(t,addedParameter)); frame();
    assert(model.getClip(t,c)->lanes.size()==laneCount+1 && ui.editorState.editorLaneId==addedLane);
    const auto second=model.createClip(t,"Second phrase",20,4);
    ui.selectedClips={{t,second}};
    assert(model.requestParameterLane(t,addedParameter)); frame();
    assert(model.getClip(t,second)->lanes.size()==1 && ui.editorState.editorClipId==second);
    assert(model.getClip(t,second)->lanes.front().bindingIds==model.getLane(t,c,addedLane)->bindingIds);
    // An empty track gets a visible clip/lane at the playhead. A wave track
    // rejects automation, and requests cannot survive a timeline clear.
    const auto emptyTrack=model.createTrack("Empty");
    assert(model.requestParameterLane(emptyTrack,addedParameter)); frame();
    assert(model.getTrack(emptyTrack)->clips.size()==1);
    assert(model.getTrack(emptyTrack)->clips.front().lanes.size()==1);
    assert(ui.editorState.editorTrackId==emptyTrack && ui.editorState.clipEditorOpen);
    assert(!model.requestParameterLane(wt,addedParameter));
    assert(!model.requestParameterLane("missing",addedParameter));
    const auto lfoOnly=model.createTrack("LFO only");
    const auto lb=model.addBinding(lfoOnly,addedParameter);
    const auto oldLfo=[&]{ const auto lfoClipId=model.createClip(lfoOnly,"LFO",0,4); const auto lfoLaneId=model.createLane(lfoOnly,lfoClipId,"LFO",ofxOceanodeTimelineLaneType::Lfo); const std::string lfoTarget=lb; if(!lfoTarget.empty()) model.addBindingToLane(lfoOnly,lfoClipId,lfoLaneId,lfoTarget); return lfoClipId; }();
    assert(model.requestParameterLane(lfoOnly,addedParameter)); frame();
    // A clip holding an LFO lane is an ordinary clip: the parameter goes in it.
    assert(model.getTrack(lfoOnly)->clips.size()==1 && ui.editorState.editorClipId==oldLfo);

    // A parameter's "Add to Timeline" opens one dialog: New Track... names the
    // track and the clip, a track gets a new clip; Create makes it all at once
    // (one undo step) driving the parameter and opens it, Cancel makes nothing.
    auto popupOpen=[&]() { return !ImGui::GetCurrentContext()->OpenPopupStack.empty(); };
    auto confirmModal=[&](const char* label) {   // the button, found down the dialog's left edge
        auto* popup=ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
        const ImGuiID button=ImHashStr(label,0,popup->ID);
        const float x=popup->Pos.x+ImGui::GetStyle().WindowPadding.x+6;
        for(float y=popup->Pos.y;y<popup->Pos.y+popup->Size.y;y+=2) {
            frame(1250,ImVec2(x,y),false);
            if(ImGui::GetCurrentContext()->HoveredId!=button) continue;
            frame(1250,ImVec2(x,y),true); frame(1250,ImVec2(x,y),false); frame();
            return true;
        }
        return false;
    };
    {
        const auto editorBefore=ui.editorState; const auto selectionBefore=ui.selectedClips;
        const auto mainRef=model.getEditTarget();
        auto& filter=static_cast<ofxOceanodeAbstractParameter&>(otherNode.getParameters().get("Cutoff"));
        const std::string filterPath=owner->getTimelineParameterPath(filter);
        const auto tracksBefore=model.toJson()["timelines"][0]["tracks"];
        const auto trackCount=model.editSequence().tracks.size();
        {
            // The parameter's own menu, Add to Timeline hovered: every timeline
            // with New Track... and its tracks under it (a screenshot only).
            auto menuFrame=[&](ImVec2 mouse,const char* shot) {
                io.AddMousePosEvent(mouse.x,mouse.y);
                ImGui::NewFrame();
                ImGui::SetNextWindowPos(ImVec2(0,0)); ImGui::SetNextWindowSize(ImVec2(1250,980));
                ImGui::Begin("Timeline",nullptr,ImGuiWindowFlags_NoDecoration);
                if(!ImGui::IsPopupOpen("##parameterMenu")) { ImGui::SetNextWindowPos(ImVec2(300,200)); ImGui::OpenPopup("##parameterMenu"); }
                if(ImGui::BeginPopup("##parameterMenu")) { owner->getAutomationExtension()->drawParameterMenu(filter); ImGui::EndPopup(); }
                ImGui::End(); ImGui::Render();
                if(shot) capture(shot,atlas,aw,ah);
            };
            menuFrame(ImVec2(-100,-100),nullptr);
            const ImVec2 addItem(330,200+ImGui::GetStyle().WindowPadding.y+ImGui::GetTextLineHeight()*0.5f);
            for(int i=0;i<30;++i) menuFrame(addItem,nullptr);
            menuFrame(addItem,"add-to-timeline-menu");
            // A track (the third row: Main, New Track..., Synth phrases): New Lane / New Clip.
            auto* list=ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
            const ImVec2 trackItem(list->Pos.x+40,list->Pos.y+ImGui::GetStyle().WindowPadding.y+ImGui::GetTextLineHeightWithSpacing()*2.5f);
            for(int i=0;i<30;++i) menuFrame(ImVec2(addItem.x+60,trackItem.y),nullptr);   // across, then down
            for(int i=0;i<30;++i) menuFrame(trackItem,nullptr);
            menuFrame(trackItem,"add-to-timeline-track");
            ImGui::ClosePopupToLevel(0,true); frame();
        }
        model.requestParameterClip({mainRef,"",filterPath}); frame(); frame(1250,ImVec2(-100,-100),false,"add-to-timeline-dialog");
        assert(popupOpen() && ui.parameterClipType==1);   // a float: Curve
        assert(std::string(ui.parameterClipTrackName)=="Cutoff" && std::string(ui.parameterClipName)=="Cutoff");
        // The track name is focused and selected: typing replaces it.
        io.AddInputCharactersUTF8("Filter"); frame();
        std::strcpy(ui.parameterClipName,"Sweep");
        assert(confirmModal("Create Track and Clip") && !popupOpen());
        assert(model.editSequence().tracks.size()==trackCount+1);
        const auto& made=model.editSequence().tracks.back();
        assert(made.name=="Filter" && made.bindings.size()==1 && made.bindings[0].parameterPath==filterPath);
        assert(made.clips.size()==1 && made.clips[0].name=="Sweep" && made.clips[0].lanes.size()==1);
        assert(made.clips[0].lanes[0].type==ofxOceanodeTimelineLaneType::Curve);
        assert(made.clips[0].lanes[0].bindingIds==std::vector<std::string>{made.bindings[0].id});
        assert(ui.editorState.clipEditorOpen && ui.editorState.editorTrackId==made.id && ui.editorState.editorClipId==made.clips[0].id);
        assert(model.undoTimelineEdit() && model.toJson()["timelines"][0]["tracks"]==tracksBefore);
        // A track that already has the parameter: a new clip on its row.
        const std::string pitchPath=owner->getTimelineParameterPath(addedParameter);
        const auto clipsBefore=model.getTrack(t)->clips.size(), bindingsBefore=model.getTrack(t)->bindings.size();
        std::string pitchBinding;
        for(const auto& binding:model.getTrack(t)->bindings) if(binding.parameterPath==pitchPath) pitchBinding=binding.id;
        assert(!pitchBinding.empty());
        model.requestParameterClip({mainRef,t,pitchPath}); frame(); frame();
        assert(popupOpen() && confirmModal("Create Clip") && !popupOpen());
        assert(model.getTrack(t)->clips.size()==clipsBefore+1 && model.getTrack(t)->bindings.size()==bindingsBefore);
        const auto* added=model.getClip(t,ui.editorState.editorClipId);
        assert(added && added->name=="Pitch" && added->lanes.size()==1 && added->lanes[0].bindingIds==std::vector<std::string>{pitchBinding});
        assert(model.undoTimelineEdit() && model.getTrack(t)->clips.size()==clipsBefore);
        // New Lane: a lane driving it in one of the track's clips (the selected
        // one), on a row made for the parameter; undone at once.
        ui.selectedClips={{t,c}};
        const auto lanesBefore=model.getClip(t,c)->lanes.size();
        const auto tracksBeforeLane=model.toJson()["timelines"][0]["tracks"];
        model.requestParameterClip({mainRef,t,filterPath,ofxOceanodeTimelineManager::ParameterClipRequest::Kind::Lane}); frame(); frame(1250,ImVec2(-100,-100),false,"add-to-timeline-lane");
        assert(popupOpen() && ui.parameterLaneClipId==c && ui.parameterClipType==1);
        assert(confirmModal("Create Lane") && !popupOpen());
        assert(model.getClip(t,c)->lanes.size()==lanesBefore+1);
        std::string filterBinding;
        for(const auto& binding:model.getTrack(t)->bindings) if(binding.parameterPath==filterPath) filterBinding=binding.id;
        const auto& newLane=model.getClip(t,c)->lanes.back();
        assert(!filterBinding.empty() && newLane.bindingIds==std::vector<std::string>{filterBinding});
        assert(newLane.name==filterPath && newLane.type==ofxOceanodeTimelineLaneType::Curve); // the whole path, node included
        assert(ui.editorState.clipEditorOpen && ui.editorState.editorClipId==c && ui.editorState.editorLaneId==newLane.id);
        assert(model.undoTimelineEdit() && model.toJson()["timelines"][0]["tracks"]==tracksBeforeLane);
        // New Target: an existing lane (the one being edited, in the selected
        // clip) drives it too, on a row made for it; a lane it already drives
        // cannot take it again.
        ui.selectedClips={{t,c}}; ui.editorState.clipEditorOpen=true;
        ui.editorState.editorTrackId=t; ui.editorState.editorClipId=c; ui.editorState.editorLaneId=curve; frame();
        const auto targetsBefore=model.getLane(t,c,curve)->bindingIds;
        model.requestParameterClip({mainRef,t,filterPath,ofxOceanodeTimelineManager::ParameterClipRequest::Kind::Target});
        frame(); frame(1250,ImVec2(-100,-100),false,"add-to-timeline-target");
        assert(popupOpen() && ui.parameterLaneClipId==c && ui.parameterTargetLaneId==curve);
        assert(confirmModal("Add Target") && !popupOpen());
        std::string targetBinding;
        for(const auto& binding:model.getTrack(t)->bindings) if(binding.parameterPath==filterPath) targetBinding=binding.id;
        auto targetsAfter=targetsBefore; targetsAfter.push_back(targetBinding);
        assert(!targetBinding.empty() && model.getLane(t,c,curve)->bindingIds==targetsAfter);
        assert(model.getClip(t,c)->lanes.size()==lanesBefore && ui.editorState.editorLaneId==curve);
        const auto targetedJson=model.toJson();
        model.requestParameterClip({mainRef,t,filterPath,ofxOceanodeTimelineManager::ParameterClipRequest::Kind::Target}); frame(); frame();
        assert(popupOpen() && ui.parameterTargetLaneId==curve);
        confirmModal("Add Target");   // disabled: already a target
        assert(popupOpen() && model.toJson()==targetedJson);
        io.AddKeyEvent(ImGuiKey_Escape,true); frame(); io.AddKeyEvent(ImGuiKey_Escape,false); frame();
        assert(!popupOpen() && model.undoTimelineEdit() && model.toJson()["timelines"][0]["tracks"]==tracksBeforeLane);
        // Cancel makes nothing.
        const auto beforeCancel=model.toJson();
        model.requestParameterClip({mainRef,"",filterPath}); frame(); frame();
        assert(popupOpen());
        io.AddKeyEvent(ImGuiKey_Escape,true); frame(); io.AddKeyEvent(ImGuiKey_Escape,false); frame();
        assert(!popupOpen() && model.toJson()==beforeCancel);
        ui.editorState=editorBefore; ui.selectedClips=selectionBefore; frame();
    }

    // A note selection owns Delete before the arrangement can remove its clip,
    // even if the shell's last-click flag is stale and the mouse has moved away.
    const auto dt=model.createTrack("Delete test");
    const auto dc=model.createClip(dt,"Keep clip",0,4);
    const auto dl=model.createLane(dt,dc,"Notes",ofxOceanodeTimelineLaneType::PianoRoll);
    model.getLane(dt,dc,dl)->pianoNotes={{0,1,60,1,1},{1,1,64,1,1}};
    ui.editorState.editorTrackId=dt; ui.editorState.editorClipId=dc;
    ui.editorState.editorLaneId=dl; ui.editorState.clipEditorOpen=true;
    ui.selectedClips={{dt,dc}}; ui.lastClickInEditor=false;
    frame(); frame();
    ui.laneEditors.pianoRoll.pianoSelectionLaneId=dl;
    ui.laneEditors.pianoRoll.pianoSelectedNoteIndices={0};
    io.AddKeyEvent(ImGuiKey_Delete,true); frame();
    assert(model.getClip(dt,dc) && model.getLane(dt,dc,dl)->pianoNotes.size()==1);
    assert(model.getLane(dt,dc,dl)->pianoNotes.front().pitch==64);
    io.AddKeyEvent(ImGuiKey_Delete,false); frame();

    {
        // Grouped clips on one track move together.
        for(int i=0;i<25;++i) frame();
        model.groupClips({{t,c},{t,lc}});
        frame(); frame();
        auto rectOf=[&](const std::string& clipId) {
            const auto it=std::find_if(ui.clipScreenRects.begin(),ui.clipScreenRects.end(),[&](const auto& r){return r.clipId==clipId;});
            assert(it!=ui.clipScreenRects.end()); return *it;
        };
        const double introStart=model.getClip(t,c)->startBeat, lfoStart=model.getClip(t,lc)->startBeat;
        const auto rect=rectOf(c);
        const ImVec2 from((rect.x1+rect.x2)*0.5f,(rect.y1+rect.y2)*0.5f);
        const float beatPixels=(rect.x2-rect.x1)/static_cast<float>(model.getClip(t,c)->durationBeats);
        frame(1250,from,false); frame(1250,from,true);
        for(int i=1;i<=6;++i) frame(1250,ImVec2(from.x+beatPixels*i/6.0f,from.y),true);
        frame(1250,ImVec2(from.x+beatPixels,from.y),false); frame();
        assert(std::abs(model.getClip(t,c)->startBeat-(introStart+1.0))<1e-6);
        assert(std::abs(model.getClip(t,lc)->startBeat-(lfoStart+1.0))<1e-6);
        model.ungroupClip(t,c);
    }
    {
        // Four clips one after the other, all selected: right-click one and
        // "Merge 4 clips" turns them into a single clip.
        for(int i=0;i<25;++i) frame();
        const auto mt=model.createTrack("Merge test");
        assert(model.moveTrack(mt,"",0)); // on screen
        const auto mb=model.addBinding(mt,addedParameter);
        std::vector<std::string> quarters;
        for(int i=0;i<4;++i) {
            const auto id=model.createClip(mt,"Q"+ofToString(i),i*2.0,2);
            const auto laneId=model.createLane(mt,id,"Pitch",ofxOceanodeTimelineLaneType::Number);
            model.addBindingToLane(mt,id,laneId,mb);
            quarters.push_back(id);
        }
        ui.selectedClips.clear();
        for(const auto& id:quarters) ui.selectedClips.insert({mt,id});
        frame(); frame();
        const auto it=std::find_if(ui.clipScreenRects.begin(),ui.clipScreenRects.end(),[&](const auto& r){return r.clipId==quarters[1];});
        assert(it!=ui.clipScreenRects.end());
        const ImVec2 at((it->x1+it->x2)*0.5f,(it->y1+it->y2)*0.5f);
        io.AddMousePosEvent(at.x,at.y); frame(1250,at,false);
        io.AddMouseButtonEvent(1,true); frame(1250,at,false);
        io.AddMouseButtonEvent(1,false); frame(1250,at,false);
        assert(popupOpen() && ui.selectedClips.size()==4);
        auto* popup=ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
        const ImGuiID item=ImHashStr("Merge 4 clips",0,popup->ID);
        ImVec2 found(-1,-1);
        for(float y=popup->Pos.y;y<popup->Pos.y+popup->Size.y && found.x<0;y+=2) {
            const ImVec2 p(popup->Pos.x+30,y);
            frame(1250,p,false);
            if(ImGui::GetCurrentContext()->HoveredId==item) found=p;
        }
        assert(found.x>=0);
        frame(1250,found,true); frame(1250,found,false); frame(); frame();
        const auto* merged=model.getTrack(mt);
        if(merged->clips.size()!=1) { std::cerr<<"merge left "<<merged->clips.size()<<" clips\n"; std::abort(); }
        assert(merged->clips.front().id==quarters[0] && merged->clips.front().lanes.size()==1);
        assert(std::abs(merged->clips.front().durationBeats-8)<1e-9);
        // Grouped instead of selected (only the right-clicked clip is
        // selected): the menu merges the whole group.
        std::vector<std::string> grouped;
        for(int i=0;i<4;++i) grouped.push_back(model.createClip(mt,"G"+ofToString(i),8+i*1.0,1));
        std::vector<std::pair<std::string,std::string>> members;
        for(const auto& id:grouped) members.push_back({mt,id});
        assert(!model.groupClips(members).empty());
        ui.selectedClips.clear(); frame(); frame();
        const auto gt=std::find_if(ui.clipScreenRects.begin(),ui.clipScreenRects.end(),[&](const auto& r){return r.clipId==grouped[1];});
        assert(gt!=ui.clipScreenRects.end());
        const ImVec2 gat((gt->x1+gt->x2)*0.5f,(gt->y1+gt->y2)*0.5f);
        for(int i=0;i<25;++i) frame(1250,gat,false);
        io.AddMouseButtonEvent(1,true); frame(1250,gat,false);
        io.AddMouseButtonEvent(1,false); frame(1250,gat,false);
        assert(popupOpen() && ui.selectedClips.size()==1);
        popup=ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
        const ImGuiID groupItem=ImHashStr("Merge 4 clips",0,popup->ID);
        found=ImVec2(-1,-1);
        for(float y=popup->Pos.y;y<popup->Pos.y+popup->Size.y && found.x<0;y+=2) {
            const ImVec2 p(popup->Pos.x+30,y);
            frame(1250,p,false);
            if(ImGui::GetCurrentContext()->HoveredId==groupItem) found=p;
        }
        assert(found.x>=0);
        frame(1250,found,true); frame(1250,found,false); frame(); frame();
        assert(model.getTrack(mt)->clips.size()==2 && model.getClip(mt,grouped[0]) && !model.getClip(mt,grouped[1]));
        assert(std::abs(model.getClip(mt,grouped[0])->durationBeats-4)<1e-9);
        assert(model.getGroupForClip(mt,grouped[0])==nullptr);
        model.removeTrack(mt); frame();
    }
    // Track folders: drag a header into a folder, fold it, drag it back out.
    for(int i=0;i<25;++i) frame(); // no double-click with the clicks above
    const auto folder=model.createFolder("Group");
    frame(); frame();
    auto headerRow=[&](const std::string& id) {
        const auto row=std::find_if(ui.trackHeaderRows.begin(),ui.trackHeaderRows.end(),[&](const auto& r){return r.trackId==id;});
        return row==ui.trackHeaderRows.end() ? nullptr : &*row;
    };
    assert(headerRow(folder) && headerRow(folder)->isFolder);
    auto dragHeader=[&](const std::string& id,ImVec2 to) {
        const auto* from=headerRow(id); assert(from);
        // Grabbed under the pad's first row (its buttons), above the resize edge.
        const ImVec2 start(ui.fileDropBounds.x-150,from->maxY-10.0f);
        frame(1250,start,false); frame(1250,start,true);
        for(int i=1;i<=6;++i) frame(1250,ImVec2(start.x,start.y+(to.y-start.y)*i/6.0f),true);
        frame(1250,to,false); frame(); frame();
    };
    const auto* folderRow=headerRow(folder);
    dragHeader(dt,ImVec2(ui.fileDropBounds.x-150,(folderRow->minY+folderRow->maxY)*0.5f));
    assert(model.getTrack(dt)->parentId==folder);
    assert(headerRow(dt) && headerRow(dt)->depth==1);
    frame(1250,ImVec2(-100,-100),false,"track-folder");
    // Fold: the track inside is no longer drawn; a click on the summary unfolds.
    for(int i=0;i<25;++i) frame();
    folderRow=headerRow(folder);
    const ImVec2 chevron(8,(folderRow->minY+folderRow->maxY)*0.5f);
    frame(1250,chevron,false); frame(1250,chevron,true); frame(1250,chevron,false); frame();
    assert(model.getTrack(folder)->collapsed && headerRow(dt)==nullptr);
    for(int i=0;i<25;++i) frame();
    folderRow=headerRow(folder);
    const ImVec2 summary(ui.fileDropBounds.getRight()-40,(folderRow->minY+folderRow->maxY)*0.5f);
    frame(1250,summary,false); frame(1250,summary,true); frame(1250,summary,false); frame();
    assert(!model.getTrack(folder)->collapsed && headerRow(dt)!=nullptr);
    // Drag it above the first row: back at the top level, first.
    for(int i=0;i<25;++i) frame();
    dragHeader(dt,ImVec2(ui.fileDropBounds.x-150,ui.trackHeaderRows.front().minY+2.0f));
    assert(model.getTrack(dt)->parentId.empty() && model.editSequence().tracks.front().id==dt);
    // Never into itself: a folder dropped on its own row stays where it was.
    folderRow=headerRow(folder);
    dragHeader(folder,ImVec2(ui.fileDropBounds.x-150,(folderRow->minY+folderRow->maxY)*0.5f+20.0f));
    assert(model.getTrack(folder)->parentId.empty());

    {
        // Track heights: a track's bottom edge resizes that track alone
        // (saved with it); the others keep the view's default height.
        // The edge wins over the clip under it, which does not move.
        const bool wasTargets=ui.targetsView; ui.targetsView=false;
        for(int i=0;i<25;++i) frame();
        auto height=[&](const std::string& id){ const auto* r=headerRow(id); assert(r); return r->maxY-r->minY; };
        const float waveBefore=height(wt);
        assert(std::abs(height(t)-80.0f)<0.5f && std::abs(height(dt)-80.0f)<0.5f);
        const auto rect=std::find_if(ui.clipScreenRects.begin(),ui.clipScreenRects.end(),[&](const auto& r){return r.trackId==t && r.clipId==c;});
        assert(rect!=ui.clipScreenRects.end());
        const double startBefore=model.getClip(t,c)->startBeat;
        const ImVec2 edge((rect->x1+rect->x2)*0.5f,headerRow(t)->maxY-2.0f);
        frame(1250,edge,false); frame(1250,edge,true);
        for(int i=1;i<=6;++i) frame(1250,ImVec2(edge.x+i*10.0f,edge.y+40.0f*i/6.0f),true);
        frame(1250,ImVec2(edge.x+60.0f,edge.y+40.0f),false); frame(); frame();
        // Only the grabbed track grows, by the drag: its edge stays under the mouse.
        assert(std::abs(headerRow(t)->maxY-2.0f-(edge.y+40.0f))<1.0f);
        assert(std::abs(model.getViewState().trackHeight-80.0f)<0.01f);
        assert(std::abs(model.getTrack(t)->trackHeight-120.0f)<1.0f && std::abs(height(t)-120.0f)<1.0f);
        assert(std::abs(height(dt)-80.0f)<0.5f);                                     // the others keep theirs
        assert(std::abs(height(wt)-waveBefore)<0.5f);                               // the Wave track keeps its own
        assert(model.getClip(t,c)->startBeat==startBefore);                          // the clip stayed put
        frame(1250,ImVec2(-100,-100),false,"track-height");
        // The Wave track's edge resizes it alone (the others made small so it is in view).
        const float ownHeight=model.getTrack(t)->trackHeight;
        model.getTrack(t)->trackHeight=0.0f; model.getViewState().trackHeight=kMinTrackHeight;
        for(int i=0;i<25;++i) frame();
        const ImVec2 waveEdge(ui.fileDropBounds.getRight()-40.0f,headerRow(wt)->maxY-2.0f);
        frame(1250,waveEdge,false); frame(1250,waveEdge,true);
        for(int i=1;i<=6;++i) frame(1250,ImVec2(waveEdge.x,waveEdge.y+30.0f*i/6.0f),true);
        frame(1250,ImVec2(waveEdge.x,waveEdge.y+30.0f),false); frame(); frame();
        assert(std::abs(height(wt)-(waveBefore+30.0f))<1.0f && std::abs(height(t)-kMinTrackHeight)<1.0f);
        // All saved and read back.
        model.getTrack(t)->trackHeight=ownHeight;
        const auto saved=model.toJson();
        model.getViewState().trackHeight=80.0f; model.getTrack(t)->trackHeight=0.0f; model.fromJson(saved);
        assert(std::abs(model.getViewState().trackHeight-kMinTrackHeight)<1.0f);
        assert(std::abs(model.getTrack(t)->trackHeight-ownHeight)<0.01f);
        model.getTrack(t)->trackHeight=0.0f;
        assert(std::abs(model.getTrack(wt)->waveTrackHeight-(waveBefore+30.0f))<1.0f);
        model.getViewState().trackHeight=80.0f; model.getTrack(wt)->waveTrackHeight=waveBefore;
        ui.targetsView=wasTargets;
        for(int i=0;i<25;++i) frame();
    }

    {
        // A macro's own timeline: opened from its node menu, edited in its own
        // scope with its own history, saved with the macro.
        auto& macroNode=owner->createNode(std::make_unique<ofxOceanodeNodeMacro>(),1);
        auto inside=static_cast<ofxOceanodeNodeMacro&>(macroNode.getNodeModel()).getContainer();
        auto& innerProbe=inside->createNode(std::make_unique<ClarityProbe>(),1);
        auto& innerCutoff=static_cast<ofxOceanodeAbstractParameter&>(innerProbe.getParameters().get("Cutoff"));
        auto* pattern=macroTimelineOf(*inside);
        assert(pattern && pattern->tracks.empty() && pattern->base==inside.get());
        const auto mainBefore=model.toJson()["timelines"][0]["tracks"];
        const auto pt=model.createTrack(*pattern,"Pattern");
        const auto pb=model.addBinding(*pattern,pt,innerCutoff);
        assert(!pb.empty() && pattern->tracks[0].bindings[0].parameterPath=="Synth_1/Cutoff"); // relative to the macro
        {
            // A parameter of the canvas above the macro: an outside target, kept
            // with "../" in front and found again from the macro's timeline.
            auto& outerCutoff=static_cast<ofxOceanodeAbstractParameter&>(node.getParameters().get("Cutoff"));
            const auto ob=model.addBinding(*pattern,pt,outerCutoff);
            assert(!ob.empty() && pattern->tracks[0].bindings.size()==2);
            const std::string outsidePath=pattern->tracks[0].bindings[1].parameterPath;
            assert(ofxOceanodeTimelineOutside::isOutside(outsidePath) && ofxOceanodeTimelineOutside::levels(outsidePath)==1);
            assert(model.resolverFor(*pattern).find(outsidePath)==&outerCutoff);
            assert(model.addBinding(*pattern,pt,outerCutoff).empty()); // once per track
            assert(model.removeBinding(*pattern,pt,ob) && pattern->tracks[0].bindings.size()==1);
        }
        const auto pc=model.createClip(*pattern,pt,"Phrase",0,4);
        const auto pl=model.createLane(*pattern,pt,pc,"Cutoff",ofxOceanodeTimelineLaneType::Curve);
        model.addBindingToLane(*pattern,pt,pc,pl,pb);
        assert(model.toJson()["timelines"][0]["tracks"]==mainBefore); // the main timeline is untouched
        {
            // "Add to Timeline" into the macro's own timeline: its sequence
            // gets the track (shown in the editor), the main one stays as it was.
            model.requestParameterClip({model.refForCanvas(*inside,pattern->timelineId),"","Synth_1/Cutoff"}); frame(); frame();
            assert(popupOpen() && confirmModal("Create Track and Clip"));
            assert(pattern->tracks.size()==2 && pattern->tracks[1].bindings.size()==1);
            assert(pattern->tracks[1].bindings[0].parameterPath=="Synth_1/Cutoff" && pattern->tracks[1].clips.size()==1);
            assert(model.toJson()["timelines"][0]["tracks"]==mainBefore && &ui.scope(model)==pattern);
            model.removeTrack(*pattern,pattern->tracks[1].id);
            ui.leaveScopesTo(0); for(int i=0;i<25;++i) frame();
        }

        // "Edit Timeline": the editor shows the macro's sequence.
        for(int i=0;i<25;++i) frame();
        model.requestMacroScope(*inside);
        frame(); frame();
        assert(ui.inMacroScope() && &ui.scope(model)==pattern && ui.scopes.back().label.size());
        const auto rect=std::find_if(ui.clipScreenRects.begin(),ui.clipScreenRects.end(),[&](const auto& r){return r.clipId==pc;});
        assert(rect!=ui.clipScreenRects.end() && rect->trackId==pt);
        assert(ui.clipScreenRects.size()==1); // only the macro's clip (its ids may repeat the main timeline's)
        frame(1250,ImVec2(-100,-100),false,"macro-scope");
        // A real drag moves the macro's clip; undo puts it back, in this scope only.
        const ImVec2 from((rect->x1+rect->x2)*0.5f,(rect->y1+rect->y2)*0.5f);
        const float beatPixels=(rect->x2-rect->x1)/4.0f;
        frame(1250,from,false); frame(1250,from,true);
        for(int i=1;i<=6;++i) frame(1250,ImVec2(from.x+beatPixels*2*i/6.0f,from.y),true);
        frame(1250,ImVec2(from.x+beatPixels*2,from.y),false); frame();
        assert(std::abs(model.getClip(*pattern,pt,pc)->startBeat-2.0)<1e-6);
        assert(model.toJson()["timelines"][0]["tracks"]==mainBefore);
        assert(ui.inMacroScope());
        ui.restoreHistory(model,false);
        assert(std::abs(model.getClip(*pattern,pt,pc)->startBeat)<1e-6);
        ui.restoreHistory(model,true);
        assert(std::abs(model.getClip(*pattern,pt,pc)->startBeat-2.0)<1e-6);
        assert(model.toJson()["timelines"][0]["tracks"]==mainBefore);

        // Saved with the macro, read back from its folder.
        const auto folder=std::filesystem::temp_directory_path()/"oceanode-macro-sequence";
        std::filesystem::create_directories(folder);
        assert(model.saveMacroSequence(*inside,folder.string()));
        assert(std::filesystem::exists(folder/"sequence.json"));
        // The core's own save and load of the macro's folder reach it too.
        std::filesystem::remove(folder/"sequence.json");
        assert(inside->savePreset(folder.string()) && std::filesystem::exists(folder/"sequence.json"));
        const float zoomBeforeLoad=model.getViewState().pixelsPerSecond, scrollBeforeLoad=model.getViewState().scrollX;
        model.loadMacroSequence(*inside,folder.string());
        auto* reloaded=macroTimelineOf(*inside);
        assert(reloaded && reloaded->tracks.size()==1 && reloaded->tracks[0].clips.size()==1);
        assert(std::abs(reloaded->tracks[0].clips[0].startBeat-2.0)<1e-6);
        assert(inside->loadPreset(folder.string()));
        reloaded=macroTimelineOf(*inside);
        assert(reloaded && reloaded->tracks.size()==1 && std::abs(reloaded->tracks[0].clips[0].startBeat-2.0)<1e-6);
        frame(); frame(); // the old scope's sequence was replaced: the macro's reloaded timeline is shown
        assert(ui.inMacroScope() && &ui.scope(model)==reloaded);
        // A timeline read from a file opens fitted, once: the view was fitted
        // to this load. (What follows keeps the zoom the test had.)
        assert(reloaded->loadStamp>0 && ui.fittedLoadStamp==reloaded->loadStamp && !ui.requestZoomToFit);
        model.getViewState().pixelsPerSecond=zoomBeforeLoad; model.getViewState().scrollX=scrollBeforeLoad;
        frame(); assert(model.getViewState().pixelsPerSecond==zoomBeforeLoad);
        // A timeline with no tracks is still a timeline: the file stays; a removed one leaves no file behind.
        model.removeTrack(*reloaded,reloaded->tracks[0].id);
        assert(model.saveMacroSequence(*inside,folder.string()) && std::filesystem::exists(folder/"sequence.json"));
        assert(model.removeTimeline({inside->getCanvasID(),reloaded->timelineId}));
        assert(model.saveMacroSequence(*inside,folder.string()) && !std::filesystem::exists(folder/"sequence.json"));
        std::filesystem::remove_all(folder);

        // Back to Main from the breadcrumb, and closed when the macro goes away.
        model.requestMacroScope(*inside); frame(); assert(ui.inMacroScope());
        ui.leaveScopesTo(0); frame(); assert(!ui.inMacroScope());
        {
            // A macro track on the main timeline: its clips play the macro's timeline.
            const auto mt=model.createTimelineTrack(model.editSequence(),ofxOceanodeTimelineManager::TimelineRef{inside->getCanvasID(),macroTimelineOf(*inside)->timelineId});
            assert(!mt.empty() && model.getTrack(mt)->macroCanvas==inside->getCanvasID());
            const auto mc=model.createMacroClip(mt,0.0);
            assert(!mc.empty() && model.getClip(mt,mc)->contentDurationBeats>=model.getBeatsPerBar());
            assert(model.createLane(mt,mc,"x",ofxOceanodeTimelineLaneType::Curve).empty()); // no lanes in a macro clip
            {
                // Content in the macro's timeline, previewed inside the macro clip.
                auto* pattern=macroTimelineOf(*inside);
                const auto ct=model.createTrack(*pattern,"Sweep");
                const auto cb=model.addBinding(*pattern,ct,innerCutoff);
                const auto cc=model.createClip(*pattern,ct,"Sweep",0,4);
                const auto cl=model.createLane(*pattern,ct,cc,"Cutoff",ofxOceanodeTimelineLaneType::Curve);
                model.addBindingToLane(*pattern,ct,cc,cl,cb);
                model.getLane(*pattern,ct,cc,cl)->curvePoints={{0,0.1f},{2,0.9f},{4,0.2f}};
                model.getLane(*pattern,ct,cc,cl)->curveTensions={{},{}};
                const auto gt2=model.createTrack(*pattern,"Gates");
                const auto gb2=model.addBinding(*pattern,gt2,static_cast<ofxOceanodeAbstractParameter&>(innerProbe.getParameters().get("Gate")));
                const auto gc2=model.createClip(*pattern,gt2,"Gates",0,4);
                const auto gl2=model.createLane(*pattern,gt2,gc2,"Gate",ofxOceanodeTimelineLaneType::MultiGate);
                model.addBindingToLane(*pattern,gt2,gc2,gl2,gb2);
                model.getLane(*pattern,gt2,gc2,gl2)->multiRowCount=1;
                model.getLane(*pattern,gt2,gc2,gl2)->multiGateRows={{{0.0,0.5,1},{1.0,0.5,1},{2.5,1.0,1}}};
                model.setClipTiming(mt,mc,0,8); // two passes
                model.getViewState().trackHeight=120.0f;
                for(int i=0;i<25;++i) frame();
                frame(1250,ImVec2(-100,-100),false,"macro-clip-preview");
                model.reverseClip(mt,mc); frame(); frame(1250,ImVec2(-100,-100),false,"macro-clip-preview-reversed");
                model.reverseClip(mt,mc);
                model.getViewState().trackHeight=80.0f;
            }
            for(int i=0;i<25;++i) frame();
            const auto mrect=std::find_if(ui.clipScreenRects.begin(),ui.clipScreenRects.end(),[&](const auto& r){return r.clipId==mc && r.trackId==mt;});
            assert(mrect!=ui.clipScreenRects.end());
            const ImVec2 at((mrect->x1+mrect->x2)*0.5f,(mrect->y1+mrect->y2)*0.5f);
            frame(1250,at,false); frame(1250,at,true); frame(1250,at,false); frame(1250,at,true); frame(1250,at,false);
            frame(); frame();
            assert(ui.inMacroScope() && &ui.scope(model)==macroTimelineOf(*inside)); // double-click opens it
            {
                // The main playhead shows where the macro clip has the macro's timeline.
                double macroBeat=-1;
                owner->getTransport()->seekToBeat(1.5);
                assert(model.macroPlayheadBeat(*inside,macroBeat) && std::abs(macroBeat-1.5)<1e-6);
                frame(); frame(1250,ImVec2(-100,-100),false,"macro-scope-playhead");
                owner->getTransport()->seekToBeat(0.0);
            }
            ui.leaveScopesTo(0); frame();
            {
                // Unfolded: the macro's tracks as rows under the macro track, their
                // clips where the macro clip plays them (here at half speed), edited there.
                auto* pattern=macroTimelineOf(*inside); // read back from the macro's folder above
                const auto pt=model.createTrack(*pattern,"Phrase");
                const auto pb=model.addBinding(*pattern,pt,innerCutoff);
                const auto pc=model.createClip(*pattern,pt,"Phrase",2,4);
                model.addBindingToLane(*pattern,pt,pc,model.createLane(*pattern,pt,pc,"Cutoff",ofxOceanodeTimelineLaneType::Curve),pb);
                const size_t phraseRow=pattern->tracks.size()-1;
                auto* macroClip=model.getClip(mt,mc);
                macroClip->startBeat=0; macroClip->contentOffsetBeats=0; macroClip->repeatContent=false;
                macroClip->contentDurationBeats=8; macroClip->durationBeats=16; macroClip->contentStretch=2;
                auto* phrase=model.getClip(*pattern,pt,pc);
                assert(std::abs(phrase->startBeat-2.0)<1e-6 && pattern->tracks[phraseRow].id==pt && phraseRow==2);
                model.getTrack(mt)->macroUnfolded=true;
                const auto mainTracks=model.toJson()["timelines"][0]["tracks"];
                for(int i=0;i<4;++i) frame();
                frame(1250,ImVec2(-100,-100),false,"macro-unfolded");
                assert(std::find(ui.unfoldedSequences.begin(),ui.unfoldedSequences.end(),pattern)!=ui.unfoldedSequences.end());
                const auto header=std::find_if(ui.trackHeaderRows.begin(),ui.trackHeaderRows.end(),[&](const auto& r){return r.trackId==mt;});
                assert(header!=ui.trackHeaderRows.end());
                const float trackHeight=model.getViewState().trackHeight, innerHeight=std::max(38.0f,trackHeight*0.75f);
                assert(header->maxY-header->minY>=trackHeight+3*innerHeight-1); // its rows count as the macro track's
                const float bpm=owner->getTransportState().bpm;
                auto xAt=[&](double beat){return ui.fileDropOriginX+ui.beatToPixels(model,beat,bpm);};
                // The phrase (macro beats 2..6) plays at timeline beats 4..12: drag it by
                // two timeline beats, which is one beat of the macro's timeline.
                const ImVec2 grab(xAt(7.0),header->minY+trackHeight+innerHeight*(phraseRow+0.5f));
                frame(1250,grab,false); frame(1250,grab,true);
                for(int i=1;i<=6;++i) frame(1250,ImVec2(grab.x+(xAt(9.0)-xAt(7.0))*i/6.0f,grab.y),true);
                frame(1250,ImVec2(xAt(9.0),grab.y),false); frame();
                assert(std::abs(model.getClip(*pattern,pt,pc)->startBeat-3.0)<1e-6);
                assert(model.toJson()["timelines"][0]["tracks"]==mainTracks); // only the macro's timeline changed
                // Undo steps the timeline edited last, from the main timeline.
                assert(!ui.inMacroScope());
                ui.restoreHistory(model,false);
                assert(std::abs(model.getClip(*pattern,pt,pc)->startBeat-2.0)<1e-6);
                ui.restoreHistory(model,true);
                assert(std::abs(model.getClip(*pattern,pt,pc)->startBeat-3.0)<1e-6);
                // Double-click opens its content editor in place, through the placement.
                const ImVec2 open(xAt(8.0),grab.y);
                frame(1250,open,false); frame(1250,open,true); frame(1250,open,false); frame(1250,open,true); frame(1250,open,false);
                frame(); frame();
                assert(ui.innerEditorOpen() && &ui.editorSequence(model)==pattern && ui.editorState.editorClipId==pc);
                assert(!ui.inMacroScope() && ui.editorScreenValid && ui.editorScreenTop>=header->minY+trackHeight+innerHeight*(phraseRow+1)-1);
                frame(1250,ImVec2(-100,-100),false,"macro-unfolded-editor");
                {
                    const auto beat6=xAt(6.0)-ui.fileDropOriginX;
                    const ofxOceanodeTimelineController::RowScopeGuard placed(ui,&ui.editorRowScope);
                    assert(std::abs(ui.beatToPixels(model,3.0,bpm)-beat6)<0.5f); // macro beat 3 plays at beat 6
                    assert(std::abs(ui.pixelsToBeat(model,ui.beatToPixels(model,3.5,bpm),bpm,64)-3.5)<1e-4);
                }
                assert(std::abs(ui.beatToPixels(model,6.0,bpm)-(xAt(6.0)-ui.fileDropOriginX))<0.5f); // and back to the main map
                ui.editorState.clipEditorOpen=false; frame();
                // Folding hides them again; the state is saved with the track.
                model.getTrack(mt)->macroUnfolded=false; frame(); frame();
                assert(ui.unfoldedSequences.empty());
                model.getTrack(mt)->macroUnfolded=true;
                macroClip=model.getClip(mt,mc);
                macroClip->contentStretch=1; macroClip->durationBeats=8;
            }
            // Saved and read back; a renumbered macro carries its tracks along.
            const auto saved=model.toJson();
            model.fromJson(saved);
            assert(model.getTrack(mt)->macroCanvas==inside->getCanvasID() && model.getClip(mt,mc));
            assert(model.getTrack(mt)->macroUnfolded);
            model.retargetParameterPaths({{inside->getCanvasID()+"::Synth_1/Cutoff","Macro 9::Synth_1/Cutoff"}});
            assert(model.getTrack(mt)->macroCanvas=="Macro 9");
            model.removeTrack(mt);
        }
        model.requestMacroScope(*inside); frame(); assert(ui.inMacroScope());
        inside.reset();
        macroNode.deleteSelf();
        frame(); frame();
        assert(!ui.inMacroScope());
    }

    assert(model.requestParameterLane(t,addedParameter)); model.clear();
    assert(model.consumePendingParameterLanes().empty());
    ImGui::DestroyContext();
    std::cout<<"Controller clarity passed: both views, mixed clip, focus, folded track, narrow layout, LFO, audio, read-only inspector, track selection and outlines, track folders and header drag-and-drop, track heights (all at once, Wave alone), macro timeline scope (undo, save, breadcrumb), macro tracks, unfolded macro tracks (in-place drag, undo, editor), portable clip import/cancel/undo, mouse timing tools, Cmd+drag reverse, cross-track groups, clip menus and deferred lane routing.\n";
}
'''

if __name__ == '__main__':
    sources = [str(p) for p in (native.ADDON / 'src').rglob('*.cpp')]
    sources += ['src/Managers/ofxOceanodeScheduling.cpp', 'src/Controls/ofxOceanodeBaseController.cpp']
    includes = [native.ADDON / 'src', *sorted({p.parent for p in (native.ADDON / 'src').rglob('*.h')})]
    native.fixture.main(extra_sources=sources, extra_includes=includes)
