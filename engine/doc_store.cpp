#include "doc_store.hpp"
#include "lexicon.hpp"
#include "json.hpp"
#include <cstdio>
#include <limits>
#include <utility>
namespace {
using json = nlohmann::json;
std::string stringField(const json& obj, const char* key) {
    json::const_iterator it = obj.find(key);
    return (it != obj.end() && it->is_string()) ? it->get<std::string>() : "";
}
std::uint8_t documentType(const std::string& type) {
    if (type == "Rule") return DocType::Rule;
    if (type == "Proposed Rule") return DocType::ProposedRule;
    if (type == "Notice") return DocType::Notice;
    if (type == "Presidential Document") return DocType::Presidential;
    return DocType::Other;
}
std::int32_t documentDate(const std::string& s) {
    if (s.size() != 10 || s[4] != '-' || s[7] != '-') return 0;
    int value = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (i == 4 || i == 7) continue;
        if (s[i] < '0' || s[i] > '9') return 0;
        value = value * 10 + s[i] - '0';
    }
    int year = value / 10000;
    int month = (value / 100) % 100;
    int day = value % 100;
    if (month < 1 || month > 12 || day < 1 || day > 31) return 0;
    return year * 10000 + month * 100 + day;
}
bool replaceFile(const std::string& temp, const std::string& target) {
    if (std::rename(temp.c_str(), target.c_str()) == 0) return true;
    std::remove(target.c_str()); // Windows replacement
    return std::rename(temp.c_str(), target.c_str()) == 0;
}
}
//  Construction and JSON parsing 
DocStore::DocStore() {}
bool DocStore::parseLine(const std::string& line, DocRecord& out, bool withBody) {
    json obj = json::parse(line, nullptr, false);
    if (obj.is_discarded() || !obj.is_object()) return false;
    DocRecord r;
    r.documentNumber = stringField(obj, "document_number");
    r.title          = stringField(obj, "title");
    r.abstractText   = stringField(obj, "abstract");
    r.url            = stringField(obj, "html_url");
    if (withBody) r.body = Lexicon::cleanBody(stringField(obj, "text"));
    r.type           = documentType(stringField(obj, "type"));
    r.date           = documentDate(stringField(obj, "publication_date"));
    json::const_iterator page = obj.find("page_length");
    if (page != obj.end() && page->is_number_integer()) {
        std::int64_t n = page->get<std::int64_t>();
        if (n >= 0 && static_cast<std::uint64_t>(n) <=
                      std::numeric_limits<std::uint32_t>::max())
            r.pageLength = static_cast<std::uint32_t>(n);
    }
    json::const_iterator agencies = obj.find("agency_names");
    if (agencies != obj.end() && agencies->is_array()) {
        for (json::const_iterator it = agencies->begin();
             it != agencies->end(); ++it)
            if (it->is_string())
                r.agencies.push_back(it->get<std::string>());
    }
    out = r;
    return true;
}
// Build the data file and offset index 
bool DocStore::build(const std::string& docsPath,
                     const std::string& dataPath,
                     const std::string& idxPath) {
    stats_ = DocStoreBuildStats();
    error_.clear();
    std::ifstream input(docsPath.c_str());
    if (!input) {
        error_ = "Cannot open input: " + docsPath;
        return false;
    }
    const std::string dataTmp = dataPath + ".tmp";
    const std::string idxTmp = idxPath + ".tmp";
    std::ofstream data(dataTmp.c_str(), std::ios::binary);
    if (!data) {
        error_ = "Cannot create data file";
        return false;
    }
    std::vector<std::uint64_t> offsets;
    std::string line;
    std::uint64_t position = 0;
    while (std::getline(input, line)) {
        if (line.empty()) continue;
        DocRecord record;
        if (!parseLine(line, record)) {
            ++stats_.badLines;
            continue;
        }
        offsets.push_back(position);
        data << line << '\n';
        if (!data) {
            error_ = "Error writing document data";
            return false;
        }
        position += line.size() + 1;
        ++stats_.documents;
    }
    data.close();
    // Text index: document count followed by one byte offset per document.
    std::ofstream index(idxTmp.c_str());
    if (!index) {
        error_ = "Cannot create offset index";
        return false;
    }
    index << offsets.size() << '\n';
    for (std::size_t i = 0; i < offsets.size(); ++i)
        index << offsets[i] << '\n';
    index.close();
    if (!data || !index ||
        !replaceFile(dataTmp, dataPath) ||
        !replaceFile(idxTmp, idxPath)) {
        error_ = "Could not finish or replace DocStore files";
        return false;
    }
    return true;
}
// Load offsets for random access 
bool DocStore::load(const std::string& dataPath,
                    const std::string& idxPath) {
    error_.clear();
    std::ifstream index(idxPath.c_str());
    if (!index) {
        error_ = "Cannot open offset index";
        return false;
    }
    std::uint64_t count;
    if (!(index >> count) ||
        count > std::numeric_limits<std::uint32_t>::max()) {
        error_ = "Invalid document count in index";
        return false;
    }
    std::vector<std::uint64_t> offsets;
    offsets.reserve(static_cast<std::size_t>(count));
    for (std::uint64_t i = 0; i < count; ++i) {
        std::uint64_t offset;
        if (!(index >> offset) || (!offsets.empty() && offset <= offsets.back())) {
            error_ = "Invalid document offset";
            return false;
        }
        offsets.push_back(offset);
    }
    std::ifstream data(dataPath.c_str(), std::ios::binary);
    if (!data) {
        error_ = "Cannot open document data";
        return false;
    }
    data.seekg(0, std::ios::end);
    std::streamoff dataSize = data.tellg();
    if (dataSize < 0 || (count && offsets.front() != 0)) {
        error_ = "Invalid document data size or first offset";
        return false;
    }
    for (std::size_t i = 0; i < offsets.size(); ++i) {
        if (offsets[i] >= static_cast<std::uint64_t>(dataSize)) {
            error_ = "Document offset is outside data file";
            return false;
        }
    }
    data.clear();
    data.seekg(0, std::ios::beg);
    dataFile_.close();
    dataFile_ = std::move(data);
    offsets_.swap(offsets);
    return true;
}
// Retrieve a document using its docID 
bool DocStore::get(std::uint32_t docID, DocRecord& out, bool withBody) const {
    if (docID >= size()) return false;
    std::string line;
    {
        // One shared stream: serialise the seek+read, parse outside the lock.
        std::lock_guard<std::mutex> lock(fileMutex_);
        if (!dataFile_.is_open()) return false;
        dataFile_.clear();
        dataFile_.seekg(static_cast<std::streamoff>(offsets_[docID]));
        if (!dataFile_) return false;
        if (!std::getline(dataFile_, line)) return false;
    }
    return parseLine(line, out, withBody);
}
std::size_t DocStore::size() const {
    return offsets_.size();
}
const DocStoreBuildStats& DocStore::stats() const {
    return stats_;
}
const std::string& DocStore::error() const {
    return error_;
}
