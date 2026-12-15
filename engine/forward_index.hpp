// ForwardIndex implementation.
// Builds a per-document word-frequency index using the Lexicon.
// Stores entries in a contiguous array for efficient access.
// Supports building, saving, loading and retrieving term frequencies.
// See forward_index.hpp for the interface and file-format details.


#ifndef FORWARD_INDEX_HPP
#define FORWARD_INDEX_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

class Lexicon;

class ForwardIndex {
public:
    // A wordID and its frequency in a document.
    struct Entry {
        std::uint32_t wordID;
        std::uint32_t tf;
    };

    // Read-only view of a document's entries, sorted by wordID.
    class TermList {
    public:
        TermList(const Entry* first, std::size_t count)
            : first_(first), count_(count) {}

        const Entry* begin() const { return first_; }
        const Entry* end() const { return first_ + count_; }
        std::size_t size() const { return count_; }
        bool empty() const { return count_ == 0; }
        const Entry& operator[](std::size_t i) const { return first_[i]; }

    private:
        const Entry* first_;
        std::size_t count_;
    };

    // Statistics collected during index construction.
    struct BuildStats {
        std::size_t documents = 0;
        std::size_t badLines = 0;
        std::size_t lexiconMisses = 0;
    };

    ForwardIndex();

    // Build the index from a JSONL corpus using an existing Lexicon.
    bool build(const std::string& docsPath, const Lexicon& lexicon);

    // Return statistics from the most recent build.
    const BuildStats& stats() const { return stats_; }

    // Return the number of indexed documents.
    std::size_t size() const { return docLengths_.size(); }

    // Return the total number of stored entries.
    std::size_t entryCount() const { return entries_.size(); }

    // Return a document's terms, sorted by wordID.
    TermList get(std::uint32_t docID) const;

    // Return the total number of tokens in a document.
    std::uint32_t docLength(std::uint32_t docID) const;

    // Return a word's frequency in a document, or 0 if absent.
    std::uint32_t termFrequency(std::uint32_t docID,
                                std::uint32_t wordID) const;

    // Save the index to a binary file.
    bool save(const std::string& path) const;

    // Load and validate an existing binary index.
    bool load(const std::string& path);

    // Reads only the header and the per-document table (a few hundred KB),
    // which is all the ranker needs (document lengths). The result answers
    // size() and docLength() but not get()/termFrequency().
    bool loadLengths(const std::string& path);

private:
    std::vector<Entry>         entries_;     // All entries grouped by document.
    std::vector<std::uint64_t> offsets_;     // Document boundaries in entries_.
    std::vector<std::uint32_t> docLengths_;  // Token count per document.
    BuildStats                 stats_;
};

#endif // FORWARD_INDEX_HPP
