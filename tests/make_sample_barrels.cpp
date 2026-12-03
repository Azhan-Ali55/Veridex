// Writes a tiny synthetic 3-barrel index (8 words, 5 documents) into the
// folder given on the command line, plus manifest.bin, then loads it all
// back to check it. The folder must already exist.
//
//   barrel 0 = words 0-2   barrel 1 = words 3-4   barrel 2 = words 5-7
//   word 4 has no postings (an empty word).
// The data is made up; it does not correspond to real documents.

#include "barrel_storage.hpp"

#include <cstdint>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

struct Entry {
    uint32_t docID;
    uint32_t titleTF;
    uint32_t abstractTF;
    std::vector<uint32_t> positions;
};

Entry entry(uint32_t doc, uint32_t t, uint32_t a,
            std::initializer_list<uint32_t> pos) {
    Entry e;
    e.docID = doc;
    e.titleTF = t;
    e.abstractTF = a;
    e.positions.assign(pos.begin(), pos.end());
    return e;
}

BarrelData buildBarrel(uint32_t id, uint32_t first, uint32_t count,
                       const std::vector< std::vector<Entry> >& words) {
    BarrelData b;
    b.barrelID = id;
    b.firstWordID = first;
    b.wordCount = count;
    b.wordStart.push_back(0);

    for (uint32_t w = first; w < first + count; ++w) {
        for (size_t i = 0; i < words[w].size(); ++i) {
            const Entry& e = words[w][i];
            BarrelPosting p;
            p.docID = e.docID;
            p.tf = static_cast<uint32_t>(e.positions.size());
            p.positionOffset = static_cast<uint32_t>(b.positions.size());
            p.titleTF = e.titleTF;
            p.abstractTF = e.abstractTF;
            b.postings.push_back(p);
            b.positions.insert(b.positions.end(),
                               e.positions.begin(), e.positions.end());
        }
        b.wordStart.push_back(static_cast<uint32_t>(b.postings.size()));
    }
    return b;
}

bool fileSize(const std::string& path, uint64_t& size) {
    std::ifstream in(path.c_str(), std::ios::binary | std::ios::ate);
    if (!in) return false;
    size = static_cast<uint64_t>(in.tellg());
    return true;
}

std::string barrelName(uint32_t id) {
    std::ostringstream s;
    s << "barrel_000" << id << ".bin";
    return s.str();
}

} // namespace

int main(int argc, char* argv[]) {

    if (argc != 2) {
        std::cerr << "Usage: " << argv[0] << " <existing_output_folder>\n";
        return 1;
    }

    const std::string dir = argv[1];

    // entry(docID, titleTF, abstractTF, {positions})
    std::vector< std::vector<Entry> > words(8);

    words[0].push_back(entry(0, 1, 0, {0, 3}));
    words[0].push_back(entry(1, 0, 0, {2}));
    words[0].push_back(entry(4, 2, 0, {0, 1, 6}));

    words[1].push_back(entry(2, 0, 0, {4}));

    words[2].push_back(entry(1, 1, 0, {0}));
    words[2].push_back(entry(3, 0, 1, {5, 9}));

    words[3].push_back(entry(0, 0, 0, {2}));
    words[3].push_back(entry(2, 2, 0, {0, 1}));

    // word 4: no postings

    words[5].push_back(entry(3, 1, 0, {0}));

    words[6].push_back(entry(0, 0, 0, {4, 5}));
    words[6].push_back(entry(2, 0, 0, {2}));
    words[6].push_back(entry(3, 0, 0, {3}));
    words[6].push_back(entry(4, 0, 1, {2, 7}));

    words[7].push_back(entry(4, 0, 0, {3}));

    const uint32_t firsts[3] = {0, 3, 5};
    const uint32_t counts[3] = {3, 2, 3};

    Manifest manifest;
    manifest.version = 1;
    manifest.totalWords = 8;
    manifest.docCount = 5;

    std::string error;

    for (uint32_t i = 0; i < 3; ++i) {

        const BarrelData b = buildBarrel(i, firsts[i], counts[i], words);
        const std::string name = barrelName(i);
        const std::string path = dir + "/" + name;

        if (!saveBarrel(path, b, error)) {
            std::cerr << "Save failed: " << error << '\n';
            return 1;
        }

        ManifestEntry e;
        e.file = name;
        e.firstWordID = firsts[i];
        e.lastWordID = firsts[i] + counts[i] - 1;
        e.postingCount = b.postings.size();
        e.positionCount = b.positions.size();

        if (!fileSize(path, e.fileBytes)) {
            std::cerr << "Could not read back " << path << '\n';
            return 1;
        }

        manifest.barrels.push_back(e);

        std::cout << name << ": words " << e.firstWordID << "-" << e.lastWordID
                  << ", " << e.postingCount << " postings, "
                  << e.positionCount << " positions, "
                  << e.fileBytes << " bytes\n";
    }

    if (!saveManifest(dir + "/manifest.bin", manifest, error)) {
        std::cerr << "Manifest save failed: " << error << '\n';
        return 1;
    }

    // Load everything back through the real validation.
    Manifest loaded;
    if (!loadManifest(dir + "/manifest.bin", loaded, error)) {
        std::cerr << "Manifest reload failed: " << error << '\n';
        return 1;
    }
    for (size_t i = 0; i < loaded.barrels.size(); ++i) {
        BarrelData b;
        if (!loadBarrel(dir + "/" + loaded.barrels[i].file,
                        loaded.barrels[i], b, error)) {
            std::cerr << "Barrel reload failed: " << error << '\n';
            return 1;
        }
    }

    std::cout << "Sample written and verified.\n";
    return 0;
}