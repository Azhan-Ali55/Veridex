#include "mapped_index.hpp"
#include "barrel_storage.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <sstream>

#if defined(__unix__) || defined(__APPLE__)
#define VERIDEX_MMAP 1
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

using namespace std;

namespace {
const char kBarrelMagic[] = "BARREL01";  // must match barrel_storage.cpp
const uint32_t kFormatVersion = 1;
const uint64_t kHeaderBytes = 32;

string num(uint64_t n) {
    ostringstream s;
    s << n;
    return s.str();
}

bool littleEndian() {
    const uint32_t probe = 1;
    unsigned char first;
    memcpy(&first, &probe, 1);
    return first == 1;
}
}  // namespace

// One barrel file, mapped read-only. The layout is documented in DESIGN.md:
// header (32 bytes) | wordStart[wordCount+1] | postings (5 x uint32) | positions.
class MappedBarrel {
public:
    MappedBarrel() : base_(0), size_(0), words_(0), postings_(0), positions_(0),
                     wordCount_(0), postingCount_(0), positionCount_(0), first_(0) {}

    ~MappedBarrel() {
#ifdef VERIDEX_MMAP
        if (base_) munmap(const_cast<unsigned char*>(base_), static_cast<size_t>(size_));
#else
        delete[] base_;
#endif
    }

    // Maps the file and checks it against the manifest entry. This is the cheap
    // part of loadBarrel()'s validation: header, exact size, and the two ends of
    // the word directory. The full per-posting validation is done offline by the
    // barrel tests; the accessors below stay bounds-safe regardless.
    bool open(const string& path, const ManifestEntry& e, uint32_t expectedID, string& error) {
#ifdef VERIDEX_MMAP
        const int fd = ::open(path.c_str(), O_RDONLY);
        if (fd < 0) { error = "Missing barrel or wrong file size: " + path; return false; }
        struct stat st;
        if (fstat(fd, &st) != 0 || st.st_size < static_cast<off_t>(kHeaderBytes)) {
            ::close(fd);
            error = "Missing barrel or wrong file size: " + path;
            return false;
        }
        size_ = static_cast<uint64_t>(st.st_size);
        void* p = mmap(0, static_cast<size_t>(size_), PROT_READ, MAP_SHARED, fd, 0);
        ::close(fd);
        if (p == MAP_FAILED) { error = "Cannot map barrel: " + path; return false; }
        base_ = static_cast<const unsigned char*>(p);
#else
        ifstream in(path.c_str(), ios::binary | ios::ate);
        if (!in) { error = "Missing barrel or wrong file size: " + path; return false; }
        size_ = static_cast<uint64_t>(in.tellg());
        if (size_ < kHeaderBytes) { error = "Barrel too small: " + path; return false; }
        in.seekg(0);
        unsigned char* buffer = new unsigned char[static_cast<size_t>(size_)];
        in.read(reinterpret_cast<char*>(buffer), static_cast<streamsize>(size_));
        base_ = buffer;
#endif
        if (memcmp(base_, kBarrelMagic, 8) != 0) { error = path + ": wrong magic number"; return false; }
        const uint32_t* h = reinterpret_cast<const uint32_t*>(base_ + 8);
        const uint32_t version = h[0], barrelID = h[1];
        first_ = h[2];
        wordCount_ = h[3];
        postingCount_ = h[4];
        positionCount_ = h[5];
        if (version != kFormatVersion) { error = path + ": unsupported version " + num(version); return false; }
        if (barrelID != expectedID) { error = "Barrel ID disagrees with manifest order: " + path; return false; }
        const uint64_t expected = kHeaderBytes + 4ull * (uint64_t(wordCount_) + 1)
                                + 20ull * postingCount_ + 4ull * positionCount_;
        if (wordCount_ == 0 || expected != size_ || e.fileBytes != size_) {
            error = path + ": header or size disagrees with the manifest";
            return false;
        }
        if (e.firstWordID != first_ || uint64_t(e.lastWordID) != uint64_t(first_) + wordCount_ - 1 ||
            e.postingCount != postingCount_ || e.positionCount != positionCount_) {
            error = path + ": contents disagree with the manifest";
            return false;
        }
        words_ = reinterpret_cast<const uint32_t*>(base_ + kHeaderBytes);
        postings_ = reinterpret_cast<const BarrelPosting*>(words_ + wordCount_ + 1);
        positions_ = reinterpret_cast<const uint32_t*>(postings_ + postingCount_);
        if (words_[0] != 0 || words_[wordCount_] != postingCount_) {
            error = path + ": damaged word directory";
            return false;
        }
        return true;
    }

    uint64_t size() const { return size_; }
    uint32_t first() const { return first_; }
    uint32_t wordCount() const { return wordCount_; }
    uint32_t start(uint32_t local) const { return words_[local]; }
    const BarrelPosting* postings() const { return postings_; }
    const uint32_t* positions() const { return positions_; }
    uint64_t positionCount() const { return positionCount_; }
    uint32_t postingCount() const { return postingCount_; }

private:
    const unsigned char* base_;
    uint64_t size_;
    const uint32_t* words_;
    const BarrelPosting* postings_;
    const uint32_t* positions_;
    uint32_t wordCount_, postingCount_;
    uint64_t positionCount_;
    uint32_t first_;
};

size_t MappedPostings::lowerBound(uint32_t target, size_t from) const {
    if (from >= count_ || postings_[from].docID >= target) return from < count_ ? from : count_;
    // Gallop: double the step until we pass the target, then binary search.
    size_t lo = from, step = 1, hi = from + 1;
    while (hi < count_ && postings_[hi].docID < target) {
        lo = hi;
        step <<= 1;
        hi = (count_ - hi > step) ? hi + step : count_;
    }
    // postings_[lo].docID < target, and either hi == count_ or postings_[hi].docID >= target.
    ++lo;
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        if (postings_[mid].docID < target) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

MappedIndex::MappedIndex() : limit_(0), mappedBytes_(0), misses_(0), hits_(0), evictions_(0) {}
MappedIndex::~MappedIndex() {}

bool MappedIndex::open(const string& dir, uint64_t maxMappedBytes, string& error) {
    error.clear();
    if (!littleEndian()) { error = "Barrel files are little-endian; this platform is not"; return false; }
    if (maxMappedBytes == 0) { error = "Cache limit must be positive"; return false; }
    Manifest next;
    if (!loadManifest(dir + "/manifest.bin", next, error)) return false;
    lock_guard<mutex> lock(mutex_);
    cache_.clear();
    lru_.clear();
    mappedBytes_ = 0;
    manifest_ = next;
    dir_ = dir;
    limit_ = maxMappedBytes;
    misses_ = hits_ = evictions_ = 0;
    return true;
}

size_t MappedIndex::findBarrel(int64_t wordID) const {
    const size_t n = manifest_.barrels.size();
    if (wordID < 0 || uint64_t(wordID) >= manifest_.totalWords) return n;
    size_t lo = 0, hi = n;
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        const ManifestEntry& e = manifest_.barrels[mid];
        if (uint64_t(wordID) < e.firstWordID) hi = mid;
        else if (uint64_t(wordID) > e.lastWordID) lo = mid + 1;
        else return mid;
    }
    return n;
}

shared_ptr<const MappedBarrel> MappedIndex::acquire(size_t id, string& error) {
    {
        lock_guard<mutex> lock(mutex_);
        unordered_map<size_t, Entry>::iterator it = cache_.find(id);
        if (it != cache_.end()) {
            lru_.splice(lru_.begin(), lru_, it->second.recent);
            ++hits_;
            return it->second.barrel;
        }
    }
    // Map outside the lock so other queries are not held up by a cold read.
    shared_ptr<MappedBarrel> fresh = make_shared<MappedBarrel>();
    const ManifestEntry& e = manifest_.barrels[id];
    if (!fresh->open(dir_ + "/" + e.file, e, static_cast<uint32_t>(id), error)) return shared_ptr<const MappedBarrel>();

    lock_guard<mutex> lock(mutex_);
    unordered_map<size_t, Entry>::iterator it = cache_.find(id);
    if (it != cache_.end()) {  // another thread mapped it first
        lru_.splice(lru_.begin(), lru_, it->second.recent);
        ++hits_;
        return it->second.barrel;
    }
    ++misses_;
    while (!lru_.empty() && mappedBytes_ + fresh->size() > limit_) {
        const size_t victim = lru_.back();
        lru_.pop_back();
        unordered_map<size_t, Entry>::iterator v = cache_.find(victim);
        mappedBytes_ -= v->second.barrel->size();
        cache_.erase(v);  // unmapped now, or when the last view using it is destroyed
        ++evictions_;
    }
    lru_.push_front(id);
    Entry entry;
    entry.barrel = fresh;
    entry.recent = lru_.begin();
    cache_.insert(make_pair(id, entry));
    mappedBytes_ += fresh->size();
    return fresh;
}

MappedPostings MappedIndex::getPostings(int64_t wordID, string& error) {
    error.clear();
    const size_t id = findBarrel(wordID);
    if (id == manifest_.barrels.size()) return MappedPostings();
    shared_ptr<const MappedBarrel> b = acquire(id, error);
    if (!b) return MappedPostings();
    const uint32_t local = static_cast<uint32_t>(wordID - b->first());
    const uint32_t s = b->start(local), t = b->start(local + 1);
    if (s > t || t > b->postingCount()) { error = "Damaged word directory in " + manifest_.barrels[id].file; return MappedPostings(); }
    MappedPostings view;
    view.owner_ = b;
    view.postings_ = b->postings() + s;
    view.count_ = t - s;
    view.positions_ = b->positions();
    view.positionCount_ = b->positionCount();
    return view;
}

bool MappedIndex::documentFrequencies(vector<uint32_t>& df, string& error) {
    error.clear();
    df.assign(manifest_.totalWords, 0);
    for (size_t id = 0; id < manifest_.barrels.size(); ++id) {
        MappedBarrel b;  // temporary: not entered into the cache
        const ManifestEntry& e = manifest_.barrels[id];
        if (!b.open(dir_ + "/" + e.file, e, static_cast<uint32_t>(id), error)) return false;
        for (uint32_t w = 0; w < b.wordCount(); ++w)
            df[b.first() + w] = b.start(w + 1) - b.start(w);
    }
    return true;
}

uint64_t MappedIndex::totalBytes() const {
    uint64_t total = 0;
    for (size_t i = 0; i < manifest_.barrels.size(); ++i) total += manifest_.barrels[i].fileBytes;
    return total;
}

size_t MappedIndex::mappedBarrels() const {
    lock_guard<mutex> lock(mutex_);
    return cache_.size();
}

MappedStats MappedIndex::stats() const {
    MappedStats s;
    s.barrelsMapped = misses_;
    s.cacheHits = hits_;
    s.evictions = evictions_;
    return s;
}
