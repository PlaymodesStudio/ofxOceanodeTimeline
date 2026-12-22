//
//  ofxOceanodeTimelineAssistantAgent.h
//  ofxOceanodeTimeline
//
//  The composition assistant's agent loop (docs/assistant.md): one
//  conversation with Claude through the Anthropic Messages API, streamed,
//  with client tools run on the main thread between rounds.
//
//  - A worker thread only streams one request and assembles the reply from
//    its events (MessageBuilder). update(), on the main thread, runs the
//    tools the reply asks for against the live model and starts the next
//    round, until the model answers without tools (or a round limit).
//  - The prefix stays frozen for the whole conversation: the system prompt
//    (instructions, knowledge files, taste profile as they were when the
//    conversation began) and the tool definitions are byte-identical on
//    every request, and the history is append-only, every content block
//    echoed back as it came (thinking blocks with their signatures). That
//    keeps the prompt cache warm and the model's earlier thinking valid.
//  - A request that ends without an answer (stopped, failed, refused, cut
//    at the output limit) leaves the conversation as it was before it.
//  - Cost: every round's usage, priced per model, summed per request.
//
//  No ImGui and no timeline here: the panel draws it, the tools are given.
//  Header only.
//

#pragma once

#include "ofxOceanodeAnthropic.h"
#include <algorithm>
#include <atomic>
#include <map>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace ofxOceanodeTimelineAssistant {

using Json = nlohmann::json;

constexpr const char* kModel = "claude-opus-5-5";

// ---- Cost ----

struct Usage {
    long long input = 0, cacheWrite = 0, cacheRead = 0, output = 0;
    double dollars = 0.0;
    int rounds = 0;
    void add(const Usage& other) {
        input += other.input; cacheWrite += other.cacheWrite; cacheRead += other.cacheRead; output += other.output;
        dollars += other.dollars; rounds += other.rounds;
    }
};

// Dollars per million tokens: input, output (cache writes 1.25x input for the
// 5-minute cache; reads as listed). Claude Opus 5.5 unless the reply names
// another model (a refusal fallback serves some turns elsewhere).
struct Price { double input, output, cacheRead; };
inline Price priceOf(const std::string& model) {
    if(model.rfind("claude-opus-5-5", 0) == 0) return {4.0, 20.0, 0.20};
    if(model.rfind("claude-sonnet-5-5", 0) == 0) return {2.0, 10.0, 0.10};
    if(model.rfind("claude-sonnet", 0) == 0) return {2.0, 10.0, 0.20};
    if(model.rfind("claude-haiku-5-5", 0) == 0) return {0.10, 0.50, 0.01};
    if(model.rfind("claude-opus", 0) == 0) return {5.0, 25.0, 0.50};   // Opus 5 / 4.x
    return {4.0, 20.0, 0.20};
}
inline Usage usageOf(const Json& usage, const std::string& model) {
    Usage u;
    if(!usage.is_object()) return u;
    auto read = [&](const char* key) -> long long {
        return usage.contains(key) && usage[key].is_number() ? usage[key].get<long long>() : 0;
    };
    u.input = read("input_tokens");
    u.cacheWrite = read("cache_creation_input_tokens");
    u.cacheRead = read("cache_read_input_tokens");
    u.output = read("output_tokens");
    const auto p = priceOf(model);
    u.dollars = (u.input * p.input + u.cacheWrite * p.input * 1.25 + u.cacheRead * p.cacheRead + u.output * p.output) / 1e6;
    u.rounds = 1;
    return u;
}
// A reply's usage: per attempt when a refusal fallback ran (usage.iterations,
// each priced by the model that ran it), else the top-level counts.
inline Usage replyUsage(const Json& usage, const std::string& model) {
    if(usage.is_object() && usage.contains("iterations") && usage["iterations"].is_array() && !usage["iterations"].empty()) {
        Usage total;
        for(const auto& attempt : usage["iterations"]) {
            const std::string attemptModel = attempt.is_object() && attempt.contains("model") && attempt["model"].is_string()
                ? attempt["model"].get<std::string>() : model;
            auto u = usageOf(attempt, attemptModel);
            u.rounds = 0;
            total.add(u);
        }
        total.rounds = 1;
        return total;
    }
    return usageOf(usage, model);
}
inline std::string dollarsText(double dollars) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), dollars < 0.995 ? "$%.3f" : "$%.2f", dollars);
    return buffer;
}
inline std::string tokensText(long long tokens) {
    char buffer[32];
    if(tokens >= 1000) std::snprintf(buffer, sizeof(buffer), "%.1fk", tokens / 1000.0);
    else std::snprintf(buffer, sizeof(buffer), "%lld", tokens);
    return buffer;
}

// ---- One reply, assembled from its stream ----

struct ToolCall {
    std::string id, name;
    Json input = Json::object();
    bool valid = true;
    std::string raw;   // the input as streamed, when it did not parse
};

class MessageBuilder {
public:
    // The text the user sees as it streams (text blocks), and the latest
    // progress note (a non-empty thinking block under display "updates").
    std::function<void(const std::string& delta)> onText;
    std::function<void(const std::string& note)> onProgress;
    std::function<void(const std::string& name)> onToolStart;

    void event(const std::string& name, const Json& data) {
        if(name == "message_start" && data.contains("message")) {
            const auto& message = data["message"];
            model = message.value("model", std::string(kModel));
            if(message.contains("usage")) usage = message["usage"];
        } else if(name == "content_block_start") {
            const size_t index = data.value("index", blocks.size());
            if(blocks.size() <= index) { blocks.resize(index + 1); partial.resize(index + 1); }
            blocks[index] = data.contains("content_block") ? data["content_block"] : Json::object();
            if(blocks[index].value("type", "") == "tool_use") {
                partial[index].clear();
                if(onToolStart) onToolStart(blocks[index].value("name", ""));
            }
        } else if(name == "content_block_delta") {
            const size_t index = data.value("index", size_t(0));
            if(index >= blocks.size() || !data.contains("delta")) return;
            const auto& delta = data["delta"];
            const std::string type = delta.value("type", "");
            auto& block = blocks[index];
            if(type == "text_delta") {
                const auto text = delta.value("text", "");
                block["text"] = block.value("text", "") + text;
                if(onText) onText(text);
            } else if(type == "thinking_delta") {
                block["thinking"] = block.value("thinking", "") + delta.value("thinking", "");
                if(onProgress && !block["thinking"].get<std::string>().empty()) onProgress(block["thinking"].get<std::string>());
            } else if(type == "signature_delta") {
                block["signature"] = block.value("signature", "") + delta.value("signature", "");
            } else if(type == "input_json_delta") {
                partial[index] += delta.value("partial_json", "");
            } else if(type == "citations_delta" && delta.contains("citation")) {
                if(!block.contains("citations") || !block["citations"].is_array()) block["citations"] = Json::array();
                block["citations"].push_back(delta["citation"]);
            }
        } else if(name == "content_block_stop") {
            const size_t index = data.value("index", size_t(0));
            if(index >= blocks.size()) return;
            auto& block = blocks[index];
            if(block.value("type", "") == "tool_use") {
                // Strict parse (eager input streaming leaves validation to us).
                const auto parsed = partial[index].empty() ? Json::object() : Json::parse(partial[index], nullptr, false);
                if(parsed.is_object()) block["input"] = parsed;
                else { block["input"] = Json::object(); invalidInputs[index] = partial[index]; }
            }
        } else if(name == "message_delta") {
            if(data.contains("delta")) {
                const auto& delta = data["delta"];
                if(delta.contains("stop_reason") && delta["stop_reason"].is_string()) stopReason = delta["stop_reason"].get<std::string>();
                if(delta.contains("stop_details")) stopDetails = delta["stop_details"];
            }
            if(data.contains("usage") && data["usage"].is_object())
                for(auto it = data["usage"].begin(); it != data["usage"].end(); ++it) usage[it.key()] = it.value();
        }
    }

    // The reply as it goes back into the history. After a refusal fallback
    // that switched models mid-output, what the declined model thought or
    // called before the last switch is left out (the API's echo rule); the
    // fallback block itself stays where it was.
    Json content() const {
        size_t lastFallback = std::string::npos;
        for(size_t i = 0; i < blocks.size(); ++i) if(blocks[i].value("type", "") == "fallback") lastFallback = i;
        Json out = Json::array();
        for(size_t i = 0; i < blocks.size(); ++i) {
            const auto& block = blocks[i];
            if(!block.is_object() || block.empty()) continue;
            const std::string type = block.value("type", "");
            if(lastFallback != std::string::npos && i < lastFallback &&
               (type == "thinking" || type == "redacted_thinking" || type == "tool_use")) continue;
            out.push_back(block);
        }
        return out;
    }
    std::vector<ToolCall> toolCalls() const {
        std::vector<ToolCall> calls;
        const auto final = content();
        for(size_t i = 0; i < blocks.size(); ++i) {
            const auto& block = blocks[i];
            if(!block.is_object() || block.value("type", "") != "tool_use") continue;
            // (Only those that stay in the history.)
            const auto id = block.value("id", "");
            if(std::none_of(final.begin(), final.end(), [&](const Json& b) { return b.value("id", "") == id; })) continue;
            ToolCall call;
            call.id = id;
            call.name = block.value("name", "");
            call.input = block.contains("input") ? block["input"] : Json::object();
            const auto bad = invalidInputs.find(i);
            if(bad != invalidInputs.end()) { call.valid = false; call.raw = bad->second; }
            calls.push_back(std::move(call));
        }
        return calls;
    }
    std::string text() const {
        std::string out;
        for(const auto& block : content())
            if(block.value("type", "") == "text") out += block.value("text", "");
        return out;
    }

    std::vector<Json> blocks;
    std::vector<std::string> partial;
    std::map<size_t, std::string> invalidInputs;
    std::string stopReason, model = kModel;
    Json stopDetails, usage = Json::object();
};

// ---- The conversation ----

struct ChatItem {
    enum class Kind { User, Assistant, Progress, Tool, Error, Info };
    Kind kind = Kind::Info;
    std::string text;
};

class Agent {
public:
    struct Config {
        std::string apiKey;
        std::string model = kModel;
        std::string system;        // frozen for the conversation
        Json tools = Json::array();
        int maxRounds = 16;        // tool rounds per request
        int maxTokens = 64000;
    };
    // Runs one tool on the main thread: its result text; isError when it failed.
    using ToolRunner = std::function<std::string(const std::string& name, const Json& input, bool& isError)>;
    // Optional: the chat's line for a tool that succeeded (empty: its size).
    std::function<std::string(const std::string& name, const std::string& result)> toolSummary;
    // A tool changed something this request: if the request then stops or
    // fails, the rounds that landed stay in the conversation (the model must
    // remember what it changed), instead of the request being dropped whole.
    void markChanged() { changedThisRequest = true; }

    ~Agent() { stop(); join(); }

    // A new conversation: the history and its prefix (system, tools) start over.
    void reset(const Config& c) {
        stop(); join();
        config = c;
        messages = Json::array();
        std::lock_guard<std::mutex> lock(mutex);
        items.clear();
        requestUsage = Usage();
        sessionUsage = Usage();
        live.clear();
        progress.clear();
    }
    bool hasConversation() const { return !messages.empty(); }
    const Config& getConfig() const { return config; }

    // Sends a request: `shown` is what the chat shows, `content` what the
    // model receives (the request with its context).
    bool send(const std::string& shown, const std::string& content, const std::string& effortLevel) {
        if(busy()) return false;
        join();
        effort = effortLevel;
        snapshot = messages.size();
        messages.push_back({{"role", "user"}, {"content", Json::array({{{"type", "text"}, {"text", content}}})}});
        rounds = 0;
        changedThisRequest = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            items.push_back({ChatItem::Kind::User, shown});
            requestUsage = Usage();
        }
        launch();
        return true;
    }

    // Stops the request at once; what it said so far stays in the chat, not in the conversation.
    void stop() {
        if(request) request->cancel();
        stopRequested = true;
    }
    bool busy() const { return running.load() || finished.load() || awaitingTools; }

    // Main thread, every frame: a finished round either ends the request or
    // has its tools run and the next round started.
    void update(const ToolRunner& runTool) {
        if(roundOpen) { runRound(runTool); return; }   // a tool is still finishing
        if(!finished.load()) return;
        join();
        finished.store(false);
        auto reply = std::move(pendingReply);
        const auto result = pendingResult;
        {
            std::lock_guard<std::mutex> lock(mutex);
            const auto u = replyUsage(reply.usage, reply.model);
            if(result.error.empty() && !result.cancelled) { requestUsage.add(u); sessionUsage.add(u); }
            flushLive();
        }
        if(result.cancelled || stopRequested) {
            abandon(changedThisRequest ? "Stopped. What it changed so far stays (one undo step)." : "Stopped. (This request is not kept in the conversation.)", false);
            return;
        }
        if(!result.error.empty()) { abandon(result.error, true); return; }
        if(reply.stopReason == "refusal") {
            std::string category;
            if(reply.stopDetails.is_object() && reply.stopDetails.contains("category") && reply.stopDetails["category"].is_string())
                category = " (" + reply.stopDetails["category"].get<std::string>() + ")";
            abandon("The model declined this request" + category + ". Try rephrasing it.", true);
            return;
        }
        if(reply.stopReason == "max_tokens" || reply.stopReason == "model_context_window_exceeded") {
            abandon("The reply reached its length limit before finishing. Ask for less at once.", true);
            return;
        }
        messages.push_back({{"role", "assistant"}, {"content", reply.content()}});
        const auto calls = reply.toolCalls();
        if(reply.stopReason != "tool_use" || calls.empty()) {
            std::lock_guard<std::mutex> lock(mutex);
            items.push_back({ChatItem::Kind::Info, costLine()});
            return;
        }
        // Tools: run in order on this thread; all results go back in one user message.
        awaitingTools = true;
        round.clear();
        for(const auto& call : calls) round.push_back({call, "", false, false, nullptr});
        roundNext = 0;
        roundOpen = true;
        runRound(runTool);
    }

    // A tool whose result comes a frame or more later (a node the app makes at
    // its next update, a render): called by the tool while it runs. `poll` is
    // asked every frame until it returns true with the result; the tools after
    // it in the round wait for it. The poll owns its timeout.
    using Poll = std::function<bool(std::string& text, bool& isError)>;
    void defer(Poll poll) { deferred = std::move(poll); }

private:
    struct RoundCall { ToolCall call; std::string text; bool isError = false, done = false; Poll poll; };
    std::vector<RoundCall> round;
    size_t roundNext = 0;
    bool roundOpen = false;
    Poll deferred;

    void runRound(const ToolRunner& runTool) {
        if(stopRequested) { roundOpen = false; round.clear(); abandon(changedThisRequest ? "Stopped. What it changed so far stays." : "Stopped. (This request is not kept in the conversation.)", false); return; }
        while(roundNext < round.size()) {
            auto& item = round[roundNext];
            if(item.poll) {
                if(!item.poll(item.text, item.isError)) return;   // not yet: next frame
                item.poll = nullptr;
            } else if(!item.call.valid) {
                item.text = Json({{"INVALID_JSON", item.call.raw}}).dump();
                item.isError = true;
            } else {
                deferred = nullptr;
                try { item.text = runTool(item.call.name, item.call.input, item.isError); }
                catch(const std::exception& e) { item.text = std::string("Tool failed: ") + e.what(); item.isError = true; }
                if(deferred) {
                    item.poll = std::move(deferred);
                    deferred = nullptr;
                    std::lock_guard<std::mutex> lock(mutex);
                    progress = "waiting: " + item.call.name;
                    return;
                }
            }
            {
                std::lock_guard<std::mutex> lock(mutex);
                progress.clear();
                const std::string summary = !item.isError && toolSummary ? toolSummary(item.call.name, item.text) : std::string();
                items.push_back({ChatItem::Kind::Tool, item.call.name + "(" + compactInput(item.call.input).substr(0, 140) + ")" +
                                 (item.isError ? " refused: " + item.text.substr(0, 200)
                                               : !summary.empty() ? " -> " + summary
                                               : " -> " + tokensText(static_cast<long long>(item.text.size() / 3.5)) + " tokens")});
            }
            item.done = true;
            ++roundNext;
        }
        Json results = Json::array();
        for(const auto& item : round) {
            Json block = {{"type", "tool_result"}, {"tool_use_id", item.call.id}, {"content", item.text}};
            if(item.isError) block["is_error"] = true;
            results.push_back(block);
        }
        round.clear();
        roundOpen = false;
        ++rounds;
        if(rounds >= config.maxRounds)
            results.push_back({{"type", "text"}, {"text", "(Tool budget for this request is used up: answer now with what you have.)"}});
        messages.push_back({{"role", "user"}, {"content", results}});
        awaitingTools = false;
        if(rounds > config.maxRounds) { abandon("Stopped after " + std::to_string(rounds) + " tool rounds.", true); return; }
        launch();
    }

public:
    // For the panel (copies, under the lock).
    std::vector<ChatItem> chat() const { std::lock_guard<std::mutex> lock(mutex); return items; }
    std::string liveText() const { std::lock_guard<std::mutex> lock(mutex); return live; }
    std::string liveProgress() const { std::lock_guard<std::mutex> lock(mutex); return progress; }
    Usage requestCost() const { std::lock_guard<std::mutex> lock(mutex); return requestUsage; }
    Usage sessionCost() const { std::lock_guard<std::mutex> lock(mutex); return sessionUsage; }
    const Json& history() const { return messages; }
    // The body of the next request (for tests and the token count).
    Json requestBody() const { return body(); }
    static std::vector<std::string> betas() {
        return {"server-side-fallback-2026-07-01", "thinking-display-updates-2026-08-18"};
    }

private:
    Config config;
    Json messages = Json::array();
    size_t snapshot = 0;
    int rounds = 0;
    std::string effort = "high";
    bool awaitingTools = false;
    bool stopRequested = false;
    bool changedThisRequest = false;

    std::thread worker;
    std::shared_ptr<ofxOceanodeAnthropic::Request> request;
    std::atomic<bool> running { false }, finished { false };
    MessageBuilder pendingReply;
    ofxOceanodeAnthropic::StreamResult pendingResult;

    mutable std::mutex mutex;
    std::vector<ChatItem> items;
    std::string live, progress;
    Usage requestUsage, sessionUsage;

    Json body() const {
        Json system = Json::array();
        system.push_back({{"type", "text"}, {"text", config.system}, {"cache_control", {{"type", "ephemeral"}}}});
        return {
            {"model", config.model},
            {"max_tokens", config.maxTokens},
            {"stream", true},
            {"thinking", {{"type", "adaptive"}, {"display", "updates"}}},
            {"output_config", {{"effort", effort}}},
            {"fallbacks", "default"},
            // The conversation so far is cached too: the breakpoint moves to
            // its last block on every request, without touching the history.
            {"cache_control", {{"type", "ephemeral"}}},
            {"system", system},
            {"tools", config.tools},
            {"messages", messages}
        };
    }

    void launch() {
        join();
        stopRequested = false;
        request = std::make_shared<ofxOceanodeAnthropic::Request>();
        pendingReply = MessageBuilder();
        pendingResult = {};
        {
            std::lock_guard<std::mutex> lock(mutex);
            live.clear();
            progress.clear();
        }
        running.store(true);
        const auto requestBody = body();
        const auto key = config.apiKey;
        auto active = request;
        worker = std::thread([this, requestBody, key, active]() {
            MessageBuilder builder;
            builder.onText = [this](const std::string& delta) { std::lock_guard<std::mutex> lock(mutex); live += delta; };
            builder.onProgress = [this](const std::string& note) { std::lock_guard<std::mutex> lock(mutex); progress = note; };
            builder.onToolStart = [this](const std::string& name) {
                std::lock_guard<std::mutex> lock(mutex);
                flushLive();
                progress = "reading: " + name;
            };
            auto result = ofxOceanodeAnthropic::streamMessages(key, requestBody, betas(), *active,
                [&builder](const std::string& name, const Json& data) { builder.event(name, data); });
            pendingReply = std::move(builder);
            pendingResult = result;
            running.store(false);
            finished.store(true);
        });
    }
    void join() { if(worker.joinable()) worker.join(); }

    // (Under the lock.) What streamed so far becomes chat items.
    void flushLive() {
        if(!progress.empty() && progress.rfind("reading: ", 0) != 0 && progress.rfind("waiting: ", 0) != 0) items.push_back({ChatItem::Kind::Progress, progress});
        if(!live.empty()) items.push_back({ChatItem::Kind::Assistant, live});
        live.clear();
        progress.clear();
    }

    void abandon(const std::string& why, bool error) {
        if(changedThisRequest && messages.size() > snapshot + 1) {
            // Keep the rounds whose tools ran: up to the last message of tool
            // results (every tool_use there has its result), with a note.
            while(messages.size() > snapshot + 1 && messages.back().value("role", "") != "user") messages.erase(messages.end() - 1);
            auto& last = messages.back();
            if(last.contains("content") && last["content"].is_array())
                last["content"].push_back({{"type", "text"}, {"text", "(The request ended here: " + why + " What the tools above changed is still in the timeline.)"}});
        } else if(messages.size() > snapshot) messages.erase(messages.begin() + static_cast<long>(snapshot), messages.end());
        awaitingTools = false;
        std::lock_guard<std::mutex> lock(mutex);
        flushLive();
        items.push_back({error ? ChatItem::Kind::Error : ChatItem::Kind::Info, why});
        if(requestUsage.rounds > 0) items.push_back({ChatItem::Kind::Info, costLine()});
    }

    // (Under the lock.)
    std::string costLine() const {
        const auto& u = requestUsage;
        return "This request: " + dollarsText(u.dollars) + " (" + std::to_string(u.rounds) + " call" + (u.rounds == 1 ? "" : "s") +
               "; input " + tokensText(u.input) + ", cache read " + tokensText(u.cacheRead) + ", cache write " +
               tokensText(u.cacheWrite) + ", output " + tokensText(u.output) + "). Session " + dollarsText(sessionUsage.dollars) + ".";
    }

    static std::string compactInput(const Json& input) {
        std::string text;
        if(input.is_object())
            for(auto it = input.begin(); it != input.end(); ++it) {
                if(it.value().is_string() && it.value().get<std::string>().empty()) continue;
                text += (text.empty() ? "" : ", ") + (it.value().is_string() ? it.value().get<std::string>() : it.value().dump());
            }
        return text;
    }
};

}  // namespace ofxOceanodeTimelineAssistant
