
#include "ranker.hpp"
#include "lexicon.hpp"

#include <iostream>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>
#include <cstdint>

static std::string escapeJson(const std::string& value) {
    std::ostringstream out;
    for (std::size_t i = 0; i < value.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(value[i]);

        if (c == '"') out << "\\\"";
        else if (c == '\\') out << "\\\\";
        else if (c == '\n') out << "\\n";
        else if (c == '\r') out << "\\r";
        else if (c == '\t') out << "\\t";
        else if (c < 32) {
            out << "\\u"
                << std::hex << std::setw(4) << std::setfill('0')
                << static_cast<int>(c) << std::dec;
        } else {
            out << static_cast<char>(c);
        }
    }

    return out.str();
}

static const char* typeName(std::uint8_t type) {
    switch (type) {
        case DocType::Rule: return "Rule";
        case DocType::ProposedRule: return "Proposed Rule";
        case DocType::Notice: return "Notice";
        case DocType::Presidential: return "Presidential";
        default: return "Other";
    }
}

static void printError(const std::string& message) {
    std::cout << "{\"error\":\"" << escapeJson(message) << "\"}\n";
}

int main(int argc, char* argv[]) {
    if (argc < 2 || argc > 4) {
        printError("Usage: search_api <query> [agency] [limit]");
        return 1;
    }

    std::string query = argv[1];
    std::string agency = argc >= 3 ? argv[2] : "";
    std::size_t limit = 20;

    if (argc == 4) {
        try {
            std::size_t used = 0;
            limit = static_cast<std::size_t>(std::stoul(argv[3], &used));

            if (used != std::string(argv[3]).size() ||
                limit == 0 || limit > 100) {
                printError("Limit must be between 1 and 100");
                return 1;
            }
        } catch (...) {
            printError("Invalid result limit");
            return 1;
        }
    }

    Lexicon lexicon;
    if (!lexicon.load("lexicon.txt")) {
        printError("Failed to load lexicon");
        return 1;
    }

    ForwardIndex forward;
    if (!forward.load("forward_index.bin")) {
        printError("Failed to load forward index");
        return 1;
    }

    DocStore documents;
    if (!documents.load("sample/doc_store_data.jsonl",
                        "sample/doc_store_offsets.idx")) {
        printError("Failed to load document store: " + documents.error());
        return 1;
    }

    BarrelManager barrels;
    std::string error;

    if (!barrels.open("sample/sample_barrels",
                      256 * 1024 * 1024, error)) {
        printError("Failed to open barrels: " + error);
        return 1;
    }

    std::vector<std::string> words = Lexicon::tokenize(query);
    std::vector<std::uint32_t> queryIDs;

    for (std::size_t i = 0; i < words.size(); ++i) {
        int id = lexicon.getId(words[i]);

        if (id >= 0)
            queryIDs.push_back(static_cast<std::uint32_t>(id));
    }

    Ranker ranker(forward, barrels, documents);
    std::vector<SearchResult> results;

    if (!queryIDs.empty() &&
        !ranker.rank(queryIDs, results, error, agency)) {
        printError("Ranking failed: " + error);
        return 1;
    }

    std::cout << "{\"query\":\"" << escapeJson(query)
              << "\",\"total\":" << results.size()
              << ",\"results\":[";

    std::size_t count = results.size() < limit
                      ? results.size() : limit;

    for (std::size_t i = 0; i < count; ++i) {
        DocRecord doc;

        if (!documents.get(results[i].docID, doc)) {
            printError("Failed to retrieve document");
            return 1;
        }

        if (i > 0) std::cout << ",";

        std::cout << "{"
                  << "\"docID\":" << results[i].docID << ","
                  << "\"score\":" << std::setprecision(10)
                  << results[i].score << ","
                  << "\"title\":\"" << escapeJson(doc.title) << "\","
                  << "\"abstract\":\"" << escapeJson(doc.abstractText) << "\","
                  << "\"url\":\"" << escapeJson(doc.url) << "\","
                  << "\"date\":" << doc.date << ","
                  << "\"type\":\"" << typeName(doc.type) << "\","
                  << "\"agencies\":[";

        for (std::size_t j = 0; j < doc.agencies.size(); ++j) {
            if (j > 0) std::cout << ",";
            std::cout << "\"" << escapeJson(doc.agencies[j]) << "\"";
        }

        std::cout << "]}";
    }

    std::cout << "]}\n";
    return 0;
}
