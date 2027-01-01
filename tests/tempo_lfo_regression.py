#!/usr/bin/env python3
"""Tempo LFOs: a live tempo over the BPM lane that everything integrates alike.

- Seed 0 draws another tempo in each pass and play, seed 5 always the same;
  the loop's end meets the next pass's start; chance, toward, the clamp.
- The transport moves along the integral whatever its steps, through wraps.
- Events handed ahead land where a fine integral of the tempo says (1 ms),
  across tempo steps and a loop wrap, in real time.
- No LFO: nothing installed, nothing saved, the position moves as it did.
- An external clock sets it aside; a free timeline has its own.
"""
from pathlib import Path
import sys
base=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(base/'tests'))
import timeline_regression as fixture
cases=fixture.CASES.split('int main()')[0].replace('#pragma once','')+r'''
#include "Timeline/ofxOceanodeTimelineTempoLfo.h"
#include <thread>
namespace tools = ofxOceanodeTimelineTempoLfoTools;
using Lfo = ofxOceanodeTimelineTempoLfo;
using Live = ofxOceanodeTimelineTempoLive;
static int failures = 0;
static void check(bool ok, const std::string& what) { if(!ok) { std::cerr << "FAIL: " << what << "\n"; ++failures; } }
struct Sent { uint64_t due; std::string value; bool correction; };

static void lane(ofxOceanodeTimelineManager& model, std::vector<ofxOceanodeTimelineCurvePoint> points) {
    model.getBpmAutomationPoints() = points;
    model.getBpmCurveTensions().assign(points.size() - 1, {});
    model.setBpmAutomationEnabled(true);
}
static Lfo lfo(int shape, double every, float low, float high, int seed = 0) {
    Lfo l; l.shape = shape; l.every = every; l.low = low; l.high = high; l.seed = seed; return l;
}
static const tools::TempoLfoCurve* curveOf(ofxOceanodeContainer& owner, std::shared_ptr<const ofxOceanodeTempoCurve>& keep) {
    keep = owner.transport->getTempoCurve();
    return dynamic_cast<const tools::TempoLfoCurve*>(keep.get());
}
// Seconds between two running beats, by a finer rule than the curve's own.
static double fine(const ofxOceanodeTempoCurve& c, double from, double to, uint64_t gen) {
    const int n = std::max(1, static_cast<int>(std::ceil((to - from) * 4096)));
    const double h = (to - from) / n;
    double s = 0.0;
    for(int i = 0; i < n; ++i) s += h * 60.0 / c.bpmAt(from + (i + 0.5) * h, gen);
    return s;
}

int main() {
    ofSeedRandom();
    {   // ---- The draws
        Live live; live.minimum = 30; live.maximum = 200;
        live.lfos = {lfo(tools::RandomSmooth, 4, -20, 20)};
        const tools::Loop loop{0, 16};
        auto at = [&](double beat, uint64_t pass, uint64_t gen) { return tools::apply(live, 110, beat, loop, pass, gen, 77); };
        auto distance = [&](uint64_t p, uint64_t g, uint64_t p2, uint64_t g2) { double d = 0; for(double b = 1; b < 15; b += 0.5) d += std::abs(at(b, p, g) - at(b, p2, g2)); return d / 28; };
        check(distance(0, 0, 1, 0) > 2 && distance(0, 0, 0, 1) > 2, "Seed 0: another tempo in another pass, and in another play");
        check(distance(1, 3, 1, 3) == 0, "The same pass and play: the same tempo");
        for(int shape : {tools::RandomSmooth, tools::RandomSteps}) {
            live.lfos[0].shape = shape; live.lfos[0].seed = 5;
            check(distance(0, 0, 1, 0) == 0 && distance(0, 0, 4, 9) == 0, "Seed 5: the same in every pass and play");
        }
        live.lfos[0].shape = tools::RandomSmooth;
        for(int seed : {0, 5}) {
            live.lfos[0].seed = seed;
            double jump = 0;
            for(uint64_t p = 0; p < 20; ++p) jump = std::max(jump, std::abs(at(16 - 1e-4, p, 0) - at(0, p + 1, 0)));
            check(jump < 0.05, "The loop's end meets the next pass's start (" + std::to_string(jump) + " BPM)");
        }
        live.lfos = {lfo(tools::Ramp, 4, 40, 60)}; live.lfos[0].toward = true; live.lfos[0].chance = 0.25f;
        int acting = 0;
        for(int k = 0; k < 2000; ++k) acting += tools::apply(live, 110, k * 4 + 3.99, {}, 0, 0, 5) < 100 ? 1 : 0;
        check(acting > 420 && acting < 580, "Chance 0.25: a quarter of the cycles (" + std::to_string(acting) + " of 2000)");
        live.lfos = {lfo(tools::Sine, 4, 0, 500)}; live.maximum = 150;
        check(tools::apply(live, 110, 2, {}, 0, 0, 5) == 150.0, "Held at the maximum");
    }
    {   // ---- The fold of running beats is the loop view's
        tools::TempoLfoCurve c;
        c.loopEnabled = true; c.loop = {3, 10};
        ofxOceanodeTransport::LoopView view; view.enabled = true; view.startBeat = 3; view.endBeat = 10;
        for(int anchored = 0; anchored < 3; ++anchored) {
            if(anchored > 0) {
                c.anchored = view.anchored = true;
                c.runningAnchor = view.clockBeat = 23.5; c.beatAnchor = view.localBeat = anchored == 1 ? 6.0 : 12.0; c.passAnchor = view.pass = 2;
            }
            for(double b = anchored ? 23.5 : 0; b < 80; b += 0.37) {
                ofxOceanodeTransportState s; s.beatPosition = b;
                const auto looped = ofxOceanodeTransport::loopedThrough(view, s);
                const auto p = c.place(b);
                if(std::abs(p.beat - looped.beatPosition) > 1e-9 || p.pass != looped.loopCount) { check(false, "Folded as the loop view, at " + std::to_string(b)); break; }
            }
        }
    }
    {   // ---- No LFO: as before
        ofxOceanodeContainer owner;
        owner.transport->setDriverMode(TransportDriverMode::FrameStep);
        TestTimeline model(&owner);
        lane(model, {{0, 90}, {4, 150}, {8, 60}});
        model.update(); owner.transport->seekToBeat(0); owner.transport->play(); model.update();
        double expected = 0;
        bool same = true;
        for(int i = 0; i < 400; ++i) {
            const float bpm = owner.transport->getState().bpm;
            owner.transport->advanceFrameStep(1.0 / 60.0);
            expected += (1.0 / 60.0) * (static_cast<double>(bpm) / 60.0);
            const double beat = owner.transport->getState().beatPosition;
            if(same && std::abs(beat - expected) > 1e-12) std::cerr << "frame " << i << ": beat " << beat << " expected " << expected << "\n";
            same &= std::abs(beat - expected) <= 1e-12;
            model.update();
            const float now = owner.transport->getState().bpm, written = model.evaluateBpm(expected, 120);
            if(same && std::abs(now - written) > 0.0011f) std::cerr << "frame " << i << ": " << now << " BPM, written " << written << "\n";
            same &= std::abs(now - written) <= 0.0011f;
        }
        check(same && owner.transport->getTempoCurve() == nullptr, "No LFO: the position moves at the lane's tempo each frame, no curve");
        check(model.toJson().dump().find("\"live\"") == std::string::npos, "No LFO: nothing saved");
        Live off; off.lfos = {lfo(tools::Sine, 4, -10, 10)}; off.lfos[0].on = false;
        model.setTempoLfos(off); model.update();
        check(owner.transport->getTempoCurve() == nullptr, "An LFO that is off: no curve");
    }
    {   // ---- The written lane alone repeats with a loop (one not starting at 0), three passes
        const auto run = [&](bool loop, bool suspended, std::vector<std::pair<double, float>>& out, bool& curved) {
            ofxOceanodeContainer owner;
            owner.transport->setDriverMode(TransportDriverMode::FrameStep);
            TestTimeline model(&owner);
            model.setLoop(loop, 3, 11);
            lane(model, {{0, 60}, {3, 90}, {7, 180}, {11, 120}});
            ofxOceanodeTimelineManager::setLoopsSuspended(suspended);
            model.update(); owner.transport->stop(); owner.transport->play(); model.update();
            for(int i = 0; i < 1000; ++i) { owner.transport->advanceFrameStep(1.0 / 60.0); model.update(); const auto s = owner.transport->getState(); out.push_back({s.beatPosition, s.bpm}); }
            curved = owner.transport->getTempoCurve() != nullptr;
            float shown = 0;
            check(!model.liveBpmAt(model.getEditTarget(), 4, shown), "No LFO: no second line in the lane");
            ofxOceanodeTimelineManager::setLoopsSuspended(false);
            if(loop && !suspended) {
                float worst = 0;
                for(const auto& [beat, bpm] : out) worst = std::max(worst, std::abs(bpm - model.evaluateBpm(beat < 11 ? beat : 3 + std::fmod(beat - 3, 8.0), 120)));
                check(worst < 0.5f, "Every pass plays the lane's tempo at the looped beat (" + std::to_string(worst) + " BPM off at most)");
                check(out.back().first > 3 + 3 * 8, "Over three passes (beat " + std::to_string(out.back().first) + ")");
                // Seconds to a beat of pass 3: the lead-in, then two and a half loops of the written map.
                const double pass = model.beatToSeconds(11, 120) - model.beatToSeconds(3, 120);
                const auto state = owner.transport->getState();
                const double expected = model.beatToSeconds(3, 120) + 2 * pass + model.beatToSeconds(7, 120) - model.beatToSeconds(3, 120);
                check(std::abs(state.tempoCurve->secondsBetween(0, 3 + 2 * 8 + 4, state.generation) - expected) < 0.001, "Transport and written map agree in pass three");
            }
        };
        std::vector<std::pair<double, float>> looped, off, render;
        bool a = false, b = false, c = false;
        run(true, false, looped, a); run(false, false, off, b); run(true, true, render, c);
        check(a && !b && !c, "A curve only while the loop plays: none with it off, nor in a render");
        bool same = true;
        for(size_t i = 0; i < off.size(); ++i) same &= off[i] == render[i];
        check(same && std::abs(off.back().second - 120) < 0.01f, "Loop off, or a render: straight through, holding the last point as before");
    }
    {   // ---- The transport along the integral, whatever its steps; loops, JSON, external clock
        double reached[2];
        for(int run = 0; run < 2; ++run) {
            ofxOceanodeContainer owner;
            owner.transport->setDriverMode(TransportDriverMode::FrameStep);
            TestTimeline model(&owner);
            model.setLoop(true, 0, 8);
            lane(model, {{0, 110}});
            Live live; live.minimum = 40; live.maximum = 160;
            live.lfos = {lfo(tools::RandomSmooth, 2, -30, 30, 9), lfo(tools::Ramp, 4, 40, 50, 9), lfo(tools::RandomSteps, 1, -8, 8, 9)};
            live.lfos[1].toward = true; live.lfos[1].curve = 4;
            model.setTempoLfos(live);
            model.update(); owner.transport->stop(); owner.transport->play(); model.update();
            const double step = run == 0 ? 1.0 / 60.0 : 1.0 / 17.0;
            const int steps = static_cast<int>(std::lround(20.0 / step));
            for(int i = 0; i < steps; ++i) { owner.transport->advanceFrameStep(step); model.update(); }
            const auto state = owner.transport->getState();
            reached[run] = state.beatPosition;
            std::shared_ptr<const ofxOceanodeTempoCurve> keep;
            const auto* curve = curveOf(owner, keep);
            check(curve != nullptr && state.beatPosition > 20, "A curve, past two wraps (beat " + std::to_string(state.beatPosition) + ")");
            if(curve == nullptr) continue;
            const double seconds = fine(*curve, 0, state.beatPosition, state.generation);
            check(std::abs(seconds - steps * step) < 0.001, "The position is the tempo's integral (" + std::to_string((seconds - steps * step) * 1000) + " ms in 20 s)");
            check(std::abs(state.bpm - curve->tempoAt(state.runningBeat, state.generation)) < 1e-3, "The BPM everyone reads is the one in effect");
            check(std::abs(state.secondsFor(state.beatsIn(1.7)) - 1.7) < 1e-9 && std::abs(state.secondsFor(state.beatsIn(-1.3)) + 1.3) < 1e-9, "Seconds and beats are each other's inverse");
            float here = 0;
            check(model.liveBpmAt(model.getEditTarget(), std::fmod(state.beatPosition, 8.0), here) && std::abs(here - state.bpm) < 1.5f, "What the lane draws at the playhead is that tempo");
            const auto saved = model.toJson();
            check(saved["tempo"]["live"]["lfos"].size() == 3, "Saved with the lane");
            TestTimeline loaded(&owner);
            static_cast<ofxOceanodeTimelineManager&>(loaded).fromJson(static_cast<ofxOceanodeTimelineManager&>(model).toJson());
            check(loaded.getTempoLfos() == model.getTempoLfos(), "And loaded back");
            loaded.clear();
            // One undo step, beside the lane's points.
            model.beginTimelineEdit();
            auto other = live; other.lfos.pop_back(); other.minimum = 55;
            model.setTempoLfos(other);
            check(model.endTimelineEdit() && model.undoTimelineEdit() && model.getTempoLfos() == live, "Undo brings the LFOs back");
            check(model.redoTimelineEdit() && model.getTempoLfos() == other && model.undoTimelineEdit(), "Redo takes them again");
            // External clock: it waits, and comes back.
            int token = 0;
            owner.transport->claimExternalClock(&token); model.update();
            check(owner.transport->getTempoCurve() == nullptr, "An external clock: the LFOs wait");
            owner.transport->releaseExternalClock(&token); model.update();
            check(owner.transport->getTempoCurve() != nullptr, "Released: they play again");
            model.setTempoLfos({}); model.update();
            check(owner.transport->getTempoCurve() == nullptr && std::abs(owner.transport->getState().bpm - 110) < 0.01f, "Taken out: the written tempo again");
        }
        check(std::abs(reached[0] - reached[1]) < 1e-6, "Steps of 1/60 and 1/17 s reach the same beat (" + std::to_string(reached[0] - reached[1]) + ")");
    }
    {   // ---- A free timeline, on its own transport, which wraps itself
        ofxOceanodeContainer owner;
        owner.transport->setDriverMode(TransportDriverMode::FrameStep);
        TestTimeline model(&owner);
        const auto ref = model.getEditTarget();
        model.setFree(ref, true);
        auto play = *model.playSettings(ref);
        play.loopEnabled = true; play.loopStartBeat = 1; play.loopEndBeat = 5;
        play.bpmAutomationEnabled = true; play.bpmPoints = {{0, 100}}; play.bpmTensions.clear();
        play.bpmLive.lfos = {lfo(tools::RandomSmooth, 2, -40, 40)};
        model.setPlaySettings(ref, play);
        model.update(); model.update();
        auto transport = model.transportFor(ref);
        check(transport != nullptr && transport->isDerived() && transport->getTempoCurve() != nullptr && owner.transport->getTempoCurve() == nullptr, "A free timeline's LFOs are on its own transport");
        transport->play();
        const double start = transport->getState().clockSeconds;
        for(int i = 0; i < 900; ++i) { owner.transport->advanceFrameStep(1.0 / 60.0); model.update(); }
        const auto state = transport->getState();
        const auto curve = transport->getTempoCurve();
        const double seconds = fine(*curve, 0, state.runningBeat, state.generation);
        check(state.loopCount >= 4 && std::abs(state.beatPosition - (1 + std::fmod(state.runningBeat - 1, 4.0))) < 1e-6, "It wraps in its loop (pass " + std::to_string(state.loopCount) + ")");
        check(std::abs(seconds - (state.clockSeconds - start)) < 0.001, "Along the integral (" + std::to_string((seconds - state.clockSeconds + start) * 1000) + " ms in 15 s)");
    }
    {   // ---- Frame-stepped (Render Audio): a note between two frames is stamped on its own instant
        ofxOceanodeContainer owner;
        owner.transport->setDriverMode(TransportDriverMode::FrameStep);
        TestTimeline model(&owner);
        ofParameter<float> pv{"Pitch", 48, 0, 127}, gv{"Gate", 0, 0, 1};
        ofxOceanodeParameter<float> pitch, gate;
        pitch.bindParameter(pv); gate.bindParameter(gv);
        for(auto* p : {&pitch, &gate}) owner.targets[p->getEscapedName()] = p;
        const auto track = model.createTrack("Instrument");
        const auto pb = model.addBinding(track, pitch), gb = model.addBinding(track, gate);
        const auto group = model.createNoteGroup(track, "Notes", pb, gb, "");
        std::string laneId;
        const auto clip = model.createNoteGroupClip(track, group, "Phrase", 0, 12, &laneId);
        auto& notes = model.getLane(track, clip, laneId)->pianoNotes;
        for(int i = 1; i < 24; ++i) notes.push_back({i * 0.5 + 0.013 * (i % 5), 0.2, 60 + i % 5, 0.8f, 1});
        lane(model, {{0, 120}});
        Live live; live.minimum = 40; live.maximum = 200;
        live.lfos = {lfo(tools::RandomSmooth, 2, -50, 50), lfo(tools::RandomSteps, 1, -20, 20)};
        model.setTempoLfos(live);
        model.update(); owner.transport->stop(); owner.transport->play();
        std::vector<double> ons;
        double now = 0;
        auto listener = gv.newListener([&](float& v) { if(v > 0.5f && (ons.empty() || now - ons.back() > 0.05)) ons.push_back(now - ofxOceanodeScheduling::frameBackdateSeconds()); });
        model.update();
        while(owner.transport->getState().beatPosition < 11.9) { now += 1.0 / 60.0; owner.transport->advanceFrameStep(1.0 / 60.0); model.update(); }
        const auto curve = owner.transport->getTempoCurve();
        const auto gen = owner.transport->getState().generation;
        double worst = 0;
        for(size_t i = 0; i < ons.size() && i < notes.size(); ++i) worst = std::max(worst, std::abs(ons[i] - fine(*curve, 0, notes[i].startBeat, gen)));
        std::cout << "Frame-stepped notes: " << ons.size() << ", worst " << worst * 1000 << " ms off the integral.\n";
        check(ons.size() == notes.size() && worst < 0.001, "A render's notes are on the integral too");
    }
    {   // ---- Real time: what is handed ahead lands on the integral
        ofxOceanodeContainer owner;
        TestTimeline model(&owner);
        ofParameter<float> pv{"Pitch", 48, 0, 127}, gv{"Gate", 0, 0, 1};
        ofxOceanodeParameter<float> pitch, gate;
        pitch.bindParameter(pv); gate.bindParameter(gv);
        for(auto* p : {&pitch, &gate}) owner.targets[p->getEscapedName()] = p;
        const auto track = model.createTrack("Instrument");
        const auto pb = model.addBinding(track, pitch), gb = model.addBinding(track, gate);
        const auto group = model.createNoteGroup(track, "Notes", pb, gb, "");
        std::string laneId;
        const auto clip = model.createNoteGroupClip(track, group, "Phrase", 0, 4, &laneId);
        auto& notes = model.getLane(track, clip, laneId)->pianoNotes;
        for(int i = 0; i < 16; ++i) notes.push_back({i * 0.25 + (i % 2) * 0.07, 0.1, 60 + i % 5, 0.8f, 1});
        std::vector<Sent> sent;
        ofxOceanodeScheduling::registerParameterTarget(&gate, &model, [&](const auto& e) { sent.push_back({e.dueSteadyTimeUs, e.value, e.isCorrection}); return true; });
        ofxOceanodeScheduling::registerParameterTarget(&pitch, &model, [&](const auto&) { return true; });
        model.setSchedulingLookaheadAdaptive(false); model.setSchedulingLookaheadMs(150);
        model.setLoop(true, 0, 4);
        lane(model, {{0, 130}, {4, 170}});
        Live live; live.minimum = 40; live.maximum = 240;
        live.lfos = {lfo(tools::RandomSteps, 1, -50, 50), lfo(tools::RandomSmooth, 2, -20, 20), lfo(tools::Ramp, 4, 60, 80)};
        live.lfos[2].toward = true; live.lfos[2].curve = 5;
        model.setTempoLfos(live);
        model.update(); owner.transport->stop(); owner.transport->play(); model.update();
        const auto first = owner.transport->getState();
        for(;;) {
            std::this_thread::sleep_for(std::chrono::milliseconds(12));
            owner.transport->syncRealTime(); model.update();
            if(owner.transport->getState().beatPosition > 13.2) break;
        }
        const auto last = owner.transport->getState();
        const auto curve = owner.transport->getTempoCurve();
        check(curve != nullptr, "Playing on a curve");
        std::vector<double> ons;
        for(const auto& s : sent) if(!s.correction && s.value == "1") ons.push_back(static_cast<double>(static_cast<int64_t>(s.due) - static_cast<int64_t>(first.steadyTimeUs)) / 1000.0);
        double worst = 0, plain = 0;
        int found = 0, expected = 0;
        for(int n = 1; n < 52; ++n) {
            const double beat = (n / 16) * 4 + (n % 16) * 0.25 + ((n % 16) % 2) * 0.07;
            if(beat > last.beatPosition) break;
            ++expected;
            const double ms = fine(*curve, first.beatPosition, beat, first.generation) * 1000.0;
            double near = 1e9;
            for(double on : ons) if(std::abs(on - ms) < std::abs(near)) near = on - ms;
            if(std::abs(near) < 25) { ++found; worst = std::max(worst, std::abs(near)); }
            plain = std::max(plain, std::abs(ms - (beat - first.beatPosition) * 60000.0 / 130.0));
        }
        int corrections = 0;
        for(const auto& s : sent) corrections += s.correction ? 1 : 0;
        std::cout << "Scheduled notes: " << found << " of " << expected << " over three loop passes, worst " << worst << " ms off the integral (a flat 130 BPM would be up to "
                  << plain << " ms off), " << corrections << " corrections, " << ons.size() << " gate-ons.\n";
        check(expected > 45 && found == expected && worst < 1.0, "Every note within 1 ms of the integrated tempo");
        check(static_cast<int>(ons.size()) <= expected + 4 && corrections == 0, "None twice, none repaired");
        owner.transport->pause(); model.update();
        ofxOceanodeScheduling::unregisterOwner(&model);
    }
    if(failures > 0) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << "Tempo LFOs passed: draws per pass and play, seeds, wraps, chance, limits, the integral at any step, free timelines, scheduling, external clock, saving, none = as before.\n";
    return 0;
}
'''
if __name__ == '__main__':
    fixture.main(cases=cases)
