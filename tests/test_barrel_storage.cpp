// Storage layer tests. Uses its own CHECK macro so checks still run in
// release builds. Scratch files are created in the working directory and
// removed at the end. Exit code 0 means every check passed.

#include "barrel_storage.hpp"

#include <cstdio>
#include <fstream>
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

const char* kBarrel      = "t_barrel.bin";
const char* kBarrelTmp   = "t_barrel.bin.tmp";
const char* kManifest    = "t_manifest.bin";
const char* kManifestTmp = "t_manifest.bin.tmp";

// Three words (IDs 0..2). Word 1 has no postings.
//   word 0: doc 0 (tf 2, positions 0,5), doc 3 (tf 1, position 2)
//   word 1: none
//   word 2: doc 1 (tf 1, position 4), doc 3 (tf 2, positions 0,7)
BarrelData makeBarrel() {
    BarrelData b;
    b.barrelID = 0;
    b.firstWordID = 0;
    b.wordCount = 3;

    const uint32_t starts[4] = {0, 2, 2, 4};
    b.wordStart.assign(starts, starts + 4);

    const uint32_t rows[4][5] = {
        {0, 2, 0, 1, 0},   // docID, tf, positionOffset, titleTF, abstractTF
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

Manifest makeManifest() {
    Manifest m;
    m.version = 1;
    m.totalWords = 3;
    m.docCount = 4;

    ManifestEntry e;
    e.file = "barrel_0000.bin";
    e.firstWordID = 0;
    e.lastWordID = 2;
    e.postingCount = 4;
    e.positionCount = 6;
    e.fileBytes = 152;
    m.barrels.push_back(e);

    return m;
}

long fileSize(const char* path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return -1;
    return static_cast<long>(in.tellg());
}

bool exists(const char* path) {
    std::ifstream in(path, std::ios::binary);
    return static_cast<bool>(in);
}

std::string firstEight(const char* path) {
    std::ifstream in(path, std::ios::binary);
    char buf[8] = {0};
    in.read(buf, 8);
    return std::string(buf, 8);
}

} // namespace

int main() {
    std::cout << "===== BARREL STORAGE TESTS (saving) =====\n";

    std::string error;

    // Expected size: 32 + 4*(3+1) + 20*4 + 4*6 = 152 bytes.
    std::cout << "TEST 1: save a barrel\n";
    BarrelData barrel = makeBarrel();
    CHECK(saveBarrel(kBarrel, barrel, error));
    CHECK(fileSize(kBarrel) == 152);
    CHECK(firstEight(kBarrel) == "BARREL01");
    CHECK(!exists(kBarrelTmp));               // temp file was moved away

    std::cout << "TEST 2: saving over an existing file\n";
    CHECK(saveBarrel(kBarrel, barrel, error));
    CHECK(fileSize(kBarrel) == 152);
    CHECK(!exists(kBarrelTmp));

    std::cout << "TEST 3: an inconsistent barrel is refused, old file kept\n";
    BarrelData bad = makeBarrel();
    bad.wordStart.back() = 99;                // does not match postings.size()
    error.clear();
    CHECK(!saveBarrel(kBarrel, bad, error));
    CHECK(!error.empty());
    CHECK(fileSize(kBarrel) == 152);
    CHECK(!exists(kBarrelTmp));

    bad = makeBarrel();
    bad.wordCount = 0;
    CHECK(!saveBarrel(kBarrel, bad, error));

    bad = makeBarrel();
    bad.wordStart[1] = 3;                     // directory goes 0,3,2,4
    CHECK(!saveBarrel(kBarrel, bad, error));
    CHECK(fileSize(kBarrel) == 152);

    std::cout << "TEST 4: unwritable folder is reported, not crashed\n";
    error.clear();
    CHECK(!saveBarrel("no_such_dir/t.bin", barrel, error));
    CHECK(!error.empty());

    std::cout << "TEST 5: save a manifest\n";
    // Expected size: 24 header + (4 + 15 name + 4 + 4 + 8 + 8 + 8) = 75 bytes.
    Manifest manifest = makeManifest();
    CHECK(saveManifest(kManifest, manifest, error));
    CHECK(fileSize(kManifest) == 75);
    CHECK(firstEight(kManifest) == "BARMAN01");
    CHECK(!exists(kManifestTmp));

    std::cout << "TEST 6: bad manifests are refused, old file kept\n";
    Manifest m = makeManifest();
    m.barrels[0].firstWordID = 1;             // gap before the first barrel
    CHECK(!saveManifest(kManifest, m, error));

    m = makeManifest();
    m.totalWords = 5;                         // barrels cover only 3 words
    CHECK(!saveManifest(kManifest, m, error));

    m = makeManifest();
    m.barrels[0].file = "../evil.bin";        // escapes the barrel folder
    CHECK(!saveManifest(kManifest, m, error));

    m = makeManifest();
    m.barrels[0].file = "sub/barrel.bin";
    CHECK(!saveManifest(kManifest, m, error));

    m = makeManifest();
    m.barrels.clear();                        // no barrels at all
    CHECK(!saveManifest(kManifest, m, error));

    m = makeManifest();
    m.version = 2;                            // unknown version
    CHECK(!saveManifest(kManifest, m, error));

    CHECK(fileSize(kManifest) == 75);
    CHECK(!exists(kManifestTmp));

    std::remove(kBarrel);
    std::remove(kManifest);

    std::cout << "\n" << g_checks << " checks, " << g_failures << " failed\n";
    if (g_failures == 0) {
        std::cout << "ALL TESTS PASSED\n";
        return 0;
    }
    return 1;
}