
#include "ranker.hpp"
#include "lexicon.hpp"

#include <cmath>
#include <iostream>
#include <string>
#include <vector>

int main(int argc, char* argv[]) {
    // Allow a query and optional agency from the command line.
    std::string queryText = argc > 1 ? argv[1] : "climate change";
    std::string agency = argc > 2 ? argv[2] : "";

    Lexicon lexicon;
    if (!lexicon.load("lexicon.txt")) {
        std::cout << "Failed to load lexicon.\n";
        return 1;
    }

    ForwardIndex forward;
    if (!forward.load("forward_index.bin")) {
        std::cout << "Failed to load forward index.\n";
        return 1;
    }

    DocStore documents;
    if (!documents.load("sample/doc_store_data.jsonl",
                        "sample/doc_store_offsets.idx")) {
        std::cout << "Failed to load document store: "
                  << documents.error() << "\n";
        return 1;
    }

    BarrelManager barrels;
    std::string error;

    if (!barrels.open("sample/sample_barrels", 256 * 1024 * 1024, error)) {
        std::cout << "Failed to open barrels: " << error << "\n";
        return 1;
    }

    // Convert query words into Lexicon word IDs.
    std::vector<std::string> words = Lexicon::tokenize(queryText);
    std::vector<std::uint32_t> queryIDs;

    for (std::size_t i = 0; i < words.size(); ++i) {
        int id = lexicon.getId(words[i]);

        if (id >= 0)
            queryIDs.push_back(static_cast<std::uint32_t>(id));
    }

    if (queryIDs.empty()) {
        std::cout << "No query words were found in the lexicon.\n";
        return 0;
    }

    // Run the ranker.
    Ranker ranker(forward, barrels, documents);
    std::vector<SearchResult> results;

    if (!ranker.rank(queryIDs, results, error, agency)) {
        std::cout << "Ranking failed: " << error << "\n";
        return 1;
    }

    std::cout << "\nQuery: " << queryText << "\n";
    if (!agency.empty())
        std::cout << "Agency filter/bonus: " << agency << "\n";

    std::cout << "Results found: " << results.size() << "\n\n";

    bool passed = true;

    for (std::size_t i = 0; i < results.size(); ++i) {
        const SearchResult& result = results[i];

        std::cout << "Rank " << i + 1
                  << " | Doc ID: " << result.docID
                  << " | Score: " << result.score << "\n";

        if (result.docID >= documents.size() ||
            !std::isfinite(result.score)) {
            passed = false;
        }

        if (i > 0 && results[i - 1].score < result.score)
            passed = false;
    }

    std::cout << "\n";

    if (passed) {
        std::cout << "PASS: Ranker returned valid, sorted results.\n";
        return 0;
    }

    std::cout << "FAIL: Invalid document ID, score, or result ordering.\n";
    return 1;
}
