// Ranker smoke test on a built index folder.
//   test_ranker <index_dir> [query words...]
// Checks that results are valid, sorted, finite, and that every result really
// contains every query word (AND semantics), using the barrels directly.
#include "ranker.hpp"

#include <cmath>
#include <iostream>
#include <string>
#include <vector>

int main(int argc, char* argv[]) {
    if (argc < 2) { std::cout << "Usage: test_ranker <index_dir> [query]\n"; return 2; }
    const std::string dir = argv[1];
    std::string text;
    for (int i = 2; i < argc; ++i) text += std::string(i > 2 ? " " : "") + argv[i];
    if (text.empty()) text = "federal government regulation";

    Lexicon lexicon;
    ForwardIndex lengths;
    DocStore documents;
    MappedIndex index;
    DocMetaTable meta;
    std::string error;
    if (!lexicon.load(dir + "/lexicon.txt") || !lengths.loadLengths(dir + "/forward_index.bin") ||
        !documents.load(dir + "/doc_store_data.jsonl", dir + "/doc_store_offsets.idx") ||
        !index.open(dir + "/barrels", 256u << 20, error) ||
        !(meta.load(dir + "/doc_meta.bin", documents.size(), error) || meta.build(documents, error))) {
        std::cout << "FAIL: could not open the index: " << error << "\n";
        return 1;
    }

    const std::vector<std::string> words = Lexicon::tokenize(text);
    Ranker ranker(lengths, index, meta, lexicon);
    SearchOutput out;
    if (!ranker.searchAnd(words, SearchFilter(), 1000, out, error)) { std::cout << "FAIL: " << error << "\n"; return 1; }
    std::cout << "Query: " << text << "\nMatches: " << out.total << "\n";

    bool passed = out.top.size() <= out.total;
    for (size_t i = 0; i < out.top.size(); ++i) {
        const SearchResult& r = out.top[i];
        if (i < 5) std::cout << "  " << i + 1 << ". doc " << r.docID << "  score " << r.score << "\n";
        if (r.docID >= documents.size() || !std::isfinite(r.score)) passed = false;
        if (i > 0 && out.top[i - 1].score < r.score) passed = false;
        for (size_t w = 0; w < words.size(); ++w) {
            const int id = lexicon.getId(words[w]);
            MappedPostings p = index.getPostings(id, error);
            const size_t at = p.lowerBound(r.docID, 0);
            if (id < 0 || at >= p.size() || p[at].docID != r.docID) passed = false;   // AND violated
        }
    }
    std::cout << (passed ? "PASS: valid, sorted results that contain every query word.\n"
                         : "FAIL: invalid document, score, ordering or missing query word.\n");
    return passed ? 0 : 1;
}
