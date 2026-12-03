// Round-trip tests for loading. Scratch files are created in the working
// directory and removed at the end. Exit code 0 means every check passed.

#include "barrel_storage.hpp"

#include <cstdio>
#include <iostream>
#include <string>

namespace {

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        ++g_checks;                                                          \
        if (!(cond)) {                                                       \
            ++g_failures;                                                    \
            std::cerr << "  FAILED line " << __LINE__ << ": " #cond << '\n'; \
        }                                                                    \
    } while (0)

const char* kBarrel   = "t_load_barrel.bin";
const char* kManifest = "t_load_manifest.bin";

// Same sample as the saving test: 3 words, word 1 has no postings.
BarrelData makeBarrel() {
    BarrelData b;
    b.barrelID = 0;
    b.firstWordID = 0;
    b.wordCount = 3;

    const uint32_t starts[4] = {0, 2, 2, 4};
    b.wordStart.assign(starts, starts + 4);

    const uint32_t rows[4][5] = {
        {0, 2, 0, 1, 0},
        {3, 1, 2, 0, 0},
        {1, 1, 3, 0, 0},
        {3, 2, 4, 0, 1}};

    for (int i = 0; i < 4; ++i) {
        BarrelPosting p;
        p.docID = rows[i][0];
        p.tf = rows[i][1];
        p.positionOffset = rows[i][2];
        p.titleTF = rows[i][3];
        p.abstractTF = rows[i][4];
        b.postings.push_back(p);
    }

    const uint32_t pos[6] = {0, 5, 2, 4, 0, 7};
    b.positions.assign(pos, pos + 6);
    return b;
}

ManifestEntry makeEntry() {
    ManifestEntry e;
    e.file = "barrel_0000.bin";
    e.firstWordID = 0;
    e.lastWordID = 2;
    e.postingCount = 4;
    e.positionCount = 6;
    e.fileBytes = 152;
    return e;
}

Manifest makeManifest() {
    Manifest m;
    m.version = 1;
    m.totalWords = 3;
    m.docCount = 4;
    m.barrels.push_back(makeEntry());
    return m;
}

bool sameBarrel(const BarrelData& a, const BarrelData& b) {
    if (a.barrelID != b.barrelID || a.firstWordID != b.firstWordID ||
        a.wordCount != b.wordCount || a.wordStart != b.wordStart ||
        a.positions != b.positions ||
        a.postings.size() != b.postings.size()) {
        return false;
    }
    for (size_t i = 0; i < a.postings.size(); ++i) {
        const BarrelPosting& x = a.postings[i];
        const BarrelPosting& y = b.postings[i];
        if (x.docID != y.docID || x.tf != y.tf ||
            x.positionOffset != y.positionOffset ||
            x.titleTF != y.titleTF || x.abstractTF != y.abstractTF) {
            return false;
        }
    }
    return true;
}

bool sameManifest(const Manifest& a, const Manifest& b) {
    if (a.version != b.version || a.totalWords != b.totalWords ||
        a.docCount != b.docCount || a.barrels.size() != b.barrels.size()) {
        return false;
    }
    for (size_t i = 0; i < a.barrels.size(); ++i) {
        const ManifestEntry& x = a.barrels[i];
        const ManifestEntry& y = b.barrels[i];
        if (x.file != y.file || x.firstWordID != y.firstWordID ||
            x.lastWordID != y.lastWordID ||
            x.postingCount != y.postingCount ||
            x.positionCount != y.positionCount ||
            x.fileBytes != y.fileBytes) {
            return false;
        }
    }
    return true;
}

} // namespace

int main() {
    std::cout << "===== BARREL STORAGE TESTS (loading) =====\n";

    std::string error;
    const BarrelData original = makeBarrel();

    std::cout << "TEST 1: barrel save / load round trip\n";
    CHECK(saveBarrel(kBarrel, original, error));
    BarrelData loaded;
    CHECK(loadBarrel(kBarrel, makeEntry(), loaded, error));
    CHECK(sameBarrel(original, loaded));
    CHECK(loaded.wordStart.size() == 4);          // empty word 1 survived
    CHECK(loaded.wordStart[1] == loaded.wordStart[2]);

    std::cout << "TEST 2: missing barrel file, caller's data untouched\n";
    BarrelData keep = makeBarrel();
    keep.barrelID = 77;
    error.clear();
    CHECK(!loadBarrel("no_such_file.bin", makeEntry(), keep, error));
    CHECK(!error.empty());
    CHECK(keep.barrelID == 77);

    std::cout << "TEST 3: manifest disagrees with the barrel\n";
    ManifestEntry wrong = makeEntry();
    wrong.fileBytes = 153;
    CHECK(!loadBarrel(kBarrel, wrong, keep, error));
    wrong = makeEntry();
    wrong.postingCount = 5;
    CHECK(!loadBarrel(kBarrel, wrong, keep, error));
    wrong = makeEntry();
    wrong.lastWordID = 3;
    CHECK(!loadBarrel(kBarrel, wrong, keep, error));
    CHECK(keep.barrelID == 77);

    std::cout << "TEST 4: manifest save / load round trip\n";
    const Manifest manifest = makeManifest();
    CHECK(saveManifest(kManifest, manifest, error));
    Manifest loadedManifest;
    CHECK(loadManifest(kManifest, loadedManifest, error));
    CHECK(sameManifest(manifest, loadedManifest));

    std::cout << "TEST 5: missing manifest, caller's data untouched\n";
    Manifest keepManifest = makeManifest();
    keepManifest.docCount = 99;
    error.clear();
    CHECK(!loadManifest("no_such_manifest.bin", keepManifest, error));
    CHECK(!error.empty());
    CHECK(keepManifest.docCount == 99);

    std::remove(kBarrel);
    std::remove(kManifest);

    std::cout << "\n" << g_checks << " checks, " << g_failures << " failed\n";
    if (g_failures == 0) {
        std::cout << "ALL TESTS PASSED\n";
        return 0;
    }
    return 1;
}