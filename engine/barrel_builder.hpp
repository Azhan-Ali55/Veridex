#ifndef BARREL_BUILDER_HPP
#define BARREL_BUILDER_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "barrel_types.hpp"
#include "inverted_index.hpp"

// Extra numbers for the benchmark report (BuildStats in barrel_types.hpp
// only holds the basic totals).
struct BuildDetails {
    uint64_t wordCount = 0;
    uint32_t oversizedBarrels = 0;       // barrels above the target (one huge word)
    uint64_t minBarrelBytes = 0;
    uint64_t maxBarrelBytes = 0;
    std::vector<uint64_t> barrelBytes;   // size of every barrel file
};

// Splits `index` into size-based barrels inside `outputDir` and writes
// manifest.bin there. Words are processed in wordID order, a word is never
// split across barrels, and each barrel is written as soon as it is full.
// `details` is optional.
bool buildBarrels(const InvertedIndex& index, const std::string& outputDir, std::size_t targetBarrelBytes,
                  BuildStats& stats, std::string& error, BuildDetails* details = nullptr);

// Peak memory of this process so far, in bytes (0 if unavailable).
uint64_t peakMemoryBytes();

#endif