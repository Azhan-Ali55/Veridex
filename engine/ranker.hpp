#ifndef RANKER_HPP
#define RANKER_HPP

#include "barrel_manager.hpp"
#include "delta_index.hpp"
#include "doc_meta.hpp"
#include "doc_store.hpp"
#include "forward_index.hpp"

#include <cstdint>
#include <string>
#include <vector>

struct SearchResult {
    std::uint32_t docID;
    double score;

    SearchResult(std::uint32_t id = 0, double s = 0.0)
        : docID(id), score(s) {}
};

class Ranker {
public:
    Ranker(const ForwardIndex& forward, BarrelManager& barrels, const DocStore& documents);

    void setMetadata(const DocMetaTable* meta) { meta_ = meta; }  // in-memory metadata
    void setDelta(const DeltaIndex* delta) { delta_ = delta; }    // runtime documents

    // words (optional) runs parallel to queryWordIDs and is needed to search added documents.
    bool rank(const std::vector<std::uint32_t>& queryWordIDs, std::vector<SearchResult>& results,
              std::string& error, const std::string& agency = "",
              const std::vector<std::string>* words = NULL);

private:
    const ForwardIndex& forward_;
    BarrelManager& barrels_;
    const DocStore& documents_;
    double averageLength_;
    const DocMetaTable* meta_;
    const DeltaIndex* delta_;
    double proximityBonus(
        const std::vector<std::vector<std::uint32_t> >& positions) const;
    double metadataBonus(const DocRecord& document,
                         const std::string& agency) const;
    double metadataBonusFields(std::int32_t date, std::uint8_t type,
                               const std::vector<std::string>& agencies,
                               const std::string& agency) const;
};

#endif