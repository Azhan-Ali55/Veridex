#include "barrel_storage.hpp"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <sstream>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

using namespace std;

namespace {

    const char kBarrelMagic[] = "BARREL01";
    const char kManifestMagic[] = "BARMAN01";
    const uint32_t kFormatVersion = 1;
    const uint64_t kMax32 = 0xFFFFFFFFull;
    const uint64_t kBarrelHeaderBytes = 32;      // magic + 6 x uint32
    const uint64_t kManifestHeaderBytes = 24;    // magic + 4 x uint32
    const uint64_t kMinManifestEntryBytes = 37;  // 1-char name + 3 x uint64 + 3 x uint32
    

    string num(uint64_t n) {
        ostringstream s;
        s << n;
        return s.str();
    }

    bool fail(string& error, const string& where, const string& what) {
        error = where + ": " + what;
        return false;
    }

    // Little-endian, same byte order as the other index files.
    void putU32(ostream& out, uint32_t v) {
        unsigned char b[4];
        for (int i = 0; i < 4; ++i) {
            b[i] = static_cast<unsigned char>(v >> (8 * i));
        }
        out.write(reinterpret_cast<const char*>(b), 4);
    }

    void putU64(ostream& out, uint64_t v) {
        putU32(out, static_cast<uint32_t>(v & 0xFFFFFFFFull));
        putU32(out, static_cast<uint32_t>(v >> 32));
    }

    uint32_t getU32(const unsigned char* p) {
        return static_cast<uint32_t>(p[0])
            | (static_cast<uint32_t>(p[1]) << 8)
            | (static_cast<uint32_t>(p[2]) << 16)
            | (static_cast<uint32_t>(p[3]) << 24);
    }

    uint64_t getU64(const unsigned char* p) {
        return static_cast<uint64_t>(getU32(p))
            | (static_cast<uint64_t>(getU32(p + 4)) << 32);
    }

    bool readWholeFile(const string& path, vector<unsigned char>& data,
                       string& error) {
        ifstream in(path.c_str(), ios::binary | ios::ate);
        if (!in) {
            return fail(error, path, "cannot open file");
        }
        const streamoff size = in.tellg();
        if (size < 0 ||
            static_cast<uint64_t>(size) >
            static_cast<uint64_t>((numeric_limits<size_t>::max)())) {
            return fail(error, path, "file size is not usable");
        }
        in.seekg(0);
        data.resize(static_cast<size_t>(size));
        if (size > 0 &&
            !in.read(reinterpret_cast<char*>(&data[0]), size)) {
            return fail(error, path, "read failed");
        }
        return true;
    }

    bool replaceFile(const string& temp, const string& path) {
#ifdef _WIN32
        return MoveFileExA(temp.c_str(), path.c_str(),
                           MOVEFILE_REPLACE_EXISTING) != 0;
#else
        return rename(temp.c_str(), path.c_str()) == 0;
#endif
    }

    // File names must not escape the barrel folder.
    bool safeName(const string& name) {
        if (name.empty() || name.size() > 255 ||
            name.find("..") != string::npos) {
            return false;
        }
        for (size_t i = 0; i < name.size(); ++i) {
            const unsigned char c = static_cast<unsigned char>(name[i]);
            if (c < 32 || c == '/' || c == '\\' || c == ':') {
                return false;
            }
        }
        return true;
    }

    bool validManifest(const Manifest& m, string& error) {

        if (m.version != kFormatVersion) {
            error = "unsupported manifest version " + num(m.version);
            return false;
        }
        if (m.totalWords == 0 || m.barrels.empty()) {
            error = "manifest has no words or no barrels";
            return false;
        }

        uint64_t expectedFirst = 0;

        for (size_t i = 0; i < m.barrels.size(); ++i) {

            const ManifestEntry& e = m.barrels[i];
            const string at = "barrel " + num(i);

            if (!safeName(e.file)) {
                error = at + " has an unsafe or empty file name";
                return false;
            }
            if (e.firstWordID != expectedFirst) {
                error = at + " starts at word " + num(e.firstWordID) +
                    " but word " + num(expectedFirst) + " was expected";
                return false;
            }
            if (e.lastWordID < e.firstWordID) {
                error = at + " has lastWordID before firstWordID";
                return false;
            }
            if (e.postingCount > kMax32 || e.positionCount > kMax32) {
                error = at + " has more postings or positions than fit in uint32";
                return false;
            }
            expectedFirst = static_cast<uint64_t>(e.lastWordID) + 1;
        }

        if (expectedFirst != m.totalWords) {
            error = "barrels cover " + num(expectedFirst) +
                " words but the manifest says " + num(m.totalWords);
            return false;
        }

        return true;
    }
}

// ============================ barrel ============================

bool saveBarrel(const string& path, const BarrelData& b, string& error) {

    // Refuse to write a barrel that is already inconsistent in memory.
    if (b.wordCount == 0 ||
        b.wordStart.size() != static_cast<size_t>(b.wordCount) + 1 ||
        b.wordStart[0] != 0 ||
        b.wordStart.back() != b.postings.size() ||
        b.postings.size() > kMax32 ||
        b.positions.size() > kMax32) {

        return fail(error, path, "barrel data is internally inconsistent");
    }

    for (size_t i = 1; i < b.wordStart.size(); ++i) {
        if (b.wordStart[i] < b.wordStart[i - 1]) {
            return fail(error, path, "word directory decreases");
        }
    }

    const string temp = path + ".tmp";

    ofstream out(temp.c_str(), ios::binary | ios::trunc);
    if (!out) {
        return fail(error, temp, "cannot create file");
    }

    out.write(kBarrelMagic, 8);
    putU32(out, kFormatVersion);
    putU32(out, b.barrelID);
    putU32(out, b.firstWordID);
    putU32(out, b.wordCount);
    putU32(out, static_cast<uint32_t>(b.postings.size()));
    putU32(out, static_cast<uint32_t>(b.positions.size()));

    for (size_t i = 0; i < b.wordStart.size(); ++i) {
        putU32(out, b.wordStart[i]);
    }

    for (size_t i = 0; i < b.postings.size(); ++i) {
        const BarrelPosting& p = b.postings[i];
        putU32(out, p.docID);
        putU32(out, p.tf);
        putU32(out, p.positionOffset);
        putU32(out, p.titleTF);
        putU32(out, p.abstractTF);
    }

    for (size_t i = 0; i < b.positions.size(); ++i) {
        putU32(out, b.positions[i]);
    }

    out.close();

    if (!out) {
        remove(temp.c_str());
        return fail(error, path, "write failed (disk full?)");
    }

    if (!replaceFile(temp, path)) {
        remove(temp.c_str());
        return fail(error, path, "could not move temp file into place");
    }

    return true;
}

// =========================== manifest ===========================

bool saveManifest(const string& path, const Manifest& m, string& error) {

    string why;
    if (!validManifest(m, why)) {
        return fail(error, path, why);
    }

    const string temp = path + ".tmp";

    ofstream out(temp.c_str(), ios::binary | ios::trunc);
    if (!out) {
        return fail(error, temp, "cannot create file");
    }

    out.write(kManifestMagic, 8);
    putU32(out, m.version);
    putU32(out, m.totalWords);
    putU32(out, m.docCount);
    putU32(out, static_cast<uint32_t>(m.barrels.size()));

    for (size_t i = 0; i < m.barrels.size(); ++i) {
        const ManifestEntry& e = m.barrels[i];
        putU32(out, static_cast<uint32_t>(e.file.size()));
        out.write(e.file.data(), static_cast<streamsize>(e.file.size()));
        putU32(out, e.firstWordID);
        putU32(out, e.lastWordID);
        putU64(out, e.postingCount);
        putU64(out, e.positionCount);
        putU64(out, e.fileBytes);
    }

    out.close();

    if (!out) {
        remove(temp.c_str());
        return fail(error, path, "write failed");
    }

    if (!replaceFile(temp, path)) {
        remove(temp.c_str());
        return fail(error, path, "could not move temp file into place");
    }

    return true;
}

// ============================ loading ============================

bool loadBarrel(const string& path, const ManifestEntry& expected,
                BarrelData& out, string& error) {

    vector<unsigned char> data;

    if (!readWholeFile(path, data, error)) {
        return false;
    }

    const uint64_t actual = data.size();

    if (actual < kBarrelHeaderBytes) {
        return fail(error, path, "file is too small to be a barrel");
    }
    if (memcmp(&data[0], kBarrelMagic, 8) != 0) {
        return fail(error, path, "wrong magic number");
    }

    const uint32_t version = getU32(&data[8]);
    const uint32_t barrelID = getU32(&data[12]);
    const uint32_t firstWord = getU32(&data[16]);
    const uint32_t wordCount = getU32(&data[20]);
    const uint32_t postingCount = getU32(&data[24]);
    const uint32_t positionCount = getU32(&data[28]);

    if (version != kFormatVersion) {
        return fail(error, path, "unsupported version " + num(version));
    }
    if (wordCount == 0) {
        return fail(error, path, "barrel has no words");
    }
    if (static_cast<uint64_t>(firstWord) + wordCount > (kMax32 + 1)) {
        return fail(error, path, "word range overflows");
    }

    // The header fixes the file size. Check it before allocating anything.
    const uint64_t expectedSize = kBarrelHeaderBytes
        + 4ull * (static_cast<uint64_t>(wordCount) + 1)
        + 20ull * postingCount
        + 4ull * positionCount;

    if (expectedSize != actual) {
        return fail(error, path, "header describes " + num(expectedSize) +
            " bytes but the file has " + num(actual));
    }

    // Cross-check against the manifest entry.
    const uint64_t lastWord =
        static_cast<uint64_t>(firstWord) + wordCount - 1;

    if (expected.firstWordID != firstWord ||
        expected.lastWordID != lastWord) {
        return fail(error, path, "word range disagrees with the manifest");
    }
    if (expected.postingCount != postingCount ||
        expected.positionCount != positionCount) {
        return fail(error, path,
            "posting or position count disagrees with the manifest");
    }
    if (expected.fileBytes != actual) {
        return fail(error, path, "file size disagrees with the manifest");
    }

    // Decode into a local barrel so `out` stays untouched on failure.
    BarrelData next;
    next.barrelID = barrelID;
    next.firstWordID = firstWord;
    next.wordCount = wordCount;

    const unsigned char* p = &data[kBarrelHeaderBytes];

    next.wordStart.resize(static_cast<size_t>(wordCount) + 1);
    for (size_t i = 0; i < next.wordStart.size(); ++i, p += 4) {
        next.wordStart[i] = getU32(p);
    }

    next.postings.resize(postingCount);
    for (size_t i = 0; i < postingCount; ++i, p += 20) {
        BarrelPosting& bp = next.postings[i];
        bp.docID = getU32(p);
        bp.tf = getU32(p + 4);
        bp.positionOffset = getU32(p + 8);
        bp.titleTF = getU32(p + 12);
        bp.abstractTF = getU32(p + 16);
    }

    next.positions.resize(positionCount);
    for (size_t i = 0; i < positionCount; ++i, p += 4) {
        next.positions[i] = getU32(p);
    }

    // Validate the contents.
    if (next.wordStart[0] != 0 ||
        next.wordStart[wordCount] != postingCount) {
        return fail(error, path, "word directory does not span the postings");
    }

    for (size_t w = 0; w < wordCount; ++w) {
        if (next.wordStart[w] > next.wordStart[w + 1]) {
            return fail(error, path, "word directory decreases at word " +
                num(firstWord + w));
        }
    }

    uint64_t expectedOffset = 0;

    for (size_t w = 0; w < wordCount; ++w) {

        const string word = "word " + num(firstWord + w);

        for (size_t i = next.wordStart[w]; i < next.wordStart[w + 1]; ++i) {

            const BarrelPosting& bp = next.postings[i];

            if (bp.tf == 0) {
                return fail(error, path, word + " has a posting with tf 0");
            }
            if (i > next.wordStart[w] &&
                bp.docID <= next.postings[i - 1].docID) {
                return fail(error, path,
                    word + " postings are not sorted by docID");
            }
            if (static_cast<uint64_t>(bp.titleTF) + bp.abstractTF > bp.tf) {
                return fail(error, path,
                    word + " has field counts above tf");
            }
            if (bp.positionOffset != expectedOffset) {
                return fail(error, path, word + " has a bad position offset");
            }

            expectedOffset += bp.tf;

            if (expectedOffset > positionCount) {
                return fail(error, path,
                    word + " positions run past the array");
            }

            for (uint32_t j = 1; j < bp.tf; ++j) {
                if (next.positions[bp.positionOffset + j - 1] >=
                    next.positions[bp.positionOffset + j]) {
                    return fail(error, path,
                        word + " positions are not ascending");
                }
            }
        }
    }

    if (expectedOffset != positionCount) {
        return fail(error, path, "position array has unused entries");
    }

    out = move(next);
    return true;
}

bool loadManifest(const string& path, Manifest& out, string& error) {

    vector<unsigned char> data;

    if (!readWholeFile(path, data, error)) {
        return false;
    }

    const uint64_t size = data.size();

    if (size < kManifestHeaderBytes) {
        return fail(error, path, "file is too small to be a manifest");
    }
    if (memcmp(&data[0], kManifestMagic, 8) != 0) {
        return fail(error, path, "wrong magic number");
    }

    Manifest next;
    next.version = getU32(&data[8]);
    next.totalWords = getU32(&data[12]);
    next.docCount = getU32(&data[16]);
    const uint32_t count = getU32(&data[20]);

    if (next.version != kFormatVersion) {
        return fail(error, path, "unsupported version " + num(next.version));
    }

    // Check the count against the file size before reserving memory.
    if (static_cast<uint64_t>(count) * kMinManifestEntryBytes >
        size - kManifestHeaderBytes) {
        return fail(error, path, "barrel count does not fit in the file");
    }

    next.barrels.reserve(count);

    uint64_t pos = kManifestHeaderBytes;

    for (uint32_t i = 0; i < count; ++i) {

        if (size - pos < 4) {
            return fail(error, path, "manifest is truncated");
        }

        const uint32_t nameLen = getU32(&data[pos]);
        pos += 4;

        if (nameLen == 0 || nameLen > 255 ||
            size - pos < static_cast<uint64_t>(nameLen) + 32) {
            return fail(error, path, "manifest entry " + num(i) +
                " is truncated or has a bad name length");
        }

        ManifestEntry e;
        e.file.assign(reinterpret_cast<const char*>(&data[pos]), nameLen);
        pos += nameLen;

        e.firstWordID = getU32(&data[pos]);
        e.lastWordID = getU32(&data[pos + 4]);
        e.postingCount = getU64(&data[pos + 8]);
        e.positionCount = getU64(&data[pos + 16]);
        e.fileBytes = getU64(&data[pos + 24]);
        pos += 32;

        next.barrels.push_back(e);
    }

    if (pos != size) {
        return fail(error, path, "manifest has extra bytes at the end");
    }

    string why;
    if (!validManifest(next, why)) {
        return fail(error, path, why);
    }

    out = move(next);
    return true;
}