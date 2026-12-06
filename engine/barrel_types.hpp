#ifndef BARREL_TYPES_HPP
#define BARREL_TYPES_HPP

#include <cstdint>
#include <string>
#include <vector>

// One word's entry for one document. positionOffset is LOCAL to the
// barrel's positions array (the builder rebases it).
struct BarrelPosting {
    uint32_t docID;
    uint32_t tf;
    uint32_t positionOffset;
    uint32_t titleTF;
    uint32_t abstractTF;
};

// One barrel in memory. Covers wordIDs [firstWordID, firstWordID + wordCount).
struct BarrelData {
    uint32_t barrelID = 0;
    uint32_t firstWordID = 0;
    uint32_t wordCount = 0;
    std::vector<uint32_t> wordStart;      // wordCount + 1 entries, indexes into postings
    std::vector<BarrelPosting> postings;  // grouped by word, docID-sorted within a word
    std::vector<uint32_t> positions;      // barrel-local
};

struct ManifestEntry {
    std::string file;
    uint32_t firstWordID = 0;
    uint32_t lastWordID = 0;              // inclusive
    uint64_t postingCount = 0;
    uint64_t positionCount = 0;
    uint64_t fileBytes = 0;
};

struct Manifest {
    uint32_t version = 1;
    uint32_t totalWords = 0;
    uint32_t docCount = 0;
    std::vector<ManifestEntry> barrels;
};

struct BuildStats {
    uint32_t barrelCount = 0;
    uint64_t totalPostings = 0;
    uint64_t totalPositions = 0;
    uint64_t totalBytes = 0;
    double seconds = 0.0;
};

#endif