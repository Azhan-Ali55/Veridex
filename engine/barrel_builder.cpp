
#include "barrel_builder.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <sstream>

#include "barrel_storage.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>      // Required for process memory statistics (-lpsapi).
#include <direct.h>
#else
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#endif

using namespace std;

namespace {

// These constants must remain consistent with the binary format
// defined in DESIGN.md and implemented in barrel_storage.cpp.
const uint64_t kMax32 = 0xFFFFFFFFull;
const uint64_t kHeaderBytes = 32;
const uint64_t kDirEntryBytes = 4;
const uint64_t kPostingBytes = 20;
const uint64_t kPositionBytes = 4;
const uint32_t kManifestVersion = 1;

// Converts an unsigned integer into a string for readable error messages.
string num(uint64_t n) {
    ostringstream s;
    s << n;
    return s.str();
}

// Generates a consistent filename for each barrel.
// Example: barrel_0000.bin, barrel_0001.bin, etc.
string barrelFileName(uint32_t id) {
    ostringstream s;
    s << "barrel_" << setw(4) << setfill('0') << id << ".bin";
    return s.str();
}

// Creates the output directory if it does not already exist.
// Directory creation errors are ultimately detected when files are written.
void makeDir(const string& path) {
#ifdef _WIN32
    _mkdir(path.c_str());
#else
    mkdir(path.c_str(), 0755);
#endif
}

// Retrieves the actual size of a file in bytes.
// Returns false if the file cannot be opened or accessed.
bool fileSizeOf(const string& path, uint64_t& size) {
    ifstream in(path.c_str(), ios::binary | ios::ate);
    if (!in) return false;
    size = static_cast<uint64_t>(in.tellg());
    return true;
}

} // namespace


// Returns the peak memory usage of the current process in bytes.
// This is useful for evaluating the memory requirements of the
// indexing and barrel-building pipeline.
uint64_t peakMemoryBytes() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc;
    if (GetProcessMemoryInfo(
            GetCurrentProcess(), &pmc, sizeof(pmc))) {

        return static_cast<uint64_t>(pmc.PeakWorkingSetSize);
    }
    return 0;

#else
    struct rusage usage;

    if (getrusage(RUSAGE_SELF, &usage) != 0)
        return 0;

#ifdef __APPLE__

    // macOS reports ru_maxrss in bytes.
    return static_cast<uint64_t>(usage.ru_maxrss);

#else

    // Linux reports ru_maxrss in kilobytes.
    return static_cast<uint64_t>(usage.ru_maxrss) * 1024;

#endif
#endif
}


// Divides the in-memory inverted index into smaller binary barrel files.
// Each barrel contains a contiguous range of word IDs and their associated
// postings and positional information. Words are never split across barrels.
// targetBarrelBytes specifies the desired maximum barrel size. A single
// word may exceed this target, in which case it is stored in its own barrel.
// The generated manifest stores metadata required to locate and load barrels.
bool buildBarrels(
    const InvertedIndex& index,
    const string& outputDir,
    size_t targetBarrelBytes,
    BuildStats& stats,
    string& error,
    BuildDetails* details) {
    const chrono::steady_clock::time_point startTime =
        chrono::steady_clock::now();

    // Reset output structures to ensure that previous build statistics
    // or metadata do not affect the current build.
    stats = BuildStats();

    BuildDetails local;
    BuildDetails& det = details ? *details : local;
    det = BuildDetails();

    // Validate the input index and storage configuration before building.
    if (index.size() == 0) {
        error = "Inverted index is empty.";
        return false;
    }

    if (index.size() > kMax32) {
        error = "Too many words for 32-bit word IDs.";
        return false;
    }

    if (targetBarrelBytes < 64) {
        error = "Target barrel size is too small.";
        return false;
    }

    makeDir(outputDir);

    // Initialize the manifest that will describe all generated barrels.
    Manifest manifest;

    manifest.version = kManifestVersion;
    manifest.totalWords = static_cast<uint32_t>(index.size());
    manifest.docCount = index.documentCount();

    // Holds the barrel currently being constructed.
    // Only one barrel's posting and position data is accumulated here.
    BarrelData cur;
    uint32_t nextBarrelID = 0;

    // Tracks the exact expected serialized size of the current barrel.
    // This includes its header, word directory, postings and positions.
    uint64_t curBytes = 0;

    // Initializes an empty barrel beginning at the specified word ID.
    // wordStart always starts with zero because it stores the posting
    // offset for each word. Its first entry represents the beginning
    // of the first word's posting list.
    // clear() retains allocated vector capacity, reducing repeated
    // memory allocations when constructing subsequent barrels.
    auto resetBarrel = [&](uint32_t firstWord) {
        cur.barrelID = nextBarrelID;
        cur.firstWordID = firstWord;
        cur.wordCount = 0;
        cur.wordStart.assign(1, 0);
        cur.postings.clear();
        cur.positions.clear();

        // Account for the fixed header and initial directory entry.
        curBytes = kHeaderBytes + kDirEntryBytes;
    };

    // Serializes the current barrel to disk and records its metadata
    // in the manifest and build statistics.
    auto flush = [&]() -> bool {
        const string name = barrelFileName(cur.barrelID);
        const string path = outputDir + "/" + name;

        // Write the barrel using the binary storage implementation.
        if (!saveBarrel(path, cur, error)) {

            if (error.empty())
                error = "saveBarrel failed for " + path;

            return false;
        }

        // Verify that the serialized file has the expected size.
        // This catches inconsistencies between the builder's size
        // calculations and the actual binary storage format.
        uint64_t actual = 0;

        if (!fileSizeOf(path, actual)) {

            error = "Cannot read size of written barrel " + path;
            return false;
        }

        if (actual != curBytes) {

            error = path + " has " + num(actual) +
                " bytes but the builder expected " + num(curBytes) +
                ". Builder and storage layer disagree on the format.";

            return false;
        }

        // Record the word range and storage statistics for this barrel.
        ManifestEntry e;

        e.file = name;
        e.firstWordID = cur.firstWordID;
        e.lastWordID = cur.firstWordID + cur.wordCount - 1;
        e.postingCount = cur.postings.size();
        e.positionCount = cur.positions.size();
        e.fileBytes = actual;
        manifest.barrels.push_back(e);

        // Update aggregate build statistics.
        stats.barrelCount++;
        stats.totalPostings += e.postingCount;
        stats.totalPositions += e.positionCount;
        stats.totalBytes += actual;

        // Retain per-barrel sizes for reporting and validation.
        det.barrelBytes.push_back(actual);
        if (actual > targetBarrelBytes)
            det.oversizedBarrels++;

        nextBarrelID++;
        return true;
    };

    // Begin building the first barrel at word ID zero.
    resetBarrel(0);

    // Process the inverted index in word-ID order.
    // Each word and its complete posting/position lists are stored together.
    for (size_t w = 0; w < index.size(); ++w) {
        const uint32_t wordID = static_cast<uint32_t>(w);
        const InvertedIndex::PostingList& list = index.get(wordID);

        // Calculate the additional serialized bytes required to store
        // this word, including its directory entry, postings and positions.
        // Posting and position sizes must match the binary format
        // implemented by saveBarrel().
        const uint64_t wordBytes = kDirEntryBytes + kPostingBytes * list.postings.size()
            + kPositionBytes * list.positions.size();

        // If adding this word would exceed the target barrel size,
        // finalize the current barrel and start a new one.
        // A barrel containing no words always accepts the next word.
        // Consequently, a particularly large word gets its own barrel
        // instead of having its posting list split across multiple files.
        if (cur.wordCount > 0 &&
            curBytes + wordBytes > targetBarrelBytes) {
            if (!flush())
                return false;

            resetBarrel(wordID);
        }

        // Ensure that the current barrel can represent its posting
        // and position offsets using the required 32-bit format.
        if (cur.positions.size() + list.positions.size() > kMax32 ||
            cur.postings.size() + list.postings.size() > kMax32) {

            error = "Word " + num(wordID) +
                " does not fit in a 32-bit barrel; lower the target size.";

            return false;
        }

        // Each word's position offsets are originally relative to
        // its own positions list.
        // When multiple word lists are combined into a barrel, their
        // offsets must be adjusted to reference the barrel-wide
        // positions array instead.
        const uint32_t base = static_cast<uint32_t>(cur.positions.size());

        // Copy postings into the barrel while preserving their metadata
        // and adjusting their positional offsets.
        for (size_t i = 0; i < list.postings.size(); ++i) {
            const InvertedIndex::Posting& p = list.postings[i];

            // Validate that the posting references a valid range
            // within the original word's positions list.
            if (static_cast<uint64_t>(p.positionOffset) + p.tf >
                list.positions.size()) {

                error = "Bad position offset in word " + num(wordID);
                return false;
            }

            BarrelPosting b;
            b.docID = p.docID;
            b.tf = p.tf;

            // Convert the word-relative offset into a barrel-relative offset.
            b.positionOffset = base + p.positionOffset;
            b.titleTF = p.titleTF;
            b.abstractTF = p.abstractTF;
            cur.postings.push_back(b);
        }

        // Append this word's positional information to the barrel.
        // The posting offsets above now reference this combined array.
        cur.positions.insert(cur.positions.end(), list.positions.begin(), list.positions.end());

        // Record the ending posting offset for this word.
        // This allows the storage layer to identify the posting range
        // belonging to each word.
        cur.wordStart.push_back(static_cast<uint32_t>(cur.postings.size()));
        cur.wordCount++;

        // Update the predicted serialized size after successfully
        // adding the complete word to the current barrel.
        curBytes += wordBytes;
    }

    // Write the final barrel if it contains any words.
    // The final barrel may be smaller than the configured target size.
    if (cur.wordCount > 0 && !flush()) return false;

    // Save the manifest after all barrels have been written successfully.
    // The manifest provides the metadata needed to identify and locate
    // individual barrels without scanning every barrel file.
    if (!saveManifest(outputDir + "/manifest.bin", manifest, error)) {
        if (error.empty())
            error = "saveManifest failed.";

        return false;
    }

    // Populate final build details for performance and storage reporting.
    det.wordCount = index.size();
    det.minBarrelBytes = *min_element(det.barrelBytes.begin(), det.barrelBytes.end());
    det.maxBarrelBytes = *max_element(det.barrelBytes.begin(), det.barrelBytes.end());

    // Calculate total barrel-building execution time.
    stats.seconds = chrono::duration<double>(
        chrono::steady_clock::now() - startTime
    ).count();
    return true;
}
