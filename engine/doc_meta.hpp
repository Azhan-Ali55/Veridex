#ifndef DOC_META_HPP
#define DOC_META_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "doc_store.hpp"

// The few fields the ranker needs, kept in memory so ranking never has to
// read whole documents from disk.
struct DocMeta {
    std::int32_t date;
    std::uint8_t type;
    std::vector<std::string> agencies;
    std::vector<std::string> agenciesLower;  // for case-insensitive filtering

    DocMeta() : date(0), type(DocType::Other) {}
};

class DocMetaTable {
public:
    // Reads every document once (slow). Use load() when a saved copy exists.
    bool build(const DocStore& documents, std::string& error);

    // Saves to <path>.tmp, then moves it into place.
    bool save(const std::string& path, std::string& error) const;

    // Fails if the file is missing, damaged, or not for expectedDocs documents.
    // The table is left untouched on failure.
    bool load(const std::string& path, std::size_t expectedDocs,
              std::string& error);

    std::size_t size() const { return meta_.size(); }
    const DocMeta& get(std::uint32_t docID) const { return meta_.at(docID); }

private:
    std::vector<DocMeta> meta_;
};

#endif