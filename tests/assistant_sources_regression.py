#!/usr/bin/env python3
"""The composition assistant's sound sources (src/Assistant/ofxOceanodeTimelineAssistantSources.h):
search_sounds and get_sound, with a stand-in audio addon whose jobs finish on
worker threads a moment later, as the SuperCollider addon's do (Splice's
database, freesound.org).

- The tools are offered only when the provider has sources; their names.
- A search's listing and a fetch's path and note come through the poll, as
  the agent loop asks for them; the addon's error comes back as a refusal.
- Refused plainly: an unknown source, a bad type, an id without a source,
  an id no search listed, no provider at all.
- A poll dropped mid-job (Stop) never waits for the worker.

What the SC addon does behind them (sqlite3 on Splice's database, the
Freesound API, the copies into Samples/) runs only in the app.
"""
import attachment_regression as native

native.fixture.CASES = r'''
#include "ofxOceanodeTimeline.h"
#include "Assistant/ofxOceanodeTimelineAssistantConvert.h"
#include <chrono>
#include <thread>

static int failures = 0;
static void check(bool condition, const std::string& message) {
    if(!condition) { std::cerr << "FAIL: " << message << "\n"; ++failures; }
}
static bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }
namespace assistant = ofxOceanodeTimelineAssistant;
using Json = nlohmann::json;
using Job = ofxOceanodeTimelineAssistantProvider::SoundJob;

class FakeProvider : public ofxOceanodeTimelineAssistantProvider {
public:
    std::vector<std::string> sources = {"splice", "freesound"};
    Json lastQuery;
    std::vector<std::string> soundSources() override { return sources; }
    static std::shared_ptr<Job> later(std::string text, std::string note, std::string error, int ms) {
        auto job = std::make_shared<Job>();
        std::thread([job, text, note, error, ms]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(ms));
            job->text = text; job->note = note; job->error = error;
            job->done.store(true, std::memory_order_release);
        }).detach();
        return job;
    }
    std::shared_ptr<Job> searchSounds(const std::string& source, const Json& query) override {
        lastQuery = query;
        if(source == "freesound" && query.value("text", std::string()) == "offline") return later("", "", "No answer from Freesound.", 5);
        return later(source == "splice" ? "SPLICE ...: 1 on this disk\n  splice:42  Snare_Dusty.wav | one-shot"
                                        : "FREESOUND ...: 1 sounds\n  freesound:777  rain on tin | by someone, CC0", "", "", 20);
    }
    std::shared_ptr<Job> fetchSound(const std::string& id) override {
        if(id == "freesound:777") return later("/samples/Freesound/777_rain_on_tin.wav", "licence CC0", "", 20);
        if(id == "splice:42") return later("/samples/Splice/Snare_Dusty.wav", "", "", 400);
        return nullptr;
    }
};

int main() {
    assistant::Poll pending;
    const assistant::Defer defer = [&](assistant::Poll poll) { pending = std::move(poll); };
    auto run = [&](const std::string& name, const Json& input, bool expectError = false) {
        bool isError = false;
        std::string text = assistant::runSourceTool(name, input, defer, isError);
        const auto started = std::chrono::steady_clock::now();
        while(pending) {
            if(pending(text, isError)) pending = nullptr;
            else if(std::chrono::steady_clock::now() - started > std::chrono::seconds(10)) { text = "never finished"; isError = true; pending = nullptr; }
            else std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if(isError != expectError) { std::cerr << "FAIL: " << name << (expectError ? " should have been refused: " : " was refused: ") << text << "\n"; ++failures; }
        std::cout << "--- " << name << (isError ? " [refused]" : "") << "\n" << text << "\n";
        return text;
    };
    auto names = [](const Json& tools) {
        std::set<std::string> out;
        for(const auto& t : tools) out.insert(t.value("name", std::string()));
        return out;
    };

    // ---- No provider: not offered, refused.
    ofxOceanodeTimelineAssistantProviders::setProvider(nullptr);
    check(!names(assistant::allToolDefinitions(false)).count("search_sounds"), "No provider: no search_sounds");
    check(has(run("search_sounds", {{"source", "splice"}, {"query", "snare"}}, true), "No audio addon"), "No provider: refused");

    FakeProvider provider;
    ofxOceanodeTimelineAssistantProviders::setProvider(&provider);
    auto all = names(assistant::allToolDefinitions(true));
    check(all.count("search_sounds") && all.count("get_sound"), "With sources: both tools offered");
    for(const auto& tool : assistant::allToolDefinitions(true))
        if(tool.value("name", std::string()) == "search_sounds")
            check(tool["input_schema"]["properties"]["source"]["enum"] == Json({"splice", "freesound"}), "The source enum is the provider's sources");
    provider.sources.clear();
    check(!names(assistant::allToolDefinitions(true)).count("get_sound"), "No sources: no tools");
    provider.sources = {"splice", "freesound"};

    // ---- Search through the poll; the query as the addon gets it.
    auto text = run("search_sounds", {{"source", "Splice"}, {"query", "snare dusty"}, {"type", "one-shot"}, {"bpm", 0}, {"key", "Am"}, {"max_seconds", 2}, {"page", 0}});
    check(has(text, "splice:42"), "Splice listing comes back");
    check(provider.lastQuery["type"] == "oneshot" && provider.lastQuery["key"] == "Am" && provider.lastQuery["page"] == 1 &&
          provider.lastQuery["max_seconds"] == 2.0, "Query normalised (type, page)");
    text = run("search_sounds", {{"source", "freesound"}, {"query", "rain"}, {"type", "any"}, {"bpm", 0}, {"key", ""}, {"max_seconds", 0}, {"page", 1}});
    check(has(text, "freesound:777") && provider.lastQuery["type"] == "", "Freesound listing; any = no type");
    check(has(run("search_sounds", {{"source", "freesound"}, {"query", "offline"}}, true), "No answer"), "The addon's error is a refusal");
    check(has(run("search_sounds", {{"source", "youtube"}, {"query", "x"}}, true), "Sources: splice, freesound"), "Unknown source refused");
    run("search_sounds", {{"source", "splice"}, {"query", "x"}, {"type", "drone"}}, true);

    // ---- Fetch.
    text = run("get_sound", {{"sound", "freesound:777"}});
    check(has(text, "/samples/Freesound/777_rain_on_tin.wav") && has(text, "licence CC0") && has(text, "load_sample"), "Path and note");
    check(has(run("get_sound", {{"sound", "freesound:1"}}, true), "search_sounds first"), "An id no search listed");
    check(has(run("get_sound", {{"sound", "12345"}}, true), "as search_sounds lists it"), "An id without its source");

    // ---- Stop mid-fetch: dropping the poll returns at once.
    bool isError = false;
    const auto started = std::chrono::steady_clock::now();
    assistant::runSourceTool("get_sound", {{"sound", "splice:42"}}, defer, isError);
    check(static_cast<bool>(pending), "A fetch defers");
    std::string ignored;
    check(!pending(ignored, isError), "Not done on the first frame");
    pending = nullptr;
    check(std::chrono::steady_clock::now() - started < std::chrono::milliseconds(200), "Dropping the poll does not wait for the worker");

    ofxOceanodeTimelineAssistantProviders::setProvider(nullptr);
    if(failures > 0) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << "Assistant sources passed: offered with sources, search and fetch through the poll, refusals, Stop.\n";
    return 0;
}
'''

if __name__ == '__main__':
    sources = [str(p) for p in (native.ADDON / 'src').rglob('*.cpp')]
    sources += ['src/Managers/ofxOceanodeScheduling.cpp', 'src/Controls/ofxOceanodeBaseController.cpp']
    includes = [native.ADDON / 'src', *sorted({p.parent for p in (native.ADDON / 'src').rglob('*.h')})]
    native.fixture.main(extra_sources=sources, extra_includes=includes)
