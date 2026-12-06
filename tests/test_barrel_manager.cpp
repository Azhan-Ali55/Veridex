#include "barrel_manager.hpp"
#include "barrel_storage.hpp"
#include "inverted_index.hpp"
#include <iostream>
#include <stdexcept>
#include <string>

using namespace std;

static int checks = 0;
#define CHECK(expr) do { ++checks; if (!(expr)) { \
    cerr << "FAIL line " << __LINE__ << ": " << #expr << '\n'; return 1; } } while (false)

// Optional real-index verification. This is a separate test, not search startup.
static int verifyReal(const string& dir, const string& indexPath) {
    InvertedIndex original;
    CHECK(original.load(indexPath));
    BarrelManager manager;
    string error;
    CHECK(manager.open(dir, 256u * 1024u * 1024u, error));
    CHECK(manager.stats().barrelsLoaded == 0);
    CHECK(manager.totalWords() == original.size());
    CHECK(manager.documentCount() == original.documentCount());
    uint64_t postings = 0, positions = 0;
    for (size_t w = 0; w < original.size(); ++w) {
        const auto& list = original.get(static_cast<uint32_t>(w));
        auto view = manager.getPostings(w, error);
        CHECK(error.empty());
        CHECK(view.size() == list.postings.size());
        for (size_t i = 0; i < view.size(); ++i) {
            const auto& a = view[i]; const auto& b = list.postings[i];
            CHECK(a.docID == b.docID && a.tf == b.tf && a.titleTF == b.titleTF && a.abstractTF == b.abstractTF);
            CHECK(view.bodyTF(i) == b.bodyTF());
            ++postings;
            for (size_t j = 0; j < a.tf; ++j) {
                CHECK(view.position(i, j) == list.positions.at(b.positionOffset + j));
                ++positions;
            }
        }
        CHECK(manager.cacheBytes() <= manager.cacheLimitBytes());
    }
    CHECK(manager.stats().barrelsLoaded == manager.barrelCount());
    cout << "Real equivalence: " << original.size() << " words, " << postings
              << " postings, " << positions << " positions, " << manager.stats().barrelsLoaded << " barrel loads\n";
    return 0;
}

int main(int argc, char** argv) {
    if (argc < 2 || argc > 3) {
        cerr << "Usage: " << argv[0] << " <sample_barrel_dir> [original_inverted_index.bin]\n"
                  << "With an index argument, first run real-index equivalence instead of synthetic tests.\n";
        return 1;
    }
    if (argc == 3 && string(argv[2]) == "--expect-load-error") {
        BarrelManager manager;
        string error;
        CHECK(manager.open(argv[1], 4096, error));
        CHECK(manager.stats().barrelsLoaded == 0);
        CHECK(manager.getPostings(0, error).empty() && !error.empty());
        cout << "Expected load error: " << error << '\n';
        CHECK(manager.cachedBarrelCount() == 0 && manager.cacheBytes() == 0);
        CHECK(manager.stats().barrelsLoaded == 0 && manager.stats().cacheMisses == 1);
        // An unrelated valid barrel remains searchable.
        CHECK(manager.getPostings(6, error).size() == 4 && error.empty());
        cout << "PASS: " << checks << " failure-isolation checks\n";
        return 0;
    }
    if (argc == 3) {
        int status = verifyReal(argv[1], argv[2]);
        if (!status) cout << "PASS: " << checks << " checks\n";
        return status;
    }
    const string dir = argv[1];
    string error;
    const size_t roomy = 4096;
    BarrelManager m;
    CHECK(m.getPostings(0, error).empty() && !error.empty());
    CHECK(m.open(dir, roomy, error));
    CHECK(m.stats().barrelsLoaded == 0 && m.cacheBytes() == 0);
    CHECK(m.barrelCount() == 3 && m.totalWords() == 8 && m.documentCount() == 5);
    CHECK(m.findBarrel(0) == 0 && m.findBarrel(2) == 0 && m.findBarrel(3) == 1);
    CHECK(m.findBarrel(4) == 1 && m.findBarrel(5) == 2 && m.findBarrel(7) == 2);
    CHECK(m.findBarrel(-1) == 3 && m.findBarrel(8) == 3);
    CHECK(m.getPostings(-1, error).empty() && error.empty());
    CHECK(m.getPostings(100, error).empty() && error.empty());
    CHECK(m.stats().barrelsLoaded == 0);
    {
        auto v = m.getPostings(0, error);
        CHECK(error.empty() && v.size() == 3 && v.documentFrequency() == 3);
        CHECK(v[0].docID == 0 && v[0].tf == 2 && v[0].titleTF == 1 && v.bodyTF(0) == 1);
        CHECK(v.position(0, 0) == 0 && v.position(0, 1) == 3);
        CHECK(v[2].docID == 4 && v.position(2, 2) == 6);
        CHECK(m.stats().barrelsLoaded == 1 && m.stats().bytesLoaded == 208);
        CHECK(m.stats().cacheMisses == 1 && m.stats().cacheHits == 0);
        CHECK(m.getPostings(1, error).size() == 1 && error.empty());
        CHECK(m.getPostings(2, error).size() == 2 && error.empty());
        CHECK(m.stats().barrelsLoaded == 1 && m.stats().cacheHits == 2);
        CHECK(!m.open(dir, roomy, error)); // live view keeps data valid
        CHECK(v.position(0, 1) == 3);
        auto moved = move(v);
        CHECK(v.empty() && moved.position(0, 1) == 3);
        bool badIndex = false;
        try { moved.position(0, 2); } catch (const out_of_range&) { badIndex = true; }
        CHECK(badIndex);
    }
    CHECK(m.open(dir, roomy, error));
    {
        BarrelQueryGuard guard(m, error);
        CHECK(guard.active());
        CHECK(!m.beginQuery(error));
        CHECK(m.getPostings(0, error).size() == 3 && error.empty());
        auto v = m.getPostings(6, error);
        CHECK(v.size() == 4 && error.empty());
        CHECK(v[3].abstractTF == 1 && v.position(3, 1) == 7);
        CHECK(m.stats().barrelsLoaded == 2 && m.isCached(0) && m.isCached(2) && !m.isCached(1));
        CHECK(m.stats().bytesLoaded == 408);
    }
    m.resetStats();
    CHECK(m.getPostings(0, error).size() == 3);
    CHECK(m.getPostings(6, error).size() == 4);
    CHECK(m.stats().barrelsLoaded == 0 && m.stats().cacheHits == 2);
    CHECK(m.getPostings(4, error).empty() && error.empty());
    CHECK(m.stats().barrelsLoaded == 1);
    CHECK(m.cachedBarrelCount() == 3);
    // Measure decoded bytes from the actual storage implementation.
    Manifest manifest;
    CHECK(loadManifest(dir + "/manifest.bin", manifest, error));
    size_t bytes[3] = {};
    for (size_t i = 0; i < 3; ++i) {
        BarrelData b;
        CHECK(loadBarrel(dir + "/" + manifest.barrels[i].file, manifest.barrels[i], b, error));
        bytes[i] = static_cast<size_t>(BarrelManager::decodedBytes(b));
    }
    const size_t two = bytes[0] + bytes[2];
    CHECK(m.open(dir, two, error));
    CHECK(m.getPostings(0, error).size() == 3);
    CHECK(m.getPostings(3, error).size() == 2);
    CHECK(m.getPostings(0, error).size() == 3); // 0 is now most recent
    CHECK(m.getPostings(6, error).size() == 4);
    CHECK(m.isCached(0) && !m.isCached(1) && m.isCached(2));
    CHECK(m.stats().evictions == 1 && m.cacheBytes() <= two);
    CHECK(m.open(dir, bytes[0], error));
    {
        BarrelQueryGuard guard(m, error);
        CHECK(guard.active());
        CHECK(m.getPostings(0, error).size() == 3); // temporary view dies, query pin remains
        CHECK(m.getPostings(3, error).empty() && !error.empty());
        CHECK(m.isCached(0) && !m.isCached(1));
    }
    CHECK(m.getPostings(3, error).size() == 2 && error.empty());
    CHECK(!m.isCached(0) && m.isCached(1));
    CHECK(m.open(dir, bytes[0], error));
    {
        auto v = m.getPostings(0, error); // outside query, live view protects data
        CHECK(v.size() == 3);
        CHECK(m.getPostings(3, error).empty() && !error.empty());
        CHECK(v.position(0, 1) == 3);
    }
    CHECK(m.getPostings(3, error).size() == 2);
    CHECK(m.open(dir, 1, error));
    CHECK(m.getPostings(0, error).empty() && !error.empty());
    CHECK(m.stats().barrelsLoaded == 0 && m.cacheBytes() == 0);
    CHECK(!m.open(dir + "/missing", roomy, error));
    CHECK(m.totalWords() == 8); // failed open keeps prior manifest
    cout << "PASS: " << checks << " checks (startup, routing, zero-copy view, cache, LRU, pinning, limits)\n";
    return 0;
}
