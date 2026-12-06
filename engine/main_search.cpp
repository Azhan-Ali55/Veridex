// Minimal keyword-search demo for the barrel milestone, not final ranking.
#include "barrel_manager.hpp"
#include "lexicon.hpp"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <iomanip>
#include <limits>
#include <stdexcept>
#include <unordered_set>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#ifdef _MSC_VER
#pragma comment(lib, "Psapi.lib")
#endif
#else
#include <sys/resource.h>
#endif

using namespace std;

static uint64_t peakProcessBytes() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS counters = {};
    counters.cb = sizeof(counters);
    if (GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)))
        return counters.PeakWorkingSetSize;
#else
    struct rusage usage = {};
    if (getrusage(RUSAGE_SELF, &usage) == 0) {
#ifdef __APPLE__
        return static_cast<uint64_t>(usage.ru_maxrss);
#else
        return static_cast<uint64_t>(usage.ru_maxrss) * 1024;
#endif
    }
#endif
    return 0;
}

struct Result { uint32_t docID; double score; };

// Provisional score using frequency, fields and first occurrence position.
static double termScore(const PostingsView& v, size_t i) {
    const auto& p = v[i];
    return p.tf + 2.0 * p.titleTF + p.abstractTF
        + 1.0 / (1.0 + v.position(i, 0));
}

static bool search(const Lexicon& lex, BarrelManager& manager,
                   const string& query, vector<Result>& out,
                   string& error) {
    out.clear();
    error.clear();
    vector<int> ids;
    unordered_set<int> seen;
    for (const auto& word : Lexicon::tokenize(query)) {
        int id = lex.getId(word);
        // Exact multiword AND search: an unknown term makes the match empty.
        if (id < 0) return true;
        if (seen.insert(id).second) ids.push_back(id);
    }
    if (ids.empty()) return true;
    BarrelQueryGuard guard(manager, error);
    if (!guard.active()) return false;
    vector<PostingsView> views;
    for (int id : ids) {
        auto v = manager.getPostings(id, error);
        if (!error.empty()) return false;
        if (v.empty()) return true;
        views.push_back(move(v));
    }
    sort(views.begin(), views.end(), [](const PostingsView& a, const PostingsView& b) {
        return a.size() < b.size();
    });
    // Intersect docID-sorted lists, starting with the rarest term.
    const auto& first = views.front();
    for (size_t i = 0; i < first.size(); ++i)
        out.push_back({first[i].docID, termScore(first, i)});
    for (size_t k = 1; k < views.size(); ++k) {
        const auto& v = views[k];
        size_t a = 0, b = 0, write = 0;
        while (a < out.size() && b < v.size()) {
            if (out[a].docID < v[b].docID) ++a;
            else if (out[a].docID > v[b].docID) ++b;
            else {
                out[write++] = {out[a].docID, out[a].score + termScore(v, b)};
                ++a; ++b;
            }
        }
        out.resize(write);
    }
    sort(out.begin(), out.end(), [](const Result& a, const Result& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.docID < b.docID;
    });
    return true;
}

int main(int argc, char** argv) {
    if (argc < 3 || argc > 4) {
        cerr << "Usage: " << argv[0] << " <lexicon.txt> <barrel_dir> [cache_MiB=256]\n";
        return 1;
    }
    size_t budget = 256u * 1024u * 1024u;
    try {
        if (argc == 4) {
            size_t used = 0;
            const string value = argv[3];
            unsigned long long mib = stoull(value, &used);
            if (value.empty() || value[0] == '-' || used != value.size() || mib == 0 ||
                mib > numeric_limits<size_t>::max() / (1024u * 1024u))
                throw invalid_argument("cache size");
            budget = static_cast<size_t>(mib) * 1024u * 1024u;
        }
    } catch (const exception&) {
        cerr << "Cache must be a positive whole number of MiB\n";
        return 1;
    }
    Lexicon lex;
    if (!lex.load(argv[1])) { cerr << "Cannot load lexicon\n"; return 1; }
    BarrelManager manager;
    string error;
    if (!manager.open(argv[2], budget, error)) { cerr << error << '\n'; return 1; }
    if (lex.size() != manager.totalWords()) { cerr << "Lexicon and manifest word counts differ\n"; return 1; }
    cout << "Ready: " << manager.barrelCount() << " barrels; loaded at startup: "
              << manager.stats().barrelsLoaded << "\nEnter a query, or :quit to exit.\n";
    string line;
    while (cout << "> " && getline(cin, line)) {
        if (line == ":quit") break;
        manager.resetStats(); // Cache remains warm; counters are per query.
        vector<Result> results;
        auto start = chrono::steady_clock::now();
        bool ok = search(lex, manager, line, results, error);
        const double ms = chrono::duration<double, milli>(
            chrono::steady_clock::now() - start).count();
        if (!ok) cerr << "Search failed: " << error << '\n';
        else {
            cout << "Matches: " << results.size() << '\n';
            for (size_t i = 0; i < results.size() && i < 10; ++i)
                cout << "docID=" << results[i].docID << " score=" << results[i].score << '\n';
        }
        const auto& s = manager.stats();
        cout << "Barrels loaded: " << s.barrelsLoaded << " | Hits: " << s.cacheHits
                  << " | Misses: " << s.cacheMisses << " | File bytes: " << s.bytesLoaded
                  << " | Evictions: " << s.evictions << " | Decoded cache bytes: " << manager.cacheBytes()
                  << " | Peak process bytes: " << peakProcessBytes()
                  << " | Query ms: " << fixed << setprecision(3) << ms << '\n';
    }
}
