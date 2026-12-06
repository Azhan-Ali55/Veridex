#include "barrel_manager.hpp"
#include "barrel_storage.hpp"
#include <fstream>
#include <stdexcept>
#include <utility>

using namespace std;

const BarrelPosting& PostingsView::operator[](size_t i) const {
    if (i >= size()) throw out_of_range("posting index");
    return owner_->postings[start_ + i];
}
uint32_t PostingsView::position(size_t i, size_t occurrence) const {
    const BarrelPosting& p = (*this)[i];
    if (occurrence >= p.tf) throw out_of_range("position index");
    // Builder has already rebased this offset into the barrel's array.
    return owner_->positions.at(static_cast<size_t>(p.positionOffset) + occurrence);
}
uint32_t PostingsView::bodyTF(size_t i) const {
    const BarrelPosting& p = (*this)[i];
    return p.tf - p.titleTF - p.abstractTF;
}

uint64_t BarrelManager::decodedBytes(const BarrelData& b) {
    return sizeof(BarrelData)
        + uint64_t(b.wordStart.capacity()) * sizeof(uint32_t)
        + uint64_t(b.postings.capacity()) * sizeof(BarrelPosting)
        + uint64_t(b.positions.capacity()) * sizeof(uint32_t);
}

bool BarrelManager::open(const string& dir, size_t limit, string& error) {
    error.clear();
    if (queryActive_) { error = "Cannot reopen during a query"; return false; }
    for (const auto& item : cache_) {
        if (item.second.data.use_count() > 1) {
            error = "Cannot reopen while posting views are alive";
            return false;
        }
    }
    if (limit == 0) { error = "Cache limit must be positive"; return false; }
    Manifest next;
    if (!loadManifest(dir + "/manifest.bin", next, error)) return false;
    // Storage already validates contiguous sorted ranges and 32-bit counts.
    // Verify the manifest sizes also agree with the existing v1 format.
    for (const auto& e : next.barrels) {
        const uint64_t words = uint64_t(e.lastWordID) - e.firstWordID + 1;
        const uint64_t expected = 32 + 4 * (words + 1)
            + 20 * e.postingCount + 4 * e.positionCount;
        if (e.fileBytes != expected) {
            error = "Manifest has inconsistent byte count: " + e.file;
            return false;
        }
    }
    cache_.clear();
    lru_.clear();
    cacheBytes_ = 0;
    manifest_ = move(next);
    dir_ = dir;
    limit_ = limit;
    stats_ = LoadStats();
    opened_ = true;
    return true;
}

size_t BarrelManager::findBarrel(int64_t wordID) const {
    const size_t n = barrelCount();
    if (wordID < 0 || uint64_t(wordID) >= manifest_.totalWords) return n;
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        const auto& entry = manifest_.barrels[mid];
        if (uint64_t(wordID) < entry.firstWordID) hi = mid;
        else if (uint64_t(wordID) > entry.lastWordID) lo = mid + 1;
        else return mid;
    }
    return n;
}

void BarrelManager::touch(CacheEntry& entry) {
    lru_.splice(lru_.begin(), lru_, entry.recent);
    entry.recent = lru_.begin();
    if (queryActive_) entry.pinned = true;
}

bool BarrelManager::makeRoom(size_t bytes, string& error) {
    if (bytes > limit_) { error = "Barrel exceeds decoded cache budget"; return false; }
    while (cacheBytes_ > limit_ - bytes) {
        // Scan backwards, skipping query pins and externally held views.
        auto it = lru_.end();
        bool removed = false;
        while (it != lru_.begin()) {
            --it;
            auto found = cache_.find(*it);
            CacheEntry& e = found->second;
            if (e.pinned || e.data.use_count() > 1) continue;
            cacheBytes_ -= e.bytes;
            cache_.erase(found);
            lru_.erase(it);
            ++stats_.evictions;
            removed = true;
            break;
        }
        if (!removed) {
            error = "Cache budget exhausted by pinned barrels or live views";
            return false;
        }
    }
    return true;
}

bool BarrelManager::beginQuery(string& error) {
    error.clear();
    if (!opened_) { error = "Manager is not open"; return false; }
    if (queryActive_) { error = "Nested queries are not supported"; return false; }
    queryActive_ = true;
    return true;
}
void BarrelManager::endQuery() {
    for (auto& item : cache_) item.second.pinned = false;
    queryActive_ = false;
}

PostingsView BarrelManager::getPostings(int64_t wordID, string& error) {
    error.clear();
    if (!opened_) { error = "Manager is not open"; return {}; }
    const size_t id = findBarrel(wordID);
    if (id == barrelCount()) return {}; // Unknown ID, not a storage failure.
    auto found = cache_.find(id);
    if (found != cache_.end()) {
        ++stats_.cacheHits;
        touch(found->second);
    } else {
        ++stats_.cacheMisses;
        const ManifestEntry& e = manifest_.barrels[id];
        const uint64_t words = uint64_t(e.lastWordID) - e.firstWordID + 1;
        const uint64_t minimum = sizeof(BarrelData)
            + (words + 1) * sizeof(uint32_t)
            + e.postingCount * sizeof(BarrelPosting)
            + e.positionCount * sizeof(uint32_t);
        if (minimum > limit_) { error = "Barrel exceeds decoded cache budget: " + e.file; return {}; }
        const string path = dir_ + "/" + e.file;
        // Check disk size before the current storage loader allocates its raw buffer.
        {
            ifstream file(path.c_str(), ios::binary | ios::ate);
            const streamoff actual = file.tellg();
            if (!file || actual < 0 || uint64_t(actual) != e.fileBytes) {
                error = "Missing barrel or wrong file size: " + path;
                return {};
            }
        }
        if (!makeRoom(static_cast<size_t>(minimum), error)) return {};
        auto b = make_shared<BarrelData>();
        if (!loadBarrel(path, e, *b, error)) return {};
        // The existing builder assigns barrelID in manifest order, starting at zero.
        if (b->barrelID != id) { error = "Barrel ID disagrees with manifest order: " + path; return {}; }
        for (const auto& posting : b->postings) {
            if (posting.docID >= manifest_.docCount) {
                error = "Posting document ID out of range: " + path;
                return {};
            }
        }
        ++stats_.barrelsLoaded;
        stats_.bytesLoaded += e.fileBytes;
        const uint64_t bytes = decodedBytes(*b);
        if (bytes > limit_) { error = "Decoded barrel exceeds cache budget"; return {}; }
        if (!makeRoom(static_cast<size_t>(bytes), error)) return {};
        lru_.push_front(id);
        try {
            found = cache_.emplace(id, CacheEntry{b, static_cast<size_t>(bytes),
                lru_.begin(), queryActive_}).first;
        } catch (...) {
            lru_.pop_front();
            throw;
        }
        cacheBytes_ += static_cast<size_t>(bytes);
    }
    const auto& b = found->second.data;
    const size_t local = static_cast<size_t>(wordID - b->firstWordID);
    return PostingsView(b, b->wordStart[local], b->wordStart[local + 1]);
}
