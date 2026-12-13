// Long-running engine: one JSON request per stdin line, one JSON reply per stdout line.
// Commands: ping, search, autocomplete, add, quit.
// Usage: search_engine <data_dir> [cache_MB=256]

#include "ranker.hpp"
#include "lexicon.hpp"
#include "trie.hpp"
#include "json.hpp"

#include <cctype>
#include <chrono>
#include <cstdint>
#include <exception>
#include <fstream>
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

uint8_t typeCode(const string& name) {
    if (name == "Rule") return DocType::Rule;
    if (name == "Proposed Rule") return DocType::ProposedRule;
    if (name == "Notice") return DocType::Notice;
    if (name == "Presidential") return DocType::Presidential;
    return DocType::Other;
}

json errorJson(const string& message) {
    json j;
    j["error"] = message;
    return j;
}

void reply(const json& j) {
    cout << j.dump(-1, ' ', false, json::error_handler_t::replace) << '\n' << flush;
}

double elapsedMs(const chrono::steady_clock::time_point& start) {
    const chrono::duration<double, milli> d = chrono::steady_clock::now() - start;
    return d.count();
}

// Converts a JSON object into a document record. A title is required.
bool toDoc(const json& j, DocRecord& doc) {
    if (!j.is_object()) return false;
    doc.title = j.value("title", string());
    doc.abstractText = j.value("abstract", string());
    doc.body = j.value("body", string());
    doc.url = j.value("url", string());
    doc.date = j.value("date", 0);                 // YYYYMMDD
    doc.type = typeCode(j.value("type", string()));
    if (j.count("agencies")) doc.agencies = j["agencies"].get< vector<string> >();
    return !doc.title.empty();
}

// Indexes a document and offers its brand-new words to autocomplete.
void indexDoc(const DocRecord& doc, const Lexicon& lexicon, DeltaIndex& delta, Trie& trie) {
    const vector<string> fresh = delta.add(doc);
    for (size_t i = 0; i < fresh.size(); ++i) {
        if (lexicon.getId(fresh[i]) < 0) trie.insert(fresh[i]);
    }
}

// Handles the "add" command.
json doAdd(const json& request, const Lexicon& lexicon, DeltaIndex& delta, Trie& trie,
           const string& storePath, size_t mainDocs) {
    const chrono::steady_clock::time_point start = chrono::steady_clock::now();

    DocRecord doc;
    if (!request.count("doc") || !toDoc(request["doc"], doc))
        return errorJson("A document with a title is required");

    // Save to disk first, so an accepted document survives a restart.
    ofstream out(storePath.c_str(), ios::app);
    out << request["doc"].dump() << '\n' << flush;
    if (!out) return errorJson("Could not save the document");

    indexDoc(doc, lexicon, delta, trie);

    json result;
    result["added"] = true;
    result["docID"] = mainDocs + delta.size() - 1;
    result["ms"] = elapsedMs(start);
    return result;
}

json doSearch(const json& request, const Lexicon& lexicon, Ranker& ranker,
              const DocStore& documents, const DeltaIndex& delta) {
    const chrono::steady_clock::time_point start = chrono::steady_clock::now();

    const string query = request.value("q", string());
    const string agency = request.value("agency", string());
    const int limit = request.value("limit", 20);

    if (limit < 1 || limit > 100) return errorJson("Limit must be between 1 and 100");

    // Unknown words keep a dummy ID, because added documents may contain them.
    const vector<string> words = Lexicon::tokenize(query);
    vector<uint32_t> ids;
    for (size_t i = 0; i < words.size(); ++i) {
        const int id = lexicon.getId(words[i]);
        ids.push_back(id >= 0 ? static_cast<uint32_t>(id) : 0xFFFFFFFFu);
    }

    vector<SearchResult> results;
    string error;
    if (!ids.empty() && !ranker.rank(ids, results, error, agency, &words))
        return errorJson("Ranking failed: " + error);

    json out;
    out["query"] = query;
    out["total"] = results.size();
    out["results"] = json::array();

    for (size_t i = 0; i < results.size() && i < static_cast<size_t>(limit); ++i) {
        DocRecord doc;
        const bool added = results[i].docID >= documents.size();

        if (added) doc = delta.doc(results[i].docID - documents.size());
        else if (!documents.get(results[i].docID, doc))
            return errorJson("Failed to retrieve document");

        json item;
        item["docID"] = results[i].docID;
        item["score"] = results[i].score;
        item["title"] = doc.title;
        item["abstract"] = doc.abstractText;
        item["url"] = doc.url;
        item["date"] = doc.date;
        item["type"] = typeName(doc.type);
        item["agencies"] = doc.agencies;
        item["added"] = added;
        out["results"].push_back(item);
    }

    out["ms"] = elapsedMs(start);
    return out;
}

json doAutocomplete(const json& request, Trie& trie) {
    const chrono::steady_clock::time_point start = chrono::steady_clock::now();

    string prefix = request.value("q", string());
    json out;
    out["suggestions"] = json::array();

    // Letters and digits only.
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
        for (size_t i = 0; i < found.size(); ++i) out["suggestions"].push_back(found[i]);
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

    const chrono::steady_clock::time_point start = chrono::steady_clock::now();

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
    if (!documents.load(dir + "/doc_store_data.jsonl", dir + "/doc_store_offsets.idx")) {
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

    Trie trie;
    for (size_t i = 0; i < static_cast<size_t>(lexicon.size()); ++i) {
        const string word = lexicon.getWord(static_cast<int>(i));
        if (!word.empty()) trie.insert(word);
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
            if (!meta.save(metaPath, metaError))
                cerr << "Warning: could not save " << metaPath << ": " << metaError << '\n';
        }
    }

    // Reload documents added in earlier runs.
    DeltaIndex delta;
    const string addedPath = dir + "/added_docs.jsonl";
    {
        ifstream in(addedPath.c_str());
        string saved;
        while (getline(in, saved)) {
            try {
                DocRecord doc;
                if (toDoc(json::parse(saved), doc)) indexDoc(doc, lexicon, delta, trie);
            } catch (const exception& e) {
                cerr << "Skipped a damaged added document: " << e.what() << '\n';
            }
        }
    }

    Ranker ranker(forward, barrels, documents);
    ranker.setMetadata(&meta);
    ranker.setDelta(&delta);

    json ready;
    ready["ready"] = true;
    ready["documents"] = forward.size();
    ready["added"] = delta.size();
    ready["words"] = lexicon.size();
    ready["barrels"] = barrels.barrelCount();
    ready["startupMs"] = elapsedMs(start);
    reply(ready);

    string line;
    while (getline(cin, line)) {
        if (!line.empty() && line[line.size() - 1] == '\r') line.erase(line.size() - 1);
        if (line.empty()) continue;

        try {
            const json request = json::parse(line, nullptr, false);
            if (request.is_discarded() || !request.is_object()) {
                reply(errorJson("Request is not valid JSON"));
                continue;
            }

            const string cmd = request.value("cmd", string());

            if (cmd == "search") {
                reply(doSearch(request, lexicon, ranker, documents, delta));
            } else if (cmd == "autocomplete") {
                reply(doAutocomplete(request, trie));
            } else if (cmd == "add") {
                reply(doAdd(request, lexicon, delta, trie, addedPath, forward.size()));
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