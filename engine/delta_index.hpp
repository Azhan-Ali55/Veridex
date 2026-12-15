#ifndef DELTA_INDEX_HPP
#define DELTA_INDEX_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "doc_store.hpp"
#include "lexicon.hpp"

// Documents added while the engine is running. The barrels are never touched.
class DeltaIndex {
public:
    struct Posting {
        std::uint32_t local, titleTF, abstractTF;   // local = 0 for the first new document
        std::vector<std::uint32_t> positions;       // tf == positions.size()
        Posting() : local(0), titleTF(0), abstractTF(0) {}
    };
    typedef std::vector<Posting> Postings;

    DeltaIndex() : totalLength_(0) {}

    // A tokenised document, ready to be committed. Building it touches no shared
    // state, so callers can do it without holding any lock.
    struct Prepared {
        std::unordered_map<std::string, Posting> terms;
        std::uint32_t length;
        DocRecord doc;
        Prepared() : length(0) {}
    };

    static Prepared prepare(const DocRecord& doc) {
        Prepared out;
        out.doc = doc;
        std::uint32_t position = 0;
        const std::string* fields[3] = { &doc.title, &doc.abstractText, &doc.body };
        for (int f = 0; f < 3; ++f) {
            const std::vector<std::string> words = Lexicon::tokenize(*fields[f]);
            for (std::size_t i = 0; i < words.size(); ++i) {
                Posting& p = out.terms[words[i]];
                if (f == 0) ++p.titleTF;
                if (f == 1) ++p.abstractTF;
                p.positions.push_back(position++);
            }
        }
        out.length = position;
        return out;
    }

    // Publishes a prepared document (fast: no tokenising). Returns the words not
    // seen in earlier additions. The caller must hold exclusive access.
    std::vector<std::string> commit(Prepared& prepared) {
        std::vector<std::string> fresh;
        for (std::unordered_map<std::string, Posting>::iterator it = prepared.terms.begin();
             it != prepared.terms.end(); ++it) {
            it->second.local = static_cast<std::uint32_t>(docs_.size());
            Postings& list = postings_[it->first];
            if (list.empty()) fresh.push_back(it->first);
            list.push_back(it->second);
        }
        docs_.push_back(prepared.doc);
        lengths_.push_back(prepared.length);
        totalLength_ += prepared.length;
        return fresh;
    }

    // Indexes one document and returns the words not seen in earlier additions.
    std::vector<std::string> add(const DocRecord& doc) {
        Prepared p = prepare(doc);
        return commit(p);
    }

    // NULL if no added document contains the word.
    const Postings* find(const std::string& word) const {
        std::unordered_map<std::string, Postings>::const_iterator it = postings_.find(word);
        return it == postings_.end() ? NULL : &it->second;
    }

    std::size_t size() const { return docs_.size(); }
    const DocRecord& doc(std::size_t local) const { return docs_.at(local); }
    std::uint32_t length(std::size_t local) const { return lengths_.at(local); }
    double totalLength() const { return totalLength_; }

private:
    std::unordered_map<std::string, Postings> postings_;
    std::vector<DocRecord> docs_;
    std::vector<std::uint32_t> lengths_;
    double totalLength_;
};

#endif