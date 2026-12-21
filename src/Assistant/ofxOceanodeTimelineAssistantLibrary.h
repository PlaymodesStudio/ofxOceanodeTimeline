//
//  ofxOceanodeTimelineAssistantLibrary.h
//  ofxOceanodeTimeline
//
//  The sound files the assistant can search (list_library kind "samples"):
//  the provider's sample roots, scanned once in the background, best root
//  first, each file once (a root inside another keeps its files). Header only.
//

#pragma once

#include <algorithm>
#include <atomic>
#include <cctype>
#include <filesystem>
#include <thread>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace ofxOceanodeTimelineAssistant {

class LibraryIndex {
public:
    struct Root { std::string path, label; int rank = 0; };
    struct Entry { std::string label, relative, absolute; int rank = 0; };

    // Starts the scan (once; again when the roots change).
    void scan(const std::vector<Root>& roots) {
        std::lock_guard<std::mutex> lock(mutex);
        if(started && roots.size() == scannedRoots && !roots.empty()) return;
        started = true;
        scannedRoots = roots.size();
        ready = false;
        auto state = shared;
        // Detached: a quit never waits for a big library to be walked.
        std::thread([roots, state]() {
            std::vector<Root> sorted = roots;
            std::stable_sort(sorted.begin(), sorted.end(), [](const Root& a, const Root& b) { return a.rank < b.rank; });
            std::vector<Entry> entries;
            std::vector<std::string> seen;
            for(const auto& root : sorted) {
                std::error_code error;
                const std::filesystem::path base(root.path);
                if(!std::filesystem::is_directory(base, error)) continue;
                for(std::filesystem::recursive_directory_iterator it(base, std::filesystem::directory_options::skip_permission_denied, error), end;
                    !error && it != end; it.increment(error)) {
                    if(entries.size() >= 300000) break;
                    if(!it->is_regular_file(error)) continue;
                    auto ext = it->path().extension().string();
                    for(auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                    if(ext != ".wav" && ext != ".aif" && ext != ".aiff" && ext != ".flac" && ext != ".mp3" && ext != ".ogg") continue;
                    entries.push_back({root.label, std::filesystem::relative(it->path(), base, error).string(), it->path().string(), root.rank});
                }
            }
            // Each file once, under its best root.
            std::vector<Entry> unique;
            std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
                return a.absolute != b.absolute ? a.absolute < b.absolute : a.rank < b.rank;
            });
            for(auto& e : entries) if(unique.empty() || unique.back().absolute != e.absolute) unique.push_back(std::move(e));
            std::stable_sort(unique.begin(), unique.end(), [](const Entry& a, const Entry& b) { return a.rank < b.rank; });
            std::lock_guard<std::mutex> lock(state->mutex);
            state->entries = std::move(unique);
            state->ready = true;
        }).detach();
    }
    bool isReady() const { std::lock_guard<std::mutex> lock(shared->mutex); return shared->ready; }
    size_t size() const { std::lock_guard<std::mutex> lock(shared->mutex); return shared->entries.size(); }

    // Files whose path holds every word of `query` (any case), best root
    // first, then shorter paths. Up to `limit`.
    std::vector<Entry> search(const std::string& query, size_t limit, size_t& total) const {
        std::vector<std::string> words;
        std::string word;
        for(char c : query + " ") {
            if(std::isspace(static_cast<unsigned char>(c))) { if(!word.empty()) words.push_back(word); word.clear(); }
            else word += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        std::vector<Entry> found;
        std::lock_guard<std::mutex> lock(shared->mutex);
        total = 0;
        for(const auto& entry : shared->entries) {
            std::string path = entry.relative;
            for(auto& c : path) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if(!std::all_of(words.begin(), words.end(), [&](const std::string& w) { return path.find(w) != std::string::npos; })) continue;
            ++total;
            found.push_back(entry);
        }
        std::stable_sort(found.begin(), found.end(), [](const Entry& a, const Entry& b) {
            return a.rank != b.rank ? a.rank < b.rank : a.relative.size() < b.relative.size();
        });
        if(found.size() > limit) found.resize(limit);
        return found;
    }

private:
    struct Shared { mutable std::mutex mutex; std::vector<Entry> entries; bool ready = false; };
    std::shared_ptr<Shared> shared = std::make_shared<Shared>();
    std::mutex mutex;
    bool started = false, ready = false;
    size_t scannedRoots = 0;
};

}  // namespace ofxOceanodeTimelineAssistant
