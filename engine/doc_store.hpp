#ifndef DOC_STORE_HPP
#define DOC_STORE_HPP

#include <cstdint>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

struct DocType {
    enum Value { Rule, ProposedRule, Notice, Presidential, Other };
};

// Holds the fields needed later for displaying and ranking a document.
struct DocRecord {
    std::string documentNumber, title, abstractText, url, body;
    std::int32_t date;       // Stored as YYYYMMDD.
    std::uint8_t type;
    std::uint32_t pageLength;
    std::vector<std::string> agencies;

    DocRecord() : date(0), type(DocType::Other), pageLength(0) {}
};

struct DocStoreBuildStats {
    std::uint64_t documents, badLines;
    DocStoreBuildStats() : documents(0), badLines(0) {}
};

class DocStore {
public:
    DocStore();

    // Converts one JSONL line into a DocRecord.
    // withBody = false skips the (expensive) body cleaning; use it when only
    // metadata is needed (ranking tables, result lists).
    static bool parseLine(const std::string& line, DocRecord& out, bool withBody = true);

    // Builds a data file and an index containing each document's byte offset.
    bool build(const std::string& docsPath,
               const std::string& dataPath,
               const std::string& idxPath);

    // Loads the offsets so documents can be accessed directly by docID.
    bool load(const std::string& dataPath, const std::string& idxPath);

    // Reads and parses the document at the requested docID.
    // Safe to call from several threads (the file read is serialised).
    bool get(std::uint32_t docID, DocRecord& out, bool withBody = true) const;

    std::size_t size() const;
    const DocStoreBuildStats& stats() const;
    const std::string& error() const;

private:
    mutable std::ifstream dataFile_;
    mutable std::mutex fileMutex_;
    std::vector<std::uint64_t> offsets_; // offsets_[docID] gives its starting byte.
    DocStoreBuildStats stats_;
    std::string error_;
};

#endif

