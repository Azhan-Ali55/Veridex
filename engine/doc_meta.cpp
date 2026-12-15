#include "doc_meta.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <sstream>

using namespace std;

namespace {

    // Fills agenciesLower from agencies.
    void lowerAgencies(DocMeta& m) {
        m.agenciesLower = m.agencies;
        for (size_t i = 0; i < m.agenciesLower.size(); ++i)
            std::transform(m.agenciesLower[i].begin(), m.agenciesLower[i].end(),
                           m.agenciesLower[i].begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    }

    const char kMagic[] = "DOCMET01";

    string num(uint64_t n) {
        ostringstream s;
        s << n;
        return s.str();
    }

    void putU32(ostream& out, uint32_t v) {
        unsigned char b[4];
        for (int i = 0; i < 4; ++i) {
            b[i] = static_cast<unsigned char>(v >> (8 * i));
        }
        out.write(reinterpret_cast<const char*>(b), 4);
    }

    bool getU32(const vector<unsigned char>& d, size_t& pos, uint32_t& v) {
        if (d.size() - pos < 4) {
            return false;
        }
        v = static_cast<uint32_t>(d[pos])
            | (static_cast<uint32_t>(d[pos + 1]) << 8)
            | (static_cast<uint32_t>(d[pos + 2]) << 16)
            | (static_cast<uint32_t>(d[pos + 3]) << 24);
        pos += 4;
        return true;
    }
}

bool DocMetaTable::build(const DocStore& documents, string& error) {

    vector<DocMeta> next;
    next.reserve(documents.size());

    for (size_t i = 0; i < documents.size(); ++i) {

        DocRecord doc;

        if (!documents.get(static_cast<uint32_t>(i), doc, false)) {
            error = "Could not read document " + num(i);
            return false;
        }

        DocMeta m;
        m.date = doc.date;
        m.type = doc.type;
        m.agencies = doc.agencies;
        lowerAgencies(m);
        next.push_back(m);
    }

    meta_.swap(next);
    return true;
}

bool DocMetaTable::save(const string& path, string& error) const {

    const string temp = path + ".tmp";

    {
        ofstream out(temp.c_str(), ios::binary | ios::trunc);

        if (!out) {
            error = "Cannot create " + temp;
            return false;
        }

        out.write(kMagic, 8);
        putU32(out, static_cast<uint32_t>(meta_.size()));

        for (size_t i = 0; i < meta_.size(); ++i) {

            const DocMeta& m = meta_[i];

            putU32(out, static_cast<uint32_t>(m.date));
            putU32(out, m.type);
            putU32(out, static_cast<uint32_t>(m.agencies.size()));

            for (size_t j = 0; j < m.agencies.size(); ++j) {
                putU32(out, static_cast<uint32_t>(m.agencies[j].size()));
                out.write(m.agencies[j].data(),
                          static_cast<streamsize>(m.agencies[j].size()));
            }
        }

        out.close();

        if (!out) {
            remove(temp.c_str());
            error = "Write failed for " + temp;
            return false;
        }
    }

    // This file is only a cache, so a plain remove-then-rename is enough.
    remove(path.c_str());

    if (rename(temp.c_str(), path.c_str()) != 0) {
        error = "Could not move " + temp + " into place";
        return false;
    }

    return true;
}

bool DocMetaTable::load(const string& path, size_t expectedDocs,
                        string& error) {

    ifstream in(path.c_str(), ios::binary);

    if (!in) {
        error = "Cannot open " + path;
        return false;
    }

    const vector<unsigned char> data(
        (istreambuf_iterator<char>(in)), istreambuf_iterator<char>());

    if (data.size() < 12 || memcmp(&data[0], kMagic, 8) != 0) {
        error = path + ": wrong format";
        return false;
    }

    size_t pos = 8;
    uint32_t count = 0;
    getU32(data, pos, count);

    // Each document needs at least 12 bytes, so this also caps allocation.
    if (count != expectedDocs ||
        static_cast<uint64_t>(count) * 12 > data.size() - pos) {
        error = path + ": document count does not match";
        return false;
    }

    vector<DocMeta> next;
    next.reserve(count);

    for (uint32_t i = 0; i < count; ++i) {

        uint32_t date = 0, type = 0, agencyCount = 0;

        if (!getU32(data, pos, date) || !getU32(data, pos, type) ||
            !getU32(data, pos, agencyCount) ||
            agencyCount > (data.size() - pos) / 4) {
            error = path + ": truncated or damaged";
            return false;
        }

        DocMeta m;
        m.date = static_cast<int32_t>(date);
        m.type = static_cast<uint8_t>(type);

        for (uint32_t j = 0; j < agencyCount; ++j) {

            uint32_t len = 0;

            if (!getU32(data, pos, len) || len > data.size() - pos) {
                error = path + ": truncated or damaged";
                return false;
            }

            m.agencies.push_back(string(
                len ? reinterpret_cast<const char*>(&data[pos]) : "", len));
            pos += len;
        }

        lowerAgencies(m);
        next.push_back(m);
    }

    if (pos != data.size()) {
        error = path + ": extra bytes at the end";
        return false;
    }

    meta_.swap(next);
    return true;
}