
#include <iostream>
#include <string>

#include "barrel_storage.hpp"
#include "barrel_types.hpp"
#include "inverted_index.hpp"

using namespace std;

// Test assertion macro.
// If a condition fails, print the failed expression and its source line,
// then immediately terminate the test with a failure status.
#define CHECK(condition)                                      \
    do {                                                      \
        if (!(condition)) {                                   \
            cerr << "Test failed: " << #condition             \
                 << " at line " << __LINE__ << endl;          \
            return 1;                                         \
        }                                                     \
    } while (false)


int main(int argc, char* argv[]) {
    // Validate command-line arguments.
    // The test requires the original inverted index and barrel directory.
    if (argc != 3) {
        cerr << "Usage: " << argv[0] << " <inverted_index.bin> <barrel_dir>\n";
        return 1;
    }

    const string dir = argv[2];
    string err;

    // Load the original inverted index.
    // This serves as the reference against which all barrel data
    // will be compared.
    InvertedIndex index;
    CHECK(index.load(argv[1]));

    // Load the manifest containing metadata for all generated barrels.
    // The manifest is used to locate barrel files and verify their ranges.
    Manifest manifest;

    if (!loadManifest(dir + "/manifest.bin", manifest, err)) {
        cerr << "Manifest error: " << err << '\n';
        return 1;
    }

    // Verify that the manifest describes a valid, non-empty barrel build.
    // Its total word count and document count must match the original index.
    CHECK(!manifest.barrels.empty());
    CHECK(manifest.totalWords == index.size());
    CHECK(manifest.docCount == index.documentCount());

    // Calculate the total number of postings and positional entries
    // in the original inverted index.
    // These values serve as reference totals for validating that
    // barrel construction has neither lost nor duplicated data.
    uint64_t origPostings = 0, origPositions = 0;
    for (size_t w = 0; w < index.size(); ++w) {
        const InvertedIndex::PostingList& l = index.get(static_cast<uint32_t>(w));
        origPostings += l.postings.size();
        origPositions += l.positions.size();
    }

    // Track the expected next word ID and aggregate barrel statistics.
    // nextWord ensures that barrel word ranges are contiguous,
    // while the other counters are used to compare the total
    // barrel contents against the original inverted index.
    uint64_t nextWord = 0;
    uint64_t barrelPostings = 0;
    uint64_t barrelPositions = 0;

    // Load and validate every barrel listed in the manifest.
    // Each barrel is checked independently before its contents
    // are included in the aggregate verification.
    for (size_t bi = 0; bi < manifest.barrels.size(); ++bi) {
        const ManifestEntry& entry = manifest.barrels[bi];

        // Verify that word ranges are contiguous and valid.
        // These checks ensure that:
        // - No word IDs are missing between consecutive barrels.
        // - No word ID belongs to multiple barrels.
        // - Every barrel contains a valid word-ID range.
        CHECK(entry.firstWordID == nextWord);
        CHECK(entry.lastWordID >= entry.firstWordID);
        CHECK(entry.lastWordID < index.size());

        // Load the current barrel using its manifest metadata.
        // The storage layer validates and reconstructs the barrel data.
        BarrelData b;
        if (!loadBarrel(dir + "/" + entry.file, entry, b, err)) {
            cerr << "Could not load " << entry.file << ": " << err << '\n';
            return 1;
        }

        // Verify that the loaded barrel matches its manifest entry.
        // This checks its identity, word range, posting count,
        // and positional data count.
        CHECK(b.barrelID == bi);
        CHECK(b.firstWordID == entry.firstWordID);
        CHECK(b.wordCount == entry.lastWordID - entry.firstWordID + 1);
        CHECK(b.postings.size() == entry.postingCount);
        CHECK(b.positions.size() == entry.positionCount);

        // Tracks how many positional entries are referenced
        // by the postings inside the current barrel.
        // This helps detect unused or unaccounted-for position data.
        uint64_t positionsUsed = 0;

        // Verify every word stored in the current barrel against
        // its corresponding posting list in the original index.
        for (uint64_t w = entry.firstWordID; w <= entry.lastWordID; ++w) {
            const InvertedIndex::PostingList& orig = index.get(static_cast<uint32_t>(w));

            // Calculate the word's position within the barrel.
            // wordStart identifies the beginning and ending posting
            // offsets for this word.
            const size_t i = static_cast<size_t>(w - entry.firstWordID);
            const uint32_t from = b.wordStart[i];
            const uint32_t to = b.wordStart[i + 1];

            // Validate the posting range and ensure that the barrel
            // contains exactly the same number of postings as the
            // original inverted index for this word.
            CHECK(from <= to && to <= b.postings.size());
            CHECK(to - from == orig.postings.size());

            // Compare each barrel posting against its corresponding
            // original posting to ensure that no posting metadata
            // was lost or modified during barrel construction.
            for (uint32_t k = 0; k < to - from; ++k) {
                const BarrelPosting& bp = b.postings[from + k];
                const InvertedIndex::Posting& op = orig.postings[k];

                // Verify document identity and term-frequency metadata.
                CHECK(bp.docID == op.docID);
                CHECK(bp.tf == op.tf);
                CHECK(bp.titleTF == op.titleTF);
                CHECK(bp.abstractTF == op.abstractTF);

                // Ensure that the barrel posting's position offset
                // references a valid range inside the barrel's
                // combined positional array.
                CHECK(static_cast<uint64_t>(bp.positionOffset) + bp.tf
                    <= b.positions.size());

                // Compare the actual positional values, not just
                // their counts or offsets.
                // This verifies that position-offset rebasing during
                // barrel construction preserved the original data.
                for (uint32_t j = 0; j < bp.tf; ++j) {
                    CHECK(b.positions[bp.positionOffset + j] ==
                        orig.positions[op.positionOffset + j]);
                }

                // Accumulate the number of positions referenced
                // by the current posting.
                positionsUsed += bp.tf;
            }
        }

        // Ensure that every positional entry in this barrel is
        // accounted for by its postings, with no unused position data.
        CHECK(positionsUsed == b.positions.size());

        // Accumulate barrel statistics for final comparison
        // against the original inverted index.
        barrelPostings += b.postings.size();
        barrelPositions += b.positions.size();

        // Advance the expected word ID to the first word after
        // the current barrel's range.
        nextWord = static_cast<uint64_t>(entry.lastWordID) + 1;
    }

    // Final integrity checks across all generated barrels.
    // Verify that the complete word range is covered and that
    // aggregate posting and position counts match the original index.
    CHECK(nextWord == index.size());
    CHECK(barrelPostings == origPostings);
    CHECK(barrelPositions == origPositions);

    // All equivalence checks passed successfully.
    // Display a summary of the verified barrel contents.
    cout << "Barrel equivalence test passed.\n";
    cout << "Barrels: " << manifest.barrels.size() << '\n';
    cout << "Words verified: " << index.size() << '\n';
    cout << "Postings verified: " << barrelPostings << '\n';
    cout << "Positions verified: " << barrelPositions << '\n';
    return 0;
}
