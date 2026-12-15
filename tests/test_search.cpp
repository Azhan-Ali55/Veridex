// End-to-end correctness test of the query path against brute force.
//
//   test_search <index_dir> <docs.jsonl>
//
// <docs.jsonl> must be the corpus the index in <index_dir> was built from.
// Checks:
//   1. MappedIndex returns exactly what BarrelManager (the reference loader) returns
//   2. keyword search is a true AND: result set == documents containing every word
//   3. unknown words give no results and are reported as missing
//   4. results are sorted; filters (agency, type, dates) match brute force
//   5. proximity pruning is exact (top-K equals the top-K of the full ranking)
//   6. autocomplete == the highest-document-frequency words with that prefix
//   7. a document added at run time is found by AND search, with filters
//   8. semantic groups: every result matches every group
//
// Compile (from the repo root):
//   g++ -std=c++17 -O2 -pthread -Iengine tests/test_search.cpp engine/ranker.cpp engine/mapped_index.cpp
//       engine/barrel_manager.cpp engine/barrel_storage.cpp engine/lexicon.cpp engine/trie.cpp
//       engine/forward_index.cpp engine/doc_store.cpp engine/doc_meta.cpp -o engine/test_search

#include "barrel_manager.hpp"
#include "ranker.hpp"
#include "trie.hpp"
#include "json.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <vector>

using namespace std;
using json = nlohmann::json;

static int checks = 0, failures = 0;
#define CHECK(expr) do { ++checks; if (!(expr)) { ++failures; \
    cerr << "FAIL line " << __LINE__ << ": " << #expr << '\n'; } } while (false)
#define CHECK_MSG(expr, msg) do { ++checks; if (!(expr)) { ++failures; \
    cerr << "FAIL line " << __LINE__ << ": " << #expr << "  [" << msg << "]\n"; } } while (false)

static string joined(const vector<string>& w) { string s; for (size_t i = 0; i < w.size(); ++i) s += (i ? " " : "") + w[i]; return s; }

int main(int argc, char** argv) {
    if (argc != 3) { cerr << "Usage: " << argv[0] << " <index_dir> <docs.jsonl>\n"; return 2; }
    const string dir = argv[1];
    string error;

    Lexicon lexicon;            CHECK(lexicon.load(dir + "/lexicon.txt"));
    ForwardIndex lengths;       CHECK(lengths.loadLengths(dir + "/forward_index.bin"));
    DocStore store;             CHECK(store.load(dir + "/doc_store_data.jsonl", dir + "/doc_store_offsets.idx"));
    MappedIndex mapped;         CHECK(mapped.open(dir + "/barrels", 256ull << 20, error));
    DocMetaTable meta;
    if (!meta.load(dir + "/doc_meta.bin", store.size(), error)) { CHECK(meta.build(store, error)); }
    if (failures) { cerr << "Index could not be opened: " << error << '\n'; return 1; }

    // ---- 1. MappedIndex == BarrelManager for every word ----
    {
        BarrelManager reference;
        CHECK(reference.open(dir + "/barrels", 128u << 20, error));
        uint64_t postings = 0, positions = 0;
        for (uint32_t w = 0; w < mapped.totalWords(); ++w) {
            MappedPostings a = mapped.getPostings(w, error);
            CHECK(error.empty());
            PostingsView b = reference.getPostings(w, error);
            CHECK(error.empty());
            CHECK_MSG(a.size() == b.size(), "word " << w);
            if (a.size() != b.size()) continue;
            for (size_t i = 0; i < a.size(); ++i) {
                CHECK(a[i].docID == b[i].docID && a[i].tf == b[i].tf && a[i].titleTF == b[i].titleTF && a[i].abstractTF == b[i].abstractTF);
                CHECK(a.bodyTF(i) == b.bodyTF(i));
                const uint32_t* p = a.positions(i);
                CHECK(p != 0);
                for (uint32_t k = 0; p && k < a[i].tf; ++k) CHECK(p[k] == b.position(i, k));
                if (i > 0) CHECK(a[i - 1].docID < a[i].docID);
                ++postings; positions += a[i].tf;
            }
            // galloping search agrees with a linear scan
            if (a.size() > 3) {
                const uint32_t target = a[a.size() / 2].docID;
                size_t linear = 0; while (linear < a.size() && a[linear].docID < target) ++linear;
                CHECK(a.lowerBound(target, 0) == linear);
                CHECK(a.lowerBound(target + 1, 1) == linear + 1);
                CHECK(a.lowerBound(0xFFFFFFFFu, 0) == a.size());
            }
        }
        CHECK(!mapped.getPostings(mapped.totalWords(), error).size());
        CHECK(!mapped.getPostings(-1, error).size() && error.empty());
        cout << "mapped == reference: " << mapped.totalWords() << " words, " << postings << " postings, " << positions << " positions\n";
    }

    // ---- brute-force view of the corpus ----
    struct Doc { set<string> words; DocRecord rec; };
    vector<Doc> corpus;
    {
        ifstream in(argv[2]);
        string line;
        while (getline(in, line)) {
            if (line.empty()) continue;
            json j = json::parse(line, nullptr, false);
            if (j.is_discarded() || !j.is_object()) continue;
            auto str = [&](const char* k) { return (j.contains(k) && j[k].is_string()) ? j[k].get<string>() : string(); };
            Doc d;
            for (const string& f : { str("title"), str("abstract"), Lexicon::cleanBody(str("text")) }) {
                const vector<string> t = Lexicon::tokenize(f);
                d.words.insert(t.begin(), t.end());
            }
            DocStore::parseLine(line, d.rec, false);
            corpus.push_back(d);
        }
    }
    CHECK(corpus.size() == store.size());
    cout << "corpus: " << corpus.size() << " documents\n";

    Ranker ranker(lengths, mapped, meta, lexicon);
    const size_t ALL = corpus.size() + 10;
    auto expected = [&](const vector<string>& q, const SearchFilter& f) {
        set<uint32_t> ids;
        string wanted = f.agency; for (auto& c : wanted) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
        for (size_t d = 0; d < corpus.size(); ++d) {
            bool all = true;
            for (const string& w : q) all = all && corpus[d].words.count(w);
            if (!all) continue;
            vector<string> lower = corpus[d].rec.agencies;
            for (auto& s : lower) for (auto& c : s) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
            if (!Ranker::matches(f, wanted, corpus[d].rec.date, corpus[d].rec.type, lower)) continue;
            ids.insert(static_cast<uint32_t>(d));
        }
        return ids;
    };
    auto sortedOK = [&](const SearchOutput& o) {
        for (size_t i = 1; i < o.top.size(); ++i)
            if (o.top[i - 1].score < o.top[i].score) return false;
        return true;
    };

    // ---- 2/4. AND search equals brute force ----
    vector<vector<string> > queries = {
        {"federal"}, {"regulation"}, {"federal", "register"}, {"federal", "register", "government", "regulation"},
        {"the", "of", "and"}, {"environmental", "protection", "agency"}, {"data", "structures", "and", "algorithms"},
        {"federal", "federal"}, {"energy", "commission", "rule", "comment", "notice"}};
    mt19937 rng(42);
    vector<string> pool;
    for (uint32_t w = 0; w < lexicon.size(); ++w) {
        MappedPostings p = mapped.getPostings(w, error);
        if (p.size() >= 3 && p.size() <= corpus.size() / 2) pool.push_back(lexicon.getWord(static_cast<int>(w)));
    }
    for (int i = 0; i < 60 && pool.size() > 5; ++i) {
        vector<string> q;
        const int n = 1 + i % 5;
        // Words taken from one document, so that most queries have results.
        const Doc& d = corpus[rng() % corpus.size()];
        vector<string> own(d.words.begin(), d.words.end());
        for (int k = 0; k < n && !own.empty(); ++k) q.push_back(own[rng() % own.size()]);
        queries.push_back(q);
    }
    size_t nonEmpty = 0;
    for (size_t qi = 0; qi < queries.size(); ++qi) {
        SearchFilter none;
        SearchOutput out;
        CHECK(ranker.searchAnd(queries[qi], none, ALL, out, error));
        const set<uint32_t> want = expected(queries[qi], none);
        set<uint32_t> got;
        for (const SearchResult& r : out.top) got.insert(r.docID);
        CHECK_MSG(got == want, "query: " << joined(queries[qi]) << " got " << got.size() << " want " << want.size());
        CHECK(out.total == want.size());
        CHECK(sortedOK(out));
        if (!want.empty()) ++nonEmpty;

        // 5. top-K with proximity pruning equals the prefix of the full ranking
        SearchOutput top5;
        CHECK(ranker.searchAnd(queries[qi], none, 5, top5, error));
        CHECK(top5.total == out.total);
        for (size_t i = 0; i < top5.top.size(); ++i)
            CHECK_MSG(i < out.top.size() && top5.top[i].docID == out.top[i].docID, "top-5 differs for: " << joined(queries[qi]));
        CHECK(top5.top.size() == min<size_t>(5, out.top.size()));

        // 4. filters
        SearchFilter f;
        if (!want.empty()) {
            const DocRecord& r = corpus[*want.begin()].rec;
            f.type = r.type;
            if (!r.agencies.empty()) f.agency = r.agencies[0].substr(0, max<size_t>(4, r.agencies[0].size() / 2));
            f.dateFrom = r.date - 20000; f.dateTo = r.date + 10000;
            SearchOutput filtered;
            CHECK(ranker.searchAnd(queries[qi], f, ALL, filtered, error));
            set<uint32_t> fgot;
            for (const SearchResult& x : filtered.top) fgot.insert(x.docID);
            CHECK_MSG(fgot == expected(queries[qi], f), "filtered query: " << joined(queries[qi]));
            CHECK(fgot.size() >= 1 && fgot.size() <= want.size());
        }
    }
    CHECK(nonEmpty >= queries.size() / 2);
    cout << queries.size() << " AND queries checked against brute force (" << nonEmpty << " with results)\n";

    // ---- 3. unknown words ----
    {
        SearchOutput out;
        CHECK(ranker.searchAnd({ "federal", "zzzqqqxxxnotaword" }, SearchFilter(), 10, out, error));
        CHECK(out.total == 0 && out.top.empty() && out.missing.size() == 1 && out.missing[0] == "zzzqqqxxxnotaword");
        CHECK(ranker.searchAnd({}, SearchFilter(), 10, out, error) && out.total == 0);
    }

    // ---- 6. autocomplete ----
    {
        vector<uint32_t> df;
        CHECK(mapped.documentFrequencies(df, error));
        Trie trie;
        for (uint32_t w = 0; w < lexicon.size(); ++w) trie.insert(lexicon.getWord(static_cast<int>(w)), df[w]);
        vector<string> prefixes = { "a", "f", "fe", "fed", "fede", "feder", "reg", "regu", "e", "en", "ener", "zz", "0", "20", "2024", "qqqq", "th" };
        for (int i = 0; i < 40; ++i) { const string& w = lexicon.getWord(static_cast<int>(rng() % lexicon.size())); prefixes.push_back(w.substr(0, 1 + rng() % w.size())); }
        for (const string& p : prefixes) {
            vector<pair<long, string> > all;
            for (uint32_t w = 0; w < lexicon.size(); ++w) {
                const string& word = lexicon.getWord(static_cast<int>(w));
                if (word.compare(0, p.size(), p) == 0 && df[w] > 0) all.push_back(make_pair(-static_cast<long>(df[w]), word));
            }
            sort(all.begin(), all.end());
            const vector<string> got = trie.autocomplete(p, 5);
            CHECK_MSG(got.size() == min<size_t>(5, all.size()), "prefix " << p);
            for (size_t i = 0; i < got.size() && i < all.size(); ++i) CHECK_MSG(got[i] == all[i].second, "prefix " << p << " rank " << i);
        }
        CHECK(trie.autocomplete("", 5).empty());
        cout << prefixes.size() << " autocomplete prefixes checked against a full lexicon scan\n";
    }

    // ---- 7. documents added at run time ----
    {
        DeltaIndex delta;
        ranker.setDelta(&delta);
        DocRecord doc;
        doc.title = "Zebracorn quarterly notice";
        doc.abstractText = "A synthetic document about zebracorn federal regulation";
        doc.body = "zebracorn federal regulation text";
        doc.date = 20991231; doc.type = DocType::Rule; doc.agencies.push_back("Test Agency");
        delta.add(doc);
        SearchOutput out;
        CHECK(ranker.searchAnd({ "zebracorn" }, SearchFilter(), 10, out, error));
        CHECK(out.total == 1 && out.top.size() == 1 && out.top[0].docID == corpus.size());
        CHECK(ranker.searchAnd({ "zebracorn", "federal", "regulation" }, SearchFilter(), 10, out, error));
        CHECK(out.total == 1 && out.top[0].docID == corpus.size());
        SearchFilter f; f.agency = "test agency"; f.type = DocType::Rule;
        CHECK(ranker.searchAnd({ "federal" }, f, 10, out, error));
        CHECK(out.total == 1 && out.top[0].docID == corpus.size());
        f.type = DocType::Notice;
        CHECK(ranker.searchAnd({ "federal" }, f, 10, out, error));
        CHECK(out.total == 0);
        // archive documents are still found, and the added one joins the AND result
        SearchOutput withDelta, without;
        CHECK(ranker.searchAnd({ "federal", "regulation" }, SearchFilter(), ALL, withDelta, error));
        ranker.setDelta(NULL);
        CHECK(ranker.searchAnd({ "federal", "regulation" }, SearchFilter(), ALL, without, error));
        CHECK(withDelta.total == without.total + 1);
        // 8. semantic groups
        ranker.setDelta(&delta);
        QueryGroup a, b;
        a.word = "federal"; a.related = { "zebracorn" }; a.similarity = { 0.9f };
        b.word = "regulation";
        SearchOutput sem;
        CHECK(ranker.searchSemantic({ a, b }, SearchFilter(), ALL, sem, error));
        set<uint32_t> got;
        for (auto& r : sem.top) got.insert(r.docID);
        set<uint32_t> want = expected({ "federal", "regulation" }, SearchFilter());
        want.insert(static_cast<uint32_t>(corpus.size()));
        CHECK_MSG(got == want, "semantic got " << got.size() << " want " << want.size());
        CHECK(!sem.relaxed && sortedOK(sem));
        QueryGroup c; c.word = "notawordzzqq";
        CHECK(ranker.searchSemantic({ b, c }, SearchFilter(), 10, sem, error));
        CHECK(sem.missing.size() == 1 && sem.total > 0);
        ranker.setDelta(NULL);
    }

    cout << (failures ? "FAILED: " : "PASS: ") << checks << " checks, " << failures << " failed\n";
    return failures ? 1 : 0;
}
