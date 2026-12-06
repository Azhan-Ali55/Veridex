#ifndef BARREL_MANAGER_HPP
#define BARREL_MANAGER_HPP

#include "barrel_types.hpp"
#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>

using namespace std;

struct LoadStats {
    uint64_t barrelsLoaded = 0;
    uint64_t cacheHits = 0;
    uint64_t cacheMisses = 0;
    uint64_t bytesLoaded = 0; // successful barrel file bytes, not RAM
    uint64_t evictions = 0;
};

// Owns the lifetime of a barrel, but does not copy postings or positions.
// Keep this view alive while using references returned by operator[].
class PostingsView {
public:
    PostingsView() = default;
    PostingsView(const PostingsView&) = default;
    PostingsView& operator=(const PostingsView&) = default;
    PostingsView(PostingsView&& other) noexcept
        : owner_(move(other.owner_)), start_(other.start_), end_(other.end_) {
        other.start_ = other.end_ = 0;
    }
    PostingsView& operator=(PostingsView&& other) noexcept {
        if (this != &other) {
            owner_ = move(other.owner_);
            start_ = other.start_; end_ = other.end_;
            other.start_ = other.end_ = 0;
        }
        return *this;
    }
    size_t size() const { return end_ - start_; }
    size_t documentFrequency() const { return size(); }
    bool empty() const { return size() == 0; }
    const BarrelPosting& operator[](size_t i) const;
    uint32_t position(size_t postingIndex, size_t occurrence) const;
    uint32_t bodyTF(size_t postingIndex) const;
private:
    friend class BarrelManager;
    PostingsView(shared_ptr<const BarrelData> owner, size_t start, size_t end)
        : owner_(move(owner)), start_(start), end_(end) {}
    shared_ptr<const BarrelData> owner_;
    size_t start_ = 0;
    size_t end_ = 0;
};

// Single-threaded manager. The budget covers decoded BarrelData and vector
// capacities, not the manifest, container overhead or temporary I/O buffers.
class BarrelManager {
public:
    BarrelManager() = default;
    BarrelManager(const BarrelManager&) = delete;
    BarrelManager& operator=(const BarrelManager&) = delete;
    bool open(const string& dir, size_t cacheLimitBytes, string& error);
    PostingsView getPostings(int64_t wordID, string& error);
    bool beginQuery(string& error);
    void endQuery();
    const LoadStats& stats() const { return stats_; }
    void resetStats() { stats_ = LoadStats(); }
    size_t cacheBytes() const { return cacheBytes_; }
    size_t cacheLimitBytes() const { return limit_; }
    size_t cachedBarrelCount() const { return cache_.size(); }
    size_t barrelCount() const { return manifest_.barrels.size(); }
    uint32_t totalWords() const { return manifest_.totalWords; }
    uint32_t documentCount() const { return manifest_.docCount; }
    // Manifest index, or barrelCount() when not found. No disk access.
    size_t findBarrel(int64_t wordID) const;
    bool isCached(size_t barrelID) const { return cache_.count(barrelID) != 0; }
    static uint64_t decodedBytes(const BarrelData& barrel);
private:
    struct CacheEntry {
        shared_ptr<const BarrelData> data;
        size_t bytes;
        list<size_t>::iterator recent;
        bool pinned;
    };
    bool makeRoom(size_t bytes, string& error);
    void touch(CacheEntry& entry);
    string dir_;
    Manifest manifest_;
    bool opened_ = false;
    bool queryActive_ = false;
    size_t limit_ = 0;
    size_t cacheBytes_ = 0;
    LoadStats stats_;
    list<size_t> lru_; // front = most recent
    unordered_map<size_t, CacheEntry> cache_;
};

// Scope-based query pinning; releases pins on return or exception.
class BarrelQueryGuard {
public:
    explicit BarrelQueryGuard(BarrelManager& manager, string& error)
        : manager_(manager), active_(manager.beginQuery(error)) {}
    ~BarrelQueryGuard() { if (active_) manager_.endQuery(); }
    bool active() const { return active_; }
    BarrelQueryGuard(const BarrelQueryGuard&) = delete;
    BarrelQueryGuard& operator=(const BarrelQueryGuard&) = delete;
private:
    BarrelManager& manager_;
    bool active_;
};
#endif
