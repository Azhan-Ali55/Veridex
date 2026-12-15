// Long-running Veridex search engine.
//
// One JSON request per stdin line, one JSON reply per stdout line. Requests may
// carry an "id"; it is copied into the reply, so replies can arrive in any
// order and several requests can be in flight at once (a pool of worker threads
// serves them). Commands: ping, search, semantic, autocomplete, browse, facets,
// stats, add, quit.
//
// Usage: search_engine <index_dir> [--cache-mb N] [--threads N] [--prepare]
//   --prepare   build doc_meta.bin (ranking metadata) if missing, then exit
//
// <index_dir> must hold: lexicon.txt, forward_index.bin, doc_store_data.jsonl,
// doc_store_offsets.idx, barrels/ (manifest.bin + barrel_NNNN.bin).
// Optional: semantic_neighbors.tsv (semantic search), doc_meta.bin (built on
// first start if absent), added_docs.jsonl (documents added at run time).
//
// Locking: searches take a shared lock; adding a document tokenises first
// (no lock) and then takes the exclusive lock only to publish it.

#include "ranker.hpp"
#include "trie.hpp"
#include "json.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <exception>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <shared_mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

using json = nlohmann::json;
using namespace std;

namespace {

typedef chrono::steady_clock Clock;

double elapsedMs(const Clock::time_point& start) {
    return chrono::duration<double, milli>(Clock::now() - start).count();
}

const char* typeName(uint8_t type) {
    switch (type) {
        case DocType::Rule: return "Rule";
        case DocType::ProposedRule: return "Proposed Rule";
        case DocType::Notice: return "Notice";
        case DocType::Presidential: return "Presidential";
        default: return "Other";
    }
}

// Accepts the display names and the Federal Register's own spelling. -1 = unknown.
int typeCode(const string& name) {
    if (name == "Rule") return DocType::Rule;
    if (name == "Proposed Rule") return DocType::ProposedRule;
    if (name == "Notice") return DocType::Notice;
    if (name == "Presidential" || name == "Presidential Document") return DocType::Presidential;
    if (name == "Other") return DocType::Other;
    return -1;
}

json errorJson(const string& message) {
    json j;
    j["error"] = message;
    return j;
}

string dateText(int32_t d) {
    if (d <= 0) return "";
    char buf[16];
    snprintf(buf, sizeof buf, "%04d-%02d-%02d", d / 10000, (d / 100) % 100, d % 100);
    return buf;
}

// YYYYMMDD from an integer or a "YYYY-MM-DD" string; 0 when empty. -1 when invalid.
int32_t parseDate(const json& v) {
    if (v.is_null()) return 0;
    int year = 0, month = 0, day = 0;
    if (v.is_number_integer()) {
        const int64_t n = v.get<int64_t>();
        if (n == 0) return 0;
        year = static_cast<int>(n / 10000); month = static_cast<int>((n / 100) % 100); day = static_cast<int>(n % 100);
    } else if (v.is_string()) {
        const string s = v.get<string>();
        if (s.empty()) return 0;
        if (s.size() != 10 || s[4] != '-' || s[7] != '-') return -1;
        for (size_t i = 0; i < s.size(); ++i)
            if (i != 4 && i != 7 && !isdigit(static_cast<unsigned char>(s[i]))) return -1;
        year = atoi(s.substr(0, 4).c_str()); month = atoi(s.substr(5, 2).c_str()); day = atoi(s.substr(8, 2).c_str());
    } else {
        return -1;
    }
    if (year < 1700 || year > 2200 || month < 1 || month > 12 || day < 1 || day > 31) return -1;
    return year * 10000 + month * 100 + day;
}

// Process memory from /proc (Linux); zeros elsewhere.
void memoryMB(double& rss, double& peak) {
    rss = peak = 0;
    ifstream in("/proc/self/status");
    string line;
    while (getline(in, line)) {
        if (line.compare(0, 6, "VmRSS:") == 0) rss = atof(line.c_str() + 6) / 1024.0;
        if (line.compare(0, 6, "VmHWM:") == 0) peak = atof(line.c_str() + 6) / 1024.0;
    }
}

// Validates a document sent to "add" and converts it to a DocRecord.
bool toDoc(const json& j, DocRecord& doc, string& error) {
    if (!j.is_object()) { error = "Document must be a JSON object"; return false; }
    DocRecord d;
    d.title = j.value("title", string());
    d.abstractText = j.value("abstract", string());
    d.body = j.value("body", string());
    d.url = j.value("url", string());
    size_t a = d.title.find_first_not_of(" \t\r\n");
    if (a == string::npos) { error = "A title is required"; return false; }
    if (d.title.size() > 1000) { error = "Title is longer than 1,000 characters"; return false; }
    if (d.abstractText.size() > 100000) { error = "Abstract is longer than 100,000 characters"; return false; }
    if (d.body.size() > 20 * 1024 * 1024) { error = "Body is larger than 20 MB"; return false; }
    const int32_t date = j.count("date") ? parseDate(j["date"]) : 0;
    if (date < 0) { error = "Date must be YYYY-MM-DD"; return false; }
    d.date = date;
    const string type = j.value("type", string("Other"));
    const int code = type.empty() ? static_cast<int>(DocType::Other) : typeCode(type);
    if (code < 0) { error = "Type must be Rule, Proposed Rule, Notice, Presidential or Other"; return false; }
    d.type = static_cast<uint8_t>(code);
    if (j.count("agencies")) {
        if (!j["agencies"].is_array()) { error = "Agencies must be a list of names"; return false; }
        for (size_t i = 0; i < j["agencies"].size(); ++i) {
            if (!j["agencies"][i].is_string()) { error = "Agencies must be a list of names"; return false; }
            d.agencies.push_back(j["agencies"][i].get<string>());
        }
    }
    doc = d;
    return true;
}

// Text around the first query word found in the body.
string makeSnippet(const string& body, const vector<string>& words, size_t width) {
    if (body.empty()) return "";
    size_t at = string::npos;
    for (size_t w = 0; w < words.size(); ++w) {
        const string& needle = words[w];
        string::const_iterator it = search(body.begin(), body.end(), needle.begin(), needle.end(),
            [](char a, char b) { return tolower(static_cast<unsigned char>(a)) == b; });
        if (it != body.end()) {
            const size_t p = static_cast<size_t>(it - body.begin());
            if (at == string::npos || p < at) at = p;
        }
    }
    size_t from = at == string::npos ? 0 : (at > width / 2 ? at - width / 2 : 0);
    // Start and end on word boundaries.
    if (from > 0) { size_t sp = body.find(' ', from); if (sp != string::npos && sp < from + 30) from = sp + 1; }
    size_t to = min(body.size(), from + width);
    if (to < body.size()) { size_t sp = body.rfind(' ', to); if (sp != string::npos && sp > from + width / 2) to = sp; }
    string s = body.substr(from, to - from);
    for (size_t i = 0; i < s.size(); ++i) if (s[i] == '\n' || s[i] == '\r' || s[i] == '\t') s[i] = ' ';
    return string(from > 0 ? "\xE2\x80\xA6 " : "") + s + (to < body.size() ? " \xE2\x80\xA6" : "");
}

struct Engine {
    string dir;
    Lexicon lexicon;
    ForwardIndex lengths;
    DocStore documents;
    MappedIndex index;
    DocMetaTable meta;
    DeltaIndex delta;
    Trie trie;
    vector<uint32_t> df;
    unordered_map<int, vector<pair<int, float> > > neighbours;  // wordID -> (neighbour, similarity)
    unique_ptr<Ranker> ranker;

    shared_timed_mutex state;      // shared: read; exclusive: publish an added document
    mutex persistMutex;            // serialises appends to added_docs.jsonl
    string addedPath;
    Clock::time_point started;
    atomic<uint64_t> served;
    int threads;
    double startupMs;
    json phases;

    Engine() : served(0), threads(0), startupMs(0) {}

    json resultItem(const SearchResult& r, const vector<string>& words) const {
        const size_t mainDocs = documents.size();
        const bool added = r.docID >= mainDocs;
        DocRecord doc;
        if (added) {
            doc = delta.doc(r.docID - mainDocs);
        } else {
            if (!documents.get(r.docID, doc, false)) throw runtime_error("Failed to retrieve document");
            if (doc.abstractText.empty()) documents.get(r.docID, doc, true);  // need the body for a snippet
        }
        json item;
        item["docID"] = r.docID;
        item["score"] = r.score;
        item["documentNumber"] = added ? "added-" + to_string(r.docID - mainDocs + 1) : doc.documentNumber;
        item["title"] = doc.title;
        item["abstract"] = doc.abstractText;
        item["snippet"] = doc.abstractText.empty() ? makeSnippet(doc.body, words, 300) : string();
        item["url"] = doc.url;
        item["date"] = doc.date;
        item["dateText"] = dateText(doc.date);
        item["type"] = typeName(doc.type);
        item["agencies"] = doc.agencies;
        item["added"] = added;
        return item;
    }

    bool parseFilter(const json& request, SearchFilter& filter, string& error) const {
        filter.agency = request.value("agency", string());
        const string type = request.value("type", string());
        if (!type.empty()) {
            filter.type = typeCode(type);
            if (filter.type < 0) { error = "Unknown document type: " + type; return false; }
        }
        const int32_t from = request.count("date_from") ? parseDate(request["date_from"]) : 0;
        const int32_t to = request.count("date_to") ? parseDate(request["date_to"]) : 0;
        if (from < 0 || to < 0) { error = "Dates must be YYYY-MM-DD"; return false; }
        filter.dateFrom = from;
        filter.dateTo = to;
        if (from > 0 && to > 0 && from > to) { error = "date_from is after date_to"; return false; }
        return true;
    }

    static bool parsePage(const json& request, size_t& offset, size_t& limit, string& error) {
        const int64_t l = request.value("limit", 20), o = request.value("offset", 0);
        if (l < 1 || l > 100) { error = "Limit must be between 1 and 100"; return false; }
        if (o < 0 || o + l > 1000) { error = "Only the first 1,000 results can be paged through"; return false; }
        offset = static_cast<size_t>(o);
        limit = static_cast<size_t>(l);
        return true;
    }

    json doSearch(const json& request, bool semantic) {
        const Clock::time_point start = Clock::now();
        const string query = request.value("q", string());
        SearchFilter filter;
        size_t offset, limit;
        string error;
        if (!parseFilter(request, filter, error) || !parsePage(request, offset, limit, error)) return errorJson(error);

        const vector<string> words = Lexicon::tokenize(query);
        if (words.empty()) return errorJson("The query has no searchable words (use letters or digits)");
        if (words.size() > 32) return errorJson("Queries are limited to 32 words");

        shared_lock<shared_timed_mutex> lock(state);
        SearchOutput found;
        json expansions = json::array();
        if (!semantic) {
            if (!ranker->searchAnd(words, filter, offset + limit, found, error)) return errorJson("Ranking failed: " + error);
        } else {
            if (neighbours.empty())
                return errorJson("Semantic search is not available: semantic_neighbors.tsv is missing from the index folder");
            vector<QueryGroup> groups;
            vector<string> seen;
            for (size_t i = 0; i < words.size(); ++i) {
                if (find(seen.begin(), seen.end(), words[i]) != seen.end()) continue;
                seen.push_back(words[i]);
                QueryGroup g;
                g.word = words[i];
                const int id = lexicon.getId(words[i]);
                json related = json::array();
                unordered_map<int, vector<pair<int, float> > >::const_iterator it = neighbours.find(id);
                if (id >= 0 && it != neighbours.end()) {
                    for (size_t k = 0; k < it->second.size() && k < 4; ++k) {
                        g.related.push_back(lexicon.getWord(it->second[k].first));
                        g.similarity.push_back(it->second[k].second);
                        json r;
                        r["word"] = g.related.back();
                        r["similarity"] = it->second[k].second;
                        related.push_back(r);
                    }
                }
                json e;
                e["word"] = words[i];
                e["related"] = related;
                expansions.push_back(e);
                groups.push_back(g);
            }
            if (!ranker->searchSemantic(groups, filter, offset + limit, found, error)) return errorJson("Ranking failed: " + error);
        }
        const double searchMs = elapsedMs(start);

        json out;
        out["query"] = query;
        out["mode"] = semantic ? "semantic" : "keyword";
        out["terms"] = words;
        out["missing"] = found.missing;
        out["total"] = found.total;
        out["offset"] = offset;
        out["limit"] = limit;
        if (semantic) { out["expansions"] = expansions; out["relaxed"] = found.relaxed; }
        out["results"] = json::array();
        for (size_t i = offset; i < found.top.size(); ++i) out["results"].push_back(resultItem(found.top[i], words));
        out["msSearch"] = searchMs;
        out["ms"] = elapsedMs(start);
        ++served;
        return out;
    }

    json doAutocomplete(const json& request) {
        const Clock::time_point start = Clock::now();
        const string text = request.value("q", string());
        // Complete the last word; earlier words are kept (lowercased, like every query).
        size_t cut = text.find_last_of(" \t");
        string head = cut == string::npos ? string() : text.substr(0, cut + 1);
        for (size_t i = 0; i < head.size(); ++i) head[i] = static_cast<char>(tolower(static_cast<unsigned char>(head[i])));
        string prefix = cut == string::npos ? text : text.substr(cut + 1);
        json out;
        out["suggestions"] = json::array();
        out["prefix"] = prefix;
        bool valid = !prefix.empty();
        for (size_t i = 0; i < prefix.size(); ++i) {
            const unsigned char c = static_cast<unsigned char>(prefix[i]);
            if (!isalnum(c)) { valid = false; break; }
            prefix[i] = static_cast<char>(tolower(c));
        }
        if (valid) {
            shared_lock<shared_timed_mutex> lock(state);
            const vector<string> found = trie.autocomplete(prefix, 5);
            for (size_t i = 0; i < found.size(); ++i) out["suggestions"].push_back(head + found[i]);
        }
        out["ms"] = elapsedMs(start);
        return out;
    }

    json doBrowse(const json& request) {
        const Clock::time_point start = Clock::now();
        SearchFilter filter;
        size_t offset, limit;
        string error;
        if (!parseFilter(request, filter, error) || !parsePage(request, offset, limit, error)) return errorJson(error);
        const string sort = request.value("sort", string("date_desc"));
        if (sort != "date_desc" && sort != "date_asc" && sort != "agency") return errorJson("sort must be date_desc, date_asc or agency");
        string wanted = filter.agency;
        transform(wanted.begin(), wanted.end(), wanted.begin(), [](unsigned char c) { return static_cast<char>(tolower(c)); });

        shared_lock<shared_timed_mutex> lock(state);
        struct Row { string key; int32_t date; uint32_t id; };
        vector<Row> rows;
        const size_t mainDocs = documents.size();
        for (size_t d = 0; d < meta.size(); ++d) {
            const DocMeta& m = meta.get(static_cast<uint32_t>(d));
            if (filter.active() && !Ranker::matches(filter, wanted, m.date, m.type, m.agenciesLower)) continue;
            Row r = { sort == "agency" ? (m.agenciesLower.empty() ? string("~") : m.agenciesLower[0]) : string(), m.date, static_cast<uint32_t>(d) };
            rows.push_back(r);
        }
        for (size_t l = 0; l < delta.size(); ++l) {
            const DocRecord& doc = delta.doc(l);
            vector<string> lower;
            for (size_t a = 0; a < doc.agencies.size(); ++a) {
                string s = doc.agencies[a];
                transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(tolower(c)); });
                lower.push_back(s);
            }
            if (filter.active() && !Ranker::matches(filter, wanted, doc.date, doc.type, lower)) continue;
            Row r = { sort == "agency" ? (lower.empty() ? string("~") : lower[0]) : string(), doc.date, static_cast<uint32_t>(mainDocs + l) };
            rows.push_back(r);
        }
        const size_t need = min(rows.size(), offset + limit);
        auto order = [&](const Row& a, const Row& b) {
            if (sort == "agency") { if (a.key != b.key) return a.key < b.key; if (a.date != b.date) return a.date > b.date; }
            else if (sort == "date_asc") { if (a.date != b.date) return a.date < b.date; }
            else { if (a.date != b.date) return a.date > b.date; }
            return a.id < b.id;
        };
        partial_sort(rows.begin(), rows.begin() + need, rows.end(), order);

        json out;
        out["total"] = rows.size();
        out["offset"] = offset;
        out["limit"] = limit;
        out["sort"] = sort;
        out["results"] = json::array();
        const vector<string> noWords;
        for (size_t i = offset; i < need; ++i) {
            json item = resultItem(SearchResult(rows[i].id, 0.0), noWords);
            item.erase("score");
            out["results"].push_back(item);
        }
        out["ms"] = elapsedMs(start);
        return out;
    }

    json doFacets() {
        const Clock::time_point start = Clock::now();
        shared_lock<shared_timed_mutex> lock(state);
        map<string, size_t> agencies, years;
        size_t types[5] = { 0, 0, 0, 0, 0 };
        int32_t lo = 0, hi = 0;
        auto note = [&](int32_t date, uint8_t type, const vector<string>& names) {
            for (size_t i = 0; i < names.size(); ++i) ++agencies[names[i]];
            ++types[type < 5 ? type : 4];
            if (date > 0) {
                ++years[to_string(date / 10000)];
                if (lo == 0 || date < lo) lo = date;
                if (date > hi) hi = date;
            }
        };
        for (size_t d = 0; d < meta.size(); ++d) {
            const DocMeta& m = meta.get(static_cast<uint32_t>(d));
            note(m.date, m.type, m.agencies);
        }
        for (size_t l = 0; l < delta.size(); ++l) note(delta.doc(l).date, delta.doc(l).type, delta.doc(l).agencies);
        vector<pair<size_t, string> > ranked;
        for (map<string, size_t>::const_iterator it = agencies.begin(); it != agencies.end(); ++it) ranked.push_back(make_pair(it->second, it->first));
        sort(ranked.begin(), ranked.end(), [](const pair<size_t, string>& a, const pair<size_t, string>& b) {
            return a.first != b.first ? a.first > b.first : a.second < b.second; });
        json out;
        out["agencies"] = json::array();
        for (size_t i = 0; i < ranked.size(); ++i) { json a; a["name"] = ranked[i].second; a["count"] = ranked[i].first; out["agencies"].push_back(a); }
        out["types"] = json::array();
        const uint8_t order[5] = { DocType::Rule, DocType::ProposedRule, DocType::Notice, DocType::Presidential, DocType::Other };
        for (int i = 0; i < 5; ++i) { json t; t["name"] = typeName(order[i]); t["count"] = types[order[i]]; out["types"].push_back(t); }
        out["years"] = json::array();
        for (map<string, size_t>::const_iterator it = years.begin(); it != years.end(); ++it) { json y; y["year"] = atoi(it->first.c_str()); y["count"] = it->second; out["years"].push_back(y); }
        out["dateMin"] = dateText(lo);
        out["dateMax"] = dateText(hi);
        out["ms"] = elapsedMs(start);
        return out;
    }

    json doStats() {
        shared_lock<shared_timed_mutex> lock(state);
        json out;
        out["documents"] = documents.size() + delta.size();
        out["archiveDocuments"] = documents.size();
        out["addedDocuments"] = delta.size();
        out["words"] = lexicon.size();
        out["barrels"] = index.barrelCount();
        out["indexBytes"] = index.totalBytes();
        out["semantic"] = !neighbours.empty();
        out["semanticWords"] = neighbours.size();
        out["threads"] = threads;
        out["queriesServed"] = served.load();
        out["uptimeSeconds"] = elapsedMs(started) / 1000.0;
        out["startupMs"] = startupMs;
        out["startupPhasesMs"] = phases;
        const MappedStats s = index.stats();
        out["cache"] = { { "mappedBarrels", index.mappedBarrels() }, { "hits", s.cacheHits }, { "misses", s.barrelsMapped }, { "evictions", s.evictions } };
        double rss, peak;
        memoryMB(rss, peak);
        out["rssMB"] = rss;
        out["peakRssMB"] = peak;
        return out;
    }

    json doAdd(const json& request) {
        const Clock::time_point start = Clock::now();
        DocRecord doc;
        string error;
        if (!request.count("doc") || !toDoc(request["doc"], doc, error))
            return errorJson(error.empty() ? "A document with a title is required" : error);

        // Heavy work (tokenising) happens with no lock held, so searches keep running.
        DeltaIndex::Prepared prepared = DeltaIndex::prepare(doc);
        const double prepareMs = elapsedMs(start);

        unique_lock<shared_timed_mutex> lock(state);
        {
            // Save first, so an accepted document survives a restart.
            lock_guard<mutex> persist(persistMutex);
            ofstream out(addedPath.c_str(), ios::app);
            out << request["doc"].dump(-1, ' ', false, json::error_handler_t::replace) << '\n' << flush;
            if (!out) return errorJson("Could not save the document");
        }
        const vector<string> fresh = delta.commit(prepared);
        for (size_t i = 0; i < fresh.size(); ++i)
            if (lexicon.getId(fresh[i]) < 0) trie.insert(fresh[i], static_cast<uint32_t>(delta.find(fresh[i])->size()));
        // Words the archive already has: raise their autocomplete weight slightly.
        const uint32_t docID = static_cast<uint32_t>(documents.size() + delta.size() - 1);
        lock.unlock();

        json result;
        result["added"] = true;
        result["docID"] = docID;
        result["tokens"] = prepared.length;
        result["prepareMs"] = prepareMs;
        result["ms"] = elapsedMs(start);
        return result;
    }

    json handle(const json& request) {
        const string cmd = request.value("cmd", string());
        if (cmd == "search") return doSearch(request, false);
        if (cmd == "semantic") return doSearch(request, true);
        if (cmd == "autocomplete") return doAutocomplete(request);
        if (cmd == "browse") return doBrowse(request);
        if (cmd == "facets") return doFacets();
        if (cmd == "stats") return doStats();
        if (cmd == "add") return doAdd(request);
        if (cmd == "ping") { json pong; pong["ok"] = true; return pong; }
        return errorJson("Unknown command");
    }
};

mutex outputMutex;

void reply(const json& j) {
    const string text = j.dump(-1, ' ', false, json::error_handler_t::replace);
    lock_guard<mutex> lock(outputMutex);
    cout << text << '\n' << flush;
}

// Loads semantic_neighbors.tsv: "word<TAB>neighbour:similarity,neighbour:similarity,..."
size_t loadNeighbours(const string& path, const Lexicon& lexicon, unordered_map<int, vector<pair<int, float> > >& out) {
    ifstream in(path.c_str());
    string line;
    while (getline(in, line)) {
        const size_t tab = line.find('\t');
        if (tab == string::npos) continue;
        const int id = lexicon.getId(line.substr(0, tab));
        if (id < 0) continue;
        vector<pair<int, float> > list;
        stringstream rest(line.substr(tab + 1));
        string item;
        while (getline(rest, item, ',')) {
            const size_t colon = item.rfind(':');
            if (colon == string::npos) continue;
            const int nid = lexicon.getId(item.substr(0, colon));
            if (nid >= 0 && nid != id) list.push_back(make_pair(nid, static_cast<float>(atof(item.c_str() + colon + 1))));
        }
        if (!list.empty()) out[id] = list;
    }
    return out.size();
}

}  // namespace

int main(int argc, char* argv[]) {
    if (argc < 2) {
        cerr << "Usage: " << argv[0] << " <index_dir> [--cache-mb N] [--threads N] [--prepare]\n";
        return 1;
    }
    Engine e;
    e.dir = argv[1];
    double cacheMB = 512.0;
    int threads = static_cast<int>(thread::hardware_concurrency());
    if (threads < 2) threads = 2;
    if (threads > 4) threads = 4;
    bool prepareOnly = false;
    for (int i = 2; i < argc; ++i) {
        const string a = argv[i];
        if (a == "--prepare") prepareOnly = true;
        else if (a == "--cache-mb" && i + 1 < argc) cacheMB = atof(argv[++i]);
        else if (a == "--threads" && i + 1 < argc) threads = atoi(argv[++i]);
        else if (i == 2 && atof(a.c_str()) > 0) cacheMB = atof(a.c_str());  // old form: <dir> <cache_MB>
        else { cerr << "Unknown option: " << a << '\n'; return 1; }
    }
    if (cacheMB <= 0 || threads < 1) { cerr << "Invalid option value\n"; return 1; }
    e.threads = threads;
    e.started = Clock::now();
    const string& dir = e.dir;

    // Start-up. Every phase is timed; none of this is repeated per query.
    Clock::time_point t = Clock::now();
    auto phase = [&](const char* name) { e.phases[name] = elapsedMs(t); t = Clock::now(); };
    string error;

    if (!e.lexicon.load(dir + "/lexicon.txt")) { reply(errorJson("Failed to load " + dir + "/lexicon.txt")); return 1; }
    phase("lexicon");
    if (!e.lengths.loadLengths(dir + "/forward_index.bin")) { reply(errorJson("Failed to load " + dir + "/forward_index.bin")); return 1; }
    phase("documentLengths");
    if (!e.documents.load(dir + "/doc_store_data.jsonl", dir + "/doc_store_offsets.idx")) {
        reply(errorJson("Failed to load document store: " + e.documents.error())); return 1;
    }
    phase("documentStore");
    if (!e.index.open(dir + "/barrels", static_cast<uint64_t>(cacheMB * 1024.0 * 1024.0), error)) {
        reply(errorJson("Failed to open barrels: " + error)); return 1;
    }
    if (e.index.documentCount() != e.documents.size() || e.lengths.size() != e.documents.size() ||
        e.index.totalWords() != e.lexicon.size()) {
        reply(errorJson("The index files were built from different corpora (document or word counts disagree)"));
        return 1;
    }
    if (!e.index.documentFrequencies(e.df, error)) { reply(errorJson("Failed to read barrels: " + error)); return 1; }
    phase("barrels");

    const string metaPath = dir + "/doc_meta.bin";
    if (!e.meta.load(metaPath, e.documents.size(), error)) {
        if (!e.meta.build(e.documents, error)) { reply(errorJson("Failed to build metadata table: " + error)); return 1; }
        string saveError;
        if (!e.meta.save(metaPath, saveError)) cerr << "Warning: could not save " << metaPath << ": " << saveError << '\n';
    }
    phase("metadata");
    if (prepareOnly) {
        json done;
        done["prepared"] = true;
        done["documents"] = e.documents.size();
        reply(done);
        return 0;
    }

    for (size_t i = 0; i < e.lexicon.size(); ++i) e.trie.insert(e.lexicon.getWord(static_cast<int>(i)), e.df[i]);
    phase("trie");
    loadNeighbours(dir + "/semantic_neighbors.tsv", e.lexicon, e.neighbours);
    phase("semantic");

    e.ranker.reset(new Ranker(e.lengths, e.index, e.meta, e.lexicon));
    e.ranker->setDelta(&e.delta);

    // Replay documents added in earlier runs.
    e.addedPath = dir + "/added_docs.jsonl";
    {
        ifstream in(e.addedPath.c_str());
        string saved;
        while (getline(in, saved)) {
            try {
                DocRecord doc;
                string why;
                if (!toDoc(json::parse(saved), doc, why)) continue;
                DeltaIndex::Prepared p = DeltaIndex::prepare(doc);
                const vector<string> fresh = e.delta.commit(p);
                for (size_t i = 0; i < fresh.size(); ++i)
                    if (e.lexicon.getId(fresh[i]) < 0) e.trie.insert(fresh[i], static_cast<uint32_t>(e.delta.find(fresh[i])->size()));
            } catch (const exception& ex) {
                cerr << "Skipped a damaged added document: " << ex.what() << '\n';
            }
        }
    }
    phase("addedDocuments");
    e.startupMs = elapsedMs(e.started);

    json ready;
    ready["ready"] = true;
    ready["documents"] = e.documents.size();
    ready["added"] = e.delta.size();
    ready["words"] = e.lexicon.size();
    ready["barrels"] = e.index.barrelCount();
    ready["semantic"] = !e.neighbours.empty();
    ready["threads"] = threads;
    ready["startupMs"] = e.startupMs;
    ready["phasesMs"] = e.phases;
    reply(ready);

    // Worker pool: the main thread only reads lines.
    deque<string> queue;
    mutex queueMutex;
    condition_variable wake;
    bool closing = false;
    vector<thread> workers;
    for (int w = 0; w < threads; ++w) {
        workers.push_back(thread([&]() {
            for (;;) {
                string line;
                {
                    unique_lock<mutex> lock(queueMutex);
                    wake.wait(lock, [&] { return closing || !queue.empty(); });
                    if (queue.empty()) return;
                    line = queue.front();
                    queue.pop_front();
                }
                json request;
                json answer;
                try {
                    request = json::parse(line, nullptr, false);
                    if (request.is_discarded() || !request.is_object()) answer = errorJson("Request is not valid JSON");
                    else answer = e.handle(request);
                } catch (const exception& ex) {
                    answer = errorJson(string("Request failed: ") + ex.what());  // one bad request never kills the engine
                }
                if (request.is_object() && request.count("id")) answer["id"] = request["id"];
                reply(answer);
            }
        }));
    }

    bool quit = false;
    json quitId;
    string line;
    while (getline(cin, line)) {
        if (!line.empty() && line[line.size() - 1] == '\r') line.erase(line.size() - 1);
        if (line.empty()) continue;
        json peek = json::parse(line, nullptr, false);
        if (peek.is_object() && peek.value("cmd", string()) == "quit") { quit = true; if (peek.count("id")) quitId = peek["id"]; break; }
        { lock_guard<mutex> lock(queueMutex); queue.push_back(line); }
        wake.notify_one();
    }
    { lock_guard<mutex> lock(queueMutex); closing = true; }
    wake.notify_all();
    for (size_t i = 0; i < workers.size(); ++i) workers[i].join();
    if (quit) { json bye; bye["bye"] = true; if (!quitId.is_null()) bye["id"] = quitId; reply(bye); }
    return 0;
}
