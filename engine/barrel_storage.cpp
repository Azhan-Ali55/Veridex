#include "barrel_storage.hpp"

#include <cstdio>
#include <fstream>
#include <sstream>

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