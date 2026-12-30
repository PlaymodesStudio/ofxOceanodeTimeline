//
//  ofxOceanodeTimelineAssistantSources.h
//  ofxOceanodeTimeline
//
//  The composition assistant's sound sources beyond the sample folders
//  (docs/assistant.md): the user's Splice library (what they bought, with
//  its bpm, key, loop or one-shot, pack and tags) and freesound.org.
//
//  - search_sounds: one source searched with words and filters; each sound
//    listed with an id ("splice:123", "freesound:456").
//  - get_sound: a listed sound made a file of the app's sample folder (a
//    Freesound download, a copy out of the Splice folder), whose absolute
//    path load_sample, set_step_pattern and place_audio take.
//
//  Both take a moment, so they run on the audio addon's workers
//  (ofxOceanodeTimelineAssistantProvider::SoundJob) and come back through
//  the agent's defer: the tools after them in the round wait. A stopped
//  request drops the poll, never waits for the network.
//
//  Header only.
//

#pragma once

#include "ofxOceanodeTimelineAssistantGraph.h"
#include <chrono>

namespace ofxOceanodeTimelineAssistant {

inline bool isSourceTool(const std::string& name) { return name == "search_sounds" || name == "get_sound"; }

// The tools, when the audio addon has sources (`sources`: their names).
inline nlohmann::json sourceToolDefinitions(const std::vector<std::string>& sources) {
    using Json = nlohmann::json;
    Json tools = Json::array();
    if(sources.empty()) return tools;
    std::string names;
    for(const auto& s : sources) names += (names.empty() ? "" : ", ") + s;
    auto tool = [](const std::string& name, const std::string& description, Json properties) {
        Json required = Json::array();
        for(auto it = properties.begin(); it != properties.end(); ++it) required.push_back(it.key());
        return Json{{"name", name}, {"description", description},
                    {"input_schema", {{"type", "object"}, {"properties", properties}, {"required", required}, {"additionalProperties", false}}}};
    };
    auto described = [](Json type, const std::string& description) { type["description"] = description; return type; };
    const Json text = {{"type", "string"}};
    const Json number = {{"type", "number"}};
    tools.push_back(tool("search_sounds",
        "Search a sound source beyond the sample folders (" + names + "). \"splice\": the user's own Splice library (what they bought "
        "and downloaded in the Splice app), with Splice's bpm, key, loop/one-shot, pack and tags: their taste, chosen by them. "
        "\"freesound\": freesound.org, millions of sounds under Creative Commons licences (field recordings, foley, textures, odd "
        "one-shots), with Freesound's own estimates of note and tempo. Each result has an id: give it to get_sound to make it a file. "
        "Takes a few seconds.",
        {{"source", described(Json{{"type", "string"}, {"enum", sources}}, "Where to search")},
         {"query", described(text, "Words (\"snare dusty\", \"rain on tin roof\"); for Splice they match name, tags, pack and key, \"\" lists the newest")},
         {"type", described(Json{{"type", "string"}, {"enum", {"any", "oneshot", "loop"}}}, "One-shots, loops, or any")},
         {"bpm", described(number, "A tempo the sound should have (loops), 0 for any")},
         {"key", described(text, "A key or note (\"A\", \"F#\", \"Cm\"), \"\" for any")},
         {"max_seconds", described(number, "Longest duration, 0 for any")},
         {"page", described(Json{{"type", "integer"}}, "1 for the first results, 2 for the next...")}}));
    tools.push_back(tool("get_sound",
        "Make a sound listed by search_sounds a file in the app's sample folder (Freesound: downloaded, with its credit noted in "
        "credits.txt beside it; Splice: copied out of the Splice folder, so presets never point into it). Returns the file's absolute "
        "path: give it to load_sample, set_step_pattern or place_audio (a Wave track: loops, vocals, field recordings). Tell the user the licence when the result names one.",
        {{"sound", described(text, "An id as search_sounds lists it (\"freesound:123456\", \"splice:789\")")}}));
    return tools;
}

inline std::string runSourceTool(const std::string& name, const nlohmann::json& input, const Defer& defer, bool& isError) {
    auto fail = [&](const std::string& message) { isError = true; return message; };
    auto* provider = ofxOceanodeTimelineAssistantProviders::provider();
    if(provider == nullptr || provider->soundSources().empty()) return fail("No audio addon with sound sources in this build.");
    auto str = [&](const char* key) { return input.contains(key) && input[key].is_string() ? input[key].get<std::string>() : std::string(); };
    auto value = [&](const char* key) { return input.contains(key) && input[key].is_number() ? input[key].get<double>() : 0.0; };

    using Job = ofxOceanodeTimelineAssistantProvider::SoundJob;
    // The job's answer, a frame or more later; the poll gives up after `limit` seconds.
    auto wait = [&](std::shared_ptr<Job> job, double limit, std::function<std::string(const Job&)> answer) {
        const auto started = std::chrono::steady_clock::now();
        defer([job, limit, started, answer](std::string& text, bool& failed) {
            if(!job->done.load(std::memory_order_acquire)) {
                if(std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count() < limit) return false;
                failed = true;
                text = "No answer after " + std::to_string(static_cast<int>(limit)) + " s (the network?). Try again, or another source.";
                return true;
            }
            if(!job->error.empty()) { failed = true; text = job->error; return true; }
            text = answer(*job);
            return true;
        });
        return std::string();
    };

    if(name == "search_sounds") {
        const auto source = lowerCopy(str("source"));
        const auto sources = provider->soundSources();
        if(std::find(sources.begin(), sources.end(), source) == sources.end()) {
            std::string names;
            for(const auto& s : sources) names += (names.empty() ? "" : ", ") + s;
            return fail("No source \"" + source + "\". Sources: " + names + ".");
        }
        auto type = lowerCopy(str("type"));
        if(type == "any") type.clear();
        if(type == "one-shot" || type == "one shot") type = "oneshot";
        if(!type.empty() && type != "oneshot" && type != "loop") return fail("type is any, oneshot or loop, not \"" + str("type") + "\".");
        nlohmann::json query = {{"text", str("query")}, {"type", type}, {"bpm", std::max(0.0, value("bpm"))}, {"key", str("key")},
                                {"max_seconds", std::max(0.0, value("max_seconds"))},
                                {"page", std::max(1, static_cast<int>(value("page")))}};
        auto job = provider->searchSounds(source, query);
        if(job == nullptr) return fail("The audio addon cannot search " + source + ".");
        return wait(job, 60.0, [](const Job& done) { return done.text; });
    }

    if(name == "get_sound") {
        const auto id = str("sound");
        if(id.find(':') == std::string::npos) return fail("Give a sound as search_sounds lists it (\"freesound:123456\", \"splice:789\").");
        auto job = provider->fetchSound(id);
        if(job == nullptr) return fail("No sound \"" + id + "\" in this conversation's results: search_sounds first and give one of its ids.");
        // A Freesound original can be large: downloads get minutes.
        return wait(job, 660.0, [id](const Job& done) {
            return "FILE for " + id + ": " + done.text + "\nGive this path to load_sample (a kit's pad), set_step_pattern (a sample track) or place_audio (a Wave track)." +
                   (done.note.empty() ? std::string() : "\n" + done.note);
        });
    }
    return fail("Unknown tool " + name + ".");
}

}  // namespace ofxOceanodeTimelineAssistant
