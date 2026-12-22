//
//  ofxOceanodeTimelineAssistantPrompt.h
//  ofxOceanodeTimeline
//
//  What the assistant is told: the system prompt of a conversation (the
//  instructions in assistant/prompt.md, the knowledge files, the user's taste
//  profile; frozen for the conversation, so it is cached) and the context
//  block that goes with each request (the timeline, the selection, the
//  playhead; the song's state with the first request). Shared by the panel
//  and the tests. Header only.
//

#pragma once

#include "ofxOceanodeTimelineAssistantProvider.h"
#include "ofxOceanodeTimelineAssistantTools.h"
#include <filesystem>
#include <fstream>
#include <sstream>

namespace ofxOceanodeTimelineAssistant {

// The addon's assistant/ folder, found from this header (a development
// build reads the addon itself, as the SC addon reads its synthdefs).
inline std::string addonAssistantFolder() {
    return (std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "assistant").string();
}

inline std::string readTextFile(const std::string& path) {
    std::ifstream file(path);
    if(!file) return "";
    std::stringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
}

// The taste profile at `path`, made from the addon's default the first time.
inline void ensureTasteProfile(const std::string& path) {
    std::error_code error;
    if(std::filesystem::exists(path, error)) return;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), error);
    std::filesystem::copy_file(std::filesystem::path(addonAssistantFolder()) / "taste_profile_default.md", path, error);
}

// Knowledge files in prompt order: the timeline's own (timeline/, recipes/),
// then the audio addon's (node notes, library).
inline std::vector<std::string> knowledgeFiles() {
    std::vector<std::string> files;
    for(const char* sub : {"timeline", "recipes"}) {
        std::error_code error;
        std::vector<std::string> found;
        for(std::filesystem::directory_iterator it(std::filesystem::path(addonAssistantFolder()) / sub, error), end;
            !error && it != end; it.increment(error))
            if(it->path().extension() == ".md") found.push_back(it->path().string());
        std::sort(found.begin(), found.end());
        files.insert(files.end(), found.begin(), found.end());
    }
    if(auto* provider = ofxOceanodeTimelineAssistantProviders::provider())
        for(const auto& file : provider->knowledgeFiles()) files.push_back(file);
    return files;
}

// Instructions + knowledge files + taste profile: a conversation's frozen prefix.
// `editing`: the edit tools are offered (their instructions, assistant/prompt_edit.md, follow the general ones).
// `sound`: the sound tools too (assistant/prompt_sound.md); `graph`: the
// graph tools (prompt_graph.md); `hear`: render, analysis and proposals (prompt_hear.md).
// `convert`: the tools for converting a hand-patched project (prompt_convert.md).
inline std::string systemPrompt(const std::vector<std::string>& files, const std::string& tasteProfilePath, bool editing = false, bool sound = false,
                                bool graph = false, bool hear = false, bool convert = false) {
    std::string system = readTextFile((std::filesystem::path(addonAssistantFolder()) / "prompt.md").string());
    if(system.empty())
        system = "You are the composition assistant inside OceanAudio's timeline. Read the song with your tools and answer in musical terms.\n";
    // What this build can do, said once from what it really offers (the
    // sections below hold the how; none of them says what is missing).
    system += "\n# In this build\n";
    system += std::string("- Timeline edits (notes, drum rows, harmony, clips, loop, tempo): ") + (editing ? "yes, with your editing tools.\n" : "no; describe them as text.\n");
    system += std::string("- Sound and mix (controls, pads, samples, routes, mixer strips): ") + (sound ? "yes, with set_controls, set_mod_route, set_mixer, load_sample.\n" : "no; give exact values as text.\n");
    system += std::string("- Adding instruments, effects, returns, Mute and FX tracks: ") + (graph ? "yes, with your graph tools.\n" : "no; describe them as steps for the user.\n");
    system += std::string("- Hearing: ") + (hear ? "a render tool measures what plays when the user has renders switched on; otherwise reason from the notes and the patch.\n"
                                                   : "no measurement; reason from the notes and the patch.\n");
    system += std::string("- Converting a hand-patched project to tracks: ") + (convert ? std::string("yes: survey_patch first, then the steps under \"Converting a hand-patched project\".") +
                                                                                                  (graph ? "\n" : " There is no audio engine here, so adopt_as_track and add_generator_track are not available: survey, plan, and do what the other tools can.\n")
                                                                                      : std::string("no; describe the steps for the user.\n"));
    system += "Anything a tool does not cover is a suggestion in text, with exact values. Never claim a change no tool confirmed.\n";
    if(editing) system += "\n" + readTextFile((std::filesystem::path(addonAssistantFolder()) / "prompt_edit.md").string());
    if(sound) system += "\n" + readTextFile((std::filesystem::path(addonAssistantFolder()) / "prompt_sound.md").string());
    if(graph) system += "\n" + readTextFile((std::filesystem::path(addonAssistantFolder()) / "prompt_graph.md").string());
    if(hear) system += "\n" + readTextFile((std::filesystem::path(addonAssistantFolder()) / "prompt_hear.md").string());
    if(convert) system += "\n" + readTextFile((std::filesystem::path(addonAssistantFolder()) / "prompt_convert.md").string());
    system += "\n# Knowledge files\nCurated notes about OceanAudio and this user: engine facts and defaults, not rules for the music.\n";
    for(const auto& file : files) {
        const auto text = readTextFile(file);
        if(text.empty()) continue;
        system += "\n<knowledge file=\"" + std::filesystem::path(file).filename().string() + "\">\n" + text + "\n</knowledge>\n";
    }
    const auto taste = readTextFile(tasteProfilePath);
    system += "\n# This user's taste profile (theirs, edited in the panel; it overrides recipes where they disagree)\n<taste_profile>\n" +
              (taste.empty() ? std::string("(empty)") : taste) + "\n</taste_profile>\n";
    return system;
}

// The selection as the context block names it.
inline std::string selectionDescription(const LiveContext& context, bool useSelection, const std::string& typedBars) {
    const auto* sequence = context.sequence();
    if(sequence == nullptr) return "none";
    const auto info = context.songInfo();
    double from = 0.0, to = 0.0;
    std::string typed;
    if(!typedBars.empty() && parseBars(typedBars, info, songEnd(*sequence, info), from, to))
        typed = "bars " + barOf(from, info.beatsPerBar()) + "-" + barOf(to - 1e-6, info.beatsPerBar()) + " (typed in the panel)";
    if(!useSelection) return typed.empty() ? "not used: the whole song" : typed;
    const auto& selection = context.selection;
    std::string text;
    if(selection.valid && (!selection.trackIds.empty() || !selection.clips.empty())) {
        std::set<std::string> tracks = selection.trackIds;
        double clipFrom = 1e18, clipTo = -1e18;
        for(const auto& [trackId, clipId] : selection.clips) {
            tracks.insert(trackId);
            if(const auto* clip = sequence->findClip(trackId, clipId)) {
                clipFrom = std::min(clipFrom, clip->startBeat);
                clipTo = std::max(clipTo, clip->startBeat + clip->durationBeats);
            }
        }
        for(const auto& id : tracks)
            if(const auto* track = sequence->findTrack(id)) text += (text.empty() ? "tracks " : ", ") + track->name;
        if(!selection.clips.empty() && clipTo > clipFrom)
            text += "; " + std::to_string(selection.clips.size()) + " clip" + (selection.clips.size() == 1 ? "" : "s") +
                    " covering bars " + barOf(clipFrom, info.beatsPerBar()) + "-" + barOf(clipTo - 1e-6, info.beatsPerBar()) +
                    " (beats " + num(clipFrom) + "-" + num(clipTo) + ")";
    }
    if(!typed.empty()) return typed + (text.empty() ? std::string() : "; " + text);
    return text.empty() ? "nothing selected (the whole song)" : text;
}

// The block before the user's words: timeline, playhead, selection; and the
// song's state with a conversation's first request.
inline std::string contextBlock(const LiveContext& context, const std::string& selection, double playhead, bool playing, bool withState) {
    const auto* sequence = context.sequence();
    if(sequence == nullptr) return "<context>No timeline is open: the project has none yet. create_timeline makes it (needed before anything is written); "
                                   "survey_patch reads the patch as it is.</context>\n\n";
    const auto info = context.songInfo();
    std::ostringstream out;
    out << "<context>\nTimeline \"" << (context.manager != nullptr ? context.manager->timelineName(context.ref) : std::string())
        << "\", playhead at beat " << num(playhead, 2) << " (bar " << barOf(playhead, info.beatsPerBar()) << ")"
        << (playing ? ", playing" : ", stopped") << "\nSelection: " << selection << "\n</context>\n";
    if(withState) out << "<song_state>\n" << songSummary(*sequence, info, context.hooks()) << "</song_state>\n";
    return out.str() + "\n";
}

}  // namespace ofxOceanodeTimelineAssistant
