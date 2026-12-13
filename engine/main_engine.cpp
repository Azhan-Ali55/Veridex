// Long-running search engine. Loads every index once, then answers one JSON
// request per line on stdin with one JSON response per line on stdout.
//
//   {"cmd":"ping"}
//   {"cmd":"search","q":"federal regulation","agency":"","limit":20}
//   {"cmd":"autocomplete","q":"fed"}
//   {"cmd":"quit"}
//
// Usage: search_engine <data_dir> [cache_MB=256]
// <data_dir> holds lexicon.txt, forward_index.bin, doc_store_data.jsonl,
// doc_store_offsets.idx and a barrels/ folder.

#include "ranker.hpp"
#include "lexicon.hpp"
#include "trie.hpp"
#include "doc_meta.hpp"
#include "json.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <exception>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

using json = nlohmann::json;
using namespace std;

namespace {

const char* typeName(uint8_t type) {
    switch (type) {
        case DocType::Rule: return "Rule";
        case DocType::ProposedRule: return "Proposed Rule";
        case DocType::Notice: return "Notice";
        case DocType::Presidential: return "Presidential";
        default: return "Other";
    }
}

json errorJson(const string& message) {
    json j;
    j["error"] = message;
    return j;
}

// Titles can contain odd bytes; replace invalid UTF-8 instead of throwing.
void reply(const json& j) {
    cout << j.dump(-1, ' ', false, json::error_handler_t::replace)
         << '\n' << flush;
}

double elapsedMs(const chrono::steady_clock::time_point& start) {
    const chrono::duration<double, milli> d =
        chrono::steady_clock::now() - start;
    return d.count();
}

json doSearch(const json& request, const Lexicon& lexicon, Ranker& ranker,
              const DocStore& documents) {

    const chrono::steady_clock::time_point start =
        chrono::steady_clock::now();

    const string query = request.value("q", string());
    const string agency = request.value("agency", string());
    const int limit = request.value("limit", 20);

    if (limit < 1 || limit > 100) {
        return errorJson("Limit must be between 1 and 100");
    }

    // Same query handling as the old search_api: unknown words are ignored.
    const vector<string> words = Lexicon::tokenize(query);
    vector<uint32_t> ids;

    for (size_t i = 0; i < words.size(); ++i) {
        const int id = lexicon.getId(words[i]);
        if (id >= 0) {
            ids.push_back(static_cast<uint32_t>(id));
        }
    }

    vector<SearchResult> results;
    string error;

    if (!ids.empty() && !ranker.rank(ids, results, error, agency)) {
        return errorJson("Ranking failed: " + error);
    }

    json out;
    out["query"] = query;
    out["total"] = results.size();
    out["results"] = json::array();

    const size_t count =
        results.size() < static_cast<size_t>(limit)
        ? results.size() : static_cast<size_t>(limit);

    for (size_t i = 0; i < count; ++i) {

        DocRecord doc;

        if (!documents.get(results[i].docID, doc)) {
            return errorJson("Failed to retrieve document");
        }

        json item;
        item["docID"] = results[i].docID;
        item["score"] = results[i].score;
        item["title"] = doc.title;
        item["abstract"] = doc.abstractText;
        item["url"] = doc.url;
        item["date"] = doc.date;
        item["type"] = typeName(doc.type);
        item["agencies"] = doc.agencies;
        out["results"].push_back(item);
    }

    out["ms"] = elapsedMs(start);
    return out;
}

json doAutocomplete(const json& request, Trie& trie) {

    const chrono::steady_clock::time_point start =
        chrono::steady_clock::now();

    string prefix = request.value("q", string());
    json out;
    out["suggestions"] = json::array();

    // Same rule as the old autocomplete: letters and digits only.
    for (size_t i = 0; i < prefix.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(prefix[i]);
        if (!isalnum(c)) {
            out["ms"] = elapsedMs(start);
            return out;
        }
        prefix[i] = static_cast<char>(tolower(c));
    }

    if (!prefix.empty()) {
        const vector<string> found = trie.autocomplete(prefix, 10);
        for (size_t i = 0; i < found.size(); ++i) {
            out["suggestions"].push_back(found[i]);
        }
    }

    out["ms"] = elapsedMs(start);
    return out;
}

} // namespace

int main(int argc, char* argv[]) {

    if (argc < 2 || argc > 3) {
        cerr << "Usage: " << argv[0] << " <data_dir> [cache_MB=256]\n";
        return 1;
    }

    const string dir = argv[1];
    double cacheMB = 256.0;

    if (argc == 3) {
        istringstream in(argv[2]);
        if (!(in >> cacheMB) || cacheMB <= 0) {
            cerr << "Cache size must be a positive number of MB.\n";
            return 1;
        }
    }

    const chrono::steady_clock::time_point start =
        chrono::steady_clock::now();

    Lexicon lexicon;
    if (!lexicon.load(dir + "/lexicon.txt")) {
        reply(errorJson("Failed to load lexicon"));
        return 1;
    }

    ForwardIndex forward;
    if (!forward.load(dir + "/forward_index.bin")) {
        reply(errorJson("Failed to load forward index"));
        return 1;
    }

    DocStore documents;
    if (!documents.load(dir + "/doc_store_data.jsonl",
                        dir + "/doc_store_offsets.idx")) {
        reply(errorJson("Failed to load document store: " + documents.error()));
        return 1;
    }

    BarrelManager barrels;
    string error;
    if (!barrels.open(dir + "/barrels",
                      static_cast<size_t>(cacheMB * 1024.0 * 1024.0), error)) {
        reply(errorJson("Failed to open barrels: " + error));
        return 1;
    }

    // The Trie is built once here, not on every keystroke.
    Trie trie;
    for (size_t i = 0; i < static_cast<size_t>(lexicon.size()); ++i) {
        const string word = lexicon.getWord(static_cast<int>(i));
        if (!word.empty()) {
            trie.insert(word);
        }
    }

        // Ranking metadata: loaded from a saved copy, or built once and saved.
    DocMetaTable meta;
    {
        string metaError;
        const string metaPath = dir + "/doc_meta.bin";

        if (!meta.load(metaPath, documents.size(), metaError)) {
            if (!meta.build(documents, metaError)) {
                reply(errorJson("Failed to build metadata table: " + metaError));
                return 1;
            }
            if (!meta.save(metaPath, metaError)) {
                cerr << "Warning: could not save " << metaPath
                     << ": " << metaError << '\n';
            }
        }
    }

    Ranker ranker(forward, barrels, documents);
    ranker.setMetadata(&meta);

    // First line tells the caller that startup is finished.
    json ready;
    ready["ready"] = true;
    ready["documents"] = forward.size();
    ready["words"] = lexicon.size();
    ready["barrels"] = barrels.barrelCount();
    ready["startupMs"] = elapsedMs(start);
    reply(ready);

    string line;

    while (getline(cin, line)) {

        if (!line.empty() && line[line.size() - 1] == '\r') {
            line.erase(line.size() - 1);
        }
        if (line.empty()) {
            continue;
        }

        try {
            const json request = json::parse(line, nullptr, false);

            if (request.is_discarded() || !request.is_object()) {
                reply(errorJson("Request is not valid JSON"));
                continue;
            }

            const string cmd = request.value("cmd", string());

            if (cmd == "search") {
                reply(doSearch(request, lexicon, ranker, documents));
            } else if (cmd == "autocomplete") {
                reply(doAutocomplete(request, trie));
            } else if (cmd == "ping") {
                json pong;
                pong["ok"] = true;
                reply(pong);
            } else if (cmd == "quit") {
                json bye;
                bye["bye"] = true;
                reply(bye);
                break;
            } else {
                reply(errorJson("Unknown command"));
            }
        } catch (const exception& e) {
            // One bad request must never kill the engine.
            reply(errorJson(string("Request failed: ") + e.what()));
        }
    }

    return 0;
}