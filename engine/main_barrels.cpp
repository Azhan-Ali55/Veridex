
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <string>

#include "barrel_builder.hpp"
#include "inverted_index.hpp"

using namespace std;

// Converts bytes into megabytes for readable memory and storage reporting.
static double mb(uint64_t bytes) {
    return bytes / (1024.0 * 1024.0);
}

int main(int argc, char* argv[]) {
    // Validate the number of command-line arguments.
    // The program requires an input index and an output directory.
    // An optional third argument specifies the target barrel size in MB.
    if (argc < 3 || argc > 4) {
        cerr << "Usage: " << argv[0] << " <inverted_index.bin>" << " <barrel_output_dir>"
            << " [target_barrel_MB=32]\n";
        return 1;
    }

    // Read the requested barrel size.
    // Use 32 MB as the default when no target size is provided.
    const double targetMB = (argc == 4) ? atof(argv[3]) : 32.0;

    // Ensure that the target barrel size is positive.
    if (targetMB <= 0) {
        cerr << "Target size must be positive.\n";
        return 1;
    }

    // Convert the target size from megabytes to bytes,
    // since the barrel builder operates using byte-based sizes.
    const size_t target = static_cast<size_t>(targetMB * 1024.0 * 1024.0);

    // Load the serialized inverted index from the specified input file.
    // Barrel construction operates on this in-memory index.
    InvertedIndex index;

    if (!index.load(argv[1])) {
        cerr << "Could not load inverted index.\n";
        return 1;
    }

    // Record the process's peak memory usage after loading the index.
    // This provides a baseline for evaluating memory consumption
    // during the barrel-building process.
    const uint64_t peakAfterLoad = peakMemoryBytes();

    // Structures used to collect barrel-building statistics,
    // detailed storage information, and potential error messages.
    BuildStats stats;
    BuildDetails details;
    string error;

    // Divide the inverted index into disk-based barrel files.
    // The builder also generates a manifest containing metadata
    // about the generated barrels.
    if (!buildBarrels(index, argv[2], target, stats, error, &details)) {
        cerr << "Barrel build failed: " << error << '\n';
        return 1;
    }

    // Capture the process's peak memory usage after barrel construction.
    // Note that peak memory is cumulative and represents the highest
    // recorded usage since the process started.
    const uint64_t peakAfterBuild = peakMemoryBytes();

    // Configure fixed-point formatting for consistent numerical output.
    cout << fixed << setprecision(2);

    // Display general information about the completed barrel build.
    cout << "Barrels written to " << argv[2] << '\n';
    cout << "Target barrel size   : " << targetMB << " MB\n";

    // Report the number of indexed words and generated barrel files.
    cout << "Words                : " << details.wordCount << '\n';
    cout << "Barrels              : " << stats.barrelCount << '\n';

    // Report barrels that exceeded the configured target size.
    // This can happen when a single word's posting list is larger
    // than the target and therefore cannot be split across barrels.
    cout << "Oversized barrels    : " << details.oversizedBarrels << '\n';

    // Report the total number of postings and positional entries
    // stored across all generated barrels.
    cout << "Postings             : " << stats.totalPostings << '\n';
    cout << "Positions            : " << stats.totalPositions << '\n';

    // Display aggregate disk usage and the minimum/maximum barrel sizes.
    cout << "Total disk size      : " << mb(stats.totalBytes) << " MB\n";

    cout << "Barrel size min/max  : " << mb(details.minBarrelBytes) << " / " << mb(details.maxBarrelBytes) << " MB\n";

    // Report the total time required to construct the barrels.
    cout << "Build time           : " << stats.seconds << " s\n";

    // Display peak process memory measurements at both stages.
    // These values help evaluate the memory overhead of barrel construction.
    cout << "Peak memory (index loaded) : " << mb(peakAfterLoad) << " MB\n";
    cout << "Peak memory (after build)  : " << mb(peakAfterBuild) << " MB\n";

    // Print the size of every generated barrel individually.
    // This makes it easier to inspect how evenly the inverted index
    // has been distributed across the output files.
    cout << "\nPer-barrel sizes (MB):\n";
    for (size_t i = 0; i < details.barrelBytes.size(); ++i) {
        cout << "  barrel " << i << ": " << mb(details.barrelBytes[i]) << '\n';
    }

    // Indicate successful completion.
    return 0;
}
