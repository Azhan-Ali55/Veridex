
#include "../engine/doc_store.hpp"
#include <iostream>
#include <cstdint>

int main() {
    DocStore store;

    // Test 1: Build the data file and offset index.
    if (!store.build("sample/sample_500.jsonl",
                     "sample/doc_store_data.jsonl",
                     "sample/doc_store_offsets.idx")) {
        std::cout << "Build failed: " << store.error() << '\n';
        return 1;
    }

    std::cout << "Build successful!\n";
    std::cout << "Valid documents: " << store.stats().documents << '\n';
    std::cout << "Invalid lines: " << store.stats().badLines << '\n';

    // Test 2: Load the files for document retrieval.
    if (!store.load("sample/doc_store_data.jsonl",
                    "sample/doc_store_offsets.idx")) {
        std::cout << "Load failed: " << store.error() << '\n';
        return 1;
    }

    std::cout << "\nLoad successful!\n";
    std::cout << "Documents stored: " << store.size() << '\n';

    // Test 3: Retrieve every document without printing its contents.
    for (std::uint32_t id = 0; id < store.size(); ++id) {
        DocRecord doc;

        if (!store.get(id, doc)) {
            std::cout << "Failed to retrieve docID " << id << '\n';
            return 1;
        }
    }

    std::cout << "\nAll " << store.size()
              << " documents retrieved successfully!\n";

    // Test 4: An ID equal to the document count is outside the valid range.
    DocRecord invalidDoc;
    std::uint32_t invalidID = static_cast<std::uint32_t>(store.size());

    if (store.get(invalidID, invalidDoc)) {
        std::cout << "ERROR: Invalid docID was accepted!\n";
        return 1;
    }

    std::cout << "Invalid docID test passed!\n";
    std::cout << "\nAll tests passed!\n";

    return 0;
}
