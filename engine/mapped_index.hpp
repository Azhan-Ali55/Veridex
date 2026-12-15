#ifndef MAPPED_INDEX_HPP
#define MAPPED_INDEX_HPP

// Query-time access to the barrel files.
//
// BarrelManager (barrel_manager.hpp) decodes a whole barrel (about 32 MB) into
// vectors before it can return a single posting list. A query for one word
// therefore reads and copies tens of megabytes. MappedIndex keeps the same
// on-disk format, manifest and LRU idea, but memory-maps each barrel and hands
// out pointers into the mapping, so only the pages that hold the requested
// posting lists (and, for multi-word queries, the positions of documents that
// survive the intersection) are ever read from disk.
//
// Thread safety: all public methods may be called from several threads.
// A MappedPostings view keeps its barrel mapped until it is destroyed.

#include "barrel_types.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

class MappedBarrel;  // owns one mapped barrel file

// Read-only view of one word's posting list. Cheap to copy.
class MappedPostings {
public:
    MappedPostings() : postings_(0), count_(0), positions_(0), positionCount_(0) {}

    std::size_t size() const { return count_; }
    bool empty() const { return count_ == 0; }

    const BarrelPosting& operator[](std::size_t i) const { return postings_[i]; }
    std::uint32_t bodyTF(std::size_t i) const {
        return postings_[i].tf - postings_[i].titleTF - postings_[i].abstractTF;
    }

    // Positions of posting i (postings_[i].tf values), or NULL if the stored
    // offset would run past the barrel (damaged file); never reads out of bounds.
    const std::uint32_t* positions(std::size_t i) const {
        const BarrelPosting& p = postings_[i];
        if (static_cast<std::uint64_t>(p.positionOffset) + p.tf > positionCount_) return 0;
        return positions_ + p.positionOffset;
    }

    // First index >= from whose docID is >= target (count_ if none).
    // Galloping search: cost is O(log distance), so intersecting a short list
    // with a long one does not scan the long one.
    std::size_t lowerBound(std::uint32_t target, std::size_t from) const;

private:
    friend class MappedIndex;
    std::shared_ptr<const MappedBarrel> owner_;
    const BarrelPosting* postings_;
    std::size_t count_;
    const std::uint32_t* positions_;
    std::uint64_t positionCount_;
};

struct MappedStats {
    std::uint64_t barrelsMapped = 0;   // cache misses (a barrel had to be mapped)
    std::uint64_t cacheHits = 0;
    std::uint64_t evictions = 0;
};

class MappedIndex {
public:
    MappedIndex();
    ~MappedIndex();
    MappedIndex(const MappedIndex&) = delete;
    MappedIndex& operator=(const MappedIndex&) = delete;

    // Reads manifest.bin only. maxMappedBytes bounds the total size of barrel
    // files kept mapped at once (least recently used barrels are unmapped).
    bool open(const std::string& dir, std::uint64_t maxMappedBytes, std::string& error);

    // Posting list of a word. Empty with error empty: unknown or out-of-range word.
    // Empty with error set: the barrel is missing or damaged.
    MappedPostings getPostings(std::int64_t wordID, std::string& error);

    // Document frequency of every word, read from the barrel directories
    // without going through the cache (used once at start-up).
    bool documentFrequencies(std::vector<std::uint32_t>& df, std::string& error);

    std::size_t barrelCount() const { return manifest_.barrels.size(); }
    std::uint32_t totalWords() const { return manifest_.totalWords; }
    std::uint32_t documentCount() const { return manifest_.docCount; }
    std::uint64_t totalBytes() const;
    std::size_t mappedBarrels() const;
    MappedStats stats() const;

private:
    std::size_t findBarrel(std::int64_t wordID) const;
    std::shared_ptr<const MappedBarrel> acquire(std::size_t id, std::string& error);

    struct Entry {
        std::shared_ptr<const MappedBarrel> barrel;
        std::list<std::size_t>::iterator recent;
    };

    std::string dir_;
    Manifest manifest_;
    std::uint64_t limit_;
    std::uint64_t mappedBytes_;
    mutable std::mutex mutex_;
    std::list<std::size_t> lru_;  // front = most recent
    std::unordered_map<std::size_t, Entry> cache_;
    std::atomic<std::uint64_t> misses_, hits_, evictions_;
};

#endif
