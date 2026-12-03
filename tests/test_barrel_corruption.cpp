// Corruption tests: every damaged file must be rejected with an error
// message, and the caller's existing data must be left untouched.
// Offsets below follow the layout in DESIGN.md. Scratch files are created
// in the working directory and removed at the end. Exit code 0 = all passed.

#include "barrel_storage.hpp"

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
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

const char* kGood     = "t_cor_good.bin";
const char* kBad      = "t_cor_bad.bin";
const char* kGoodMan  = "t_cor_good_manifest.bin";
const char* kBadMan   = "t_cor_bad_manifest.bin";

// 3 words, word 1 has no postings. File size is 152 bytes:
//   header 0-31, directory 32-47, postings 48-127, positions 128-151.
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

// File size is 75 bytes:
//   header 0-23, name length 24, name 28-42, first word 43, last word 47,
//   posting count 51, position count 59, file bytes 67.
Manifest makeManifest() {
    Manifest m;
    m.version = 1;
    m.totalWords = 3;
    m.docCount = 4;
    m.barrels.push_back(makeEntry());
    return m;
}

std::string readFile(const char* path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)),
                       std::istreambuf_iterator<char>());
}

void writeFile(const char* path, const std::string& data) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
}

void setU32(std::string& data, std::size_t offset, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        data[offset + i] = static_cast<char>((v >> (8 * i)) & 0xFF);
    }
}

// Loading `data` as a barrel must fail with a message and leave `keep` alone.
bool rejectsBarrel(const std::string& data, BarrelData& keep) {
    writeFile(kBad, data);
    std::string error;
    const bool rejected = !loadBarrel(kBad, makeEntry(), keep, error);
    return rejected && !error.empty() && keep.barrelID == 77;
}

bool rejectsManifest(const std::string& data, Manifest& keep) {
    writeFile(kBadMan, data);
    std::string error;
    const bool rejected = !loadManifest(kBadMan, keep, error);
    return rejected && !error.empty() && keep.docCount == 99;
}

} // namespace

int main() {
    std::cout << "===== BARREL CORRUPTION TESTS =====\n";

    std::string error;

    CHECK(saveBarrel(kGood, makeBarrel(), error));
    CHECK(saveManifest(kGoodMan, makeManifest(), error));

    const std::string good = readFile(kGood);
    const std::string goodMan = readFile(kGoodMan);
    CHECK(good.size() == 152);                    // offsets below depend on this
    CHECK(goodMan.size() == 75);

    BarrelData keep = makeBarrel();
    keep.barrelID = 77;                           // marker: must never change
    Manifest keepMan = makeManifest();
    keepMan.docCount = 99;                        // marker: must never change

    std::cout << "TEST 1: the undamaged files load\n";
    {
        BarrelData b;
        Manifest m;
        CHECK(loadBarrel(kGood, makeEntry(), b, error));
        CHECK(loadManifest(kGoodMan, m, error));
    }

    std::cout << "TEST 2: barrel header damage\n";
    std::string bad;
    bad = good; bad[0] = 'X';                     CHECK(rejectsBarrel(bad, keep));   // magic
    bad = good; setU32(bad, 8, 2);                CHECK(rejectsBarrel(bad, keep));   // version
    bad = good; setU32(bad, 20, 0);               CHECK(rejectsBarrel(bad, keep));   // no words
    bad = good; setU32(bad, 20, 0xFFFFFFFFu);     CHECK(rejectsBarrel(bad, keep));   // absurd wordCount
    bad = good; setU32(bad, 24, 0xFFFFFFFFu);     CHECK(rejectsBarrel(bad, keep));   // absurd postingCount
    bad = good; setU32(bad, 28, 0xFFFFFFFFu);     CHECK(rejectsBarrel(bad, keep));   // absurd positionCount

    std::cout << "TEST 3: truncated, extended and empty barrel files\n";
    CHECK(rejectsBarrel(good.substr(0, good.size() - 1), keep));
    CHECK(rejectsBarrel(good.substr(0, 10), keep));
    CHECK(rejectsBarrel(std::string(), keep));
    CHECK(rejectsBarrel(good + std::string(1, '\0'), keep));
    CHECK(rejectsBarrel(good + good, keep));

    std::cout << "TEST 4: barrel content damage\n";
    bad = good; setU32(bad, 32, 1);               CHECK(rejectsBarrel(bad, keep));   // directory starts at 1
    bad = good; setU32(bad, 36, 3);               CHECK(rejectsBarrel(bad, keep));   // directory decreases
    bad = good; setU32(bad, 44, 3);               CHECK(rejectsBarrel(bad, keep));   // directory ends early
    bad = good; setU32(bad, 52, 0);               CHECK(rejectsBarrel(bad, keep));   // tf == 0
    bad = good; setU32(bad, 68, 0);               CHECK(rejectsBarrel(bad, keep));   // docIDs not ascending
    bad = good; setU32(bad, 60, 5);               CHECK(rejectsBarrel(bad, keep));   // titleTF > tf
    bad = good; setU32(bad, 76, 9);               CHECK(rejectsBarrel(bad, keep));   // bad position offset
    bad = good; setU32(bad, 132, 0);              CHECK(rejectsBarrel(bad, keep));   // positions not ascending

    std::cout << "TEST 5: missing barrel file\n";
    {
        std::string err;
        CHECK(!loadBarrel("no_such_barrel.bin", makeEntry(), keep, err));
        CHECK(!err.empty());
        CHECK(keep.barrelID == 77);
    }

    std::cout << "TEST 6: manifest disagrees with a good barrel\n";
    {
        ManifestEntry e;
        std::string err;

        e = makeEntry(); e.firstWordID = 1;
        CHECK(!loadBarrel(kGood, e, keep, err));
        e = makeEntry(); e.lastWordID = 3;
        CHECK(!loadBarrel(kGood, e, keep, err));
        e = makeEntry(); e.postingCount = 5;
        CHECK(!loadBarrel(kGood, e, keep, err));
        e = makeEntry(); e.positionCount = 7;
        CHECK(!loadBarrel(kGood, e, keep, err));
        e = makeEntry(); e.fileBytes = 153;
        CHECK(!loadBarrel(kGood, e, keep, err));
        CHECK(!err.empty());
        CHECK(keep.barrelID == 77);
    }

    std::cout << "TEST 7: manifest header damage\n";
    bad = goodMan; bad[0] = 'X';                  CHECK(rejectsManifest(bad, keepMan)); // magic
    bad = goodMan; setU32(bad, 8, 2);             CHECK(rejectsManifest(bad, keepMan)); // version
    bad = goodMan; setU32(bad, 12, 0);            CHECK(rejectsManifest(bad, keepMan)); // totalWords 0
    bad = goodMan; setU32(bad, 12, 5);            CHECK(rejectsManifest(bad, keepMan)); // totalWords too big
    bad = goodMan; setU32(bad, 20, 0xFFFFFFFFu);  CHECK(rejectsManifest(bad, keepMan)); // absurd barrelCount
    bad = goodMan; setU32(bad, 20, 0);            CHECK(rejectsManifest(bad, keepMan)); // count 0, bytes left over

    std::cout << "TEST 8: truncated, extended and empty manifest files\n";
    CHECK(rejectsManifest(goodMan.substr(0, goodMan.size() - 1), keepMan));
    CHECK(rejectsManifest(goodMan.substr(0, 10), keepMan));
    CHECK(rejectsManifest(std::string(), keepMan));
    CHECK(rejectsManifest(goodMan + std::string(1, '\0'), keepMan));

    std::cout << "TEST 9: manifest entry damage\n";
    bad = goodMan; setU32(bad, 24, 0);            CHECK(rejectsManifest(bad, keepMan)); // empty name
    bad = goodMan; setU32(bad, 24, 0xFFFFFFFFu);  CHECK(rejectsManifest(bad, keepMan)); // absurd name length
    bad = goodMan; bad[28] = '.'; bad[29] = '.';  CHECK(rejectsManifest(bad, keepMan)); // ".." in name
    bad = goodMan; bad[28] = '/';                 CHECK(rejectsManifest(bad, keepMan)); // slash in name
    bad = goodMan; setU32(bad, 43, 1);            CHECK(rejectsManifest(bad, keepMan)); // gap before first barrel
    bad = goodMan; setU32(bad, 47, 0);            CHECK(rejectsManifest(bad, keepMan)); // covers 1 word, not 3

    std::cout << "TEST 10: missing manifest file\n";
    {
        std::string err;
        CHECK(!loadManifest("no_such_manifest.bin", keepMan, err));
        CHECK(!err.empty());
        CHECK(keepMan.docCount == 99);
    }

    std::cout << "TEST 11: the good files still load afterwards\n";
    {
        BarrelData b;
        Manifest m;
        CHECK(loadBarrel(kGood, makeEntry(), b, error));
        CHECK(loadManifest(kGoodMan, m, error));
        CHECK(b.postings.size() == 4 && m.barrels.size() == 1);
    }

    std::remove(kGood);
    std::remove(kBad);
    std::remove(kGoodMan);
    std::remove(kBadMan);

    std::cout << "\n" << g_checks << " checks, " << g_failures << " failed\n";
    if (g_failures == 0) {
        std::cout << "ALL TESTS PASSED\n";
        return 0;
    }
    return 1;
}