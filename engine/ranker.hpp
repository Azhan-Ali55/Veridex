#ifndef RANKER_HPP
#define RANKER_HPP

#include "delta_index.hpp"
#include "doc_meta.hpp"
#include "doc_store.hpp"
#include "forward_index.hpp"
#include "lexicon.hpp"
#include "mapped_index.hpp"

#include <cstdint>
#include <string>
#include <vector>

struct SearchResult {
    std::uint32_t docID;
    double score;

    SearchResult(std::uint32_t id = 0, double s = 0.0) : docID(id), score(s) {}
};

// Optional restrictions on the result set. Every active field must match.
struct SearchFilter {
    std::string agency;               // case-insensitive substring of an agency name
    int type;                         // a DocType value, or -1 for any
    std::int32_t dateFrom, dateTo;    // YYYYMMDD, inclusive; 0 = unbounded

    SearchFilter() : type(-1), dateFrom(0), dateTo(0) {}
    bool active() const { return !agency.empty() || type >= 0 || dateFrom > 0 || dateTo > 0; }
};

// Semantic search: one group per query word. A document must match every
// group, and a group is matched by the word itself or by any related word.
struct QueryGroup {
    std::string word;
    std::vector<std::string> related;   // nearest neighbours of `word`
    std::vector<float> similarity;      // parallel to `related`, in (0, 1]
};

struct SearchOutput {
    std::vector<SearchResult> top;      // best `keep` results, best first
    std::size_t total;                  // all documents that matched
    std::vector<std::string> missing;   // query words that occur in no document
    bool relaxed;                       // semantic only: one group was not required

    SearchOutput() : total(0), relaxed(false) {}
};

// Ranking = BM25 over title/abstract/body frequency (title x3, abstract x2)
//         + a proximity bonus for query words that occur near each other
//         + a metadata bonus (document type, recency of the publication date).
// All searches are read-only and may run concurrently; the caller must not
// modify the DeltaIndex while a search is running (the engine uses a
// shared/exclusive lock for that).
class Ranker {
public:
    Ranker(const ForwardIndex& lengths, MappedIndex& index, const DocMetaTable& meta,
           const Lexicon& lexicon);

    void setDelta(const DeltaIndex* delta) { delta_ = delta; }

    // Keyword search: a document is returned only if it contains EVERY word.
    // Words must already be normalised (Lexicon::tokenize).
    bool searchAnd(const std::vector<std::string>& words, const SearchFilter& filter,
                   std::size_t keep, SearchOutput& out, std::string& error) const;

    // Semantic search (query expansion over precomputed neighbours).
    bool searchSemantic(const std::vector<QueryGroup>& groups, const SearchFilter& filter,
                        std::size_t keep, SearchOutput& out, std::string& error) const;

    static bool matches(const SearchFilter& filter, const std::string& filterAgencyLower,
                        std::int32_t date, std::uint8_t type,
                        const std::vector<std::string>& agenciesLower);

private:
    const ForwardIndex& lengths_;
    MappedIndex& index_;
    const DocMetaTable& meta_;
    const Lexicon& lexicon_;
    const DeltaIndex* delta_;
    double averageLength_;
    int referenceYear_;

    double bm25(double idf, std::uint32_t titleTF, std::uint32_t abstractTF, double bodyTF,
                double length, double average) const;
    double metadataBonus(std::int32_t date, std::uint8_t type) const;
    bool checkCounts(std::string& error) const;
};

#endif
