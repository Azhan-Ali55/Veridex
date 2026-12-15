#include "ranker.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <unordered_map>

using namespace std;

namespace {

string lowered(const string& text) {
    string r = text;
    for (size_t i = 0; i < r.size(); ++i) r[i] = static_cast<char>(tolower(static_cast<unsigned char>(r[i])));
    return r;
}

bool better(const SearchResult& a, const SearchResult& b) {
    if (a.score != b.score) return a.score > b.score;
    return a.docID < b.docID;
}

// Keeps the best `keep` results, sorted.
void selectTop(vector<SearchResult>& all, size_t keep) {
    if (all.size() > keep) {
        nth_element(all.begin(), all.begin() + keep, all.end(), better);
        all.resize(keep);
    }
    sort(all.begin(), all.end(), better);
}

// Smallest distance between two sorted position lists, or ~0u if either is empty.
uint32_t closest(const uint32_t* a, size_t na, const uint32_t* b, size_t nb) {
    uint32_t best = 0xFFFFFFFFu;
    size_t x = 0, y = 0;
    while (x < na && y < nb) {
        const uint32_t d = a[x] > b[y] ? a[x] - b[y] : b[y] - a[x];
        if (d < best) { best = d; if (best == 0) break; }
        if (a[x] < b[y]) ++x; else ++y;
    }
    return best;
}

double proximityOf(const vector<const uint32_t*>& pos, const vector<size_t>& count) {
    double bonus = 0.0;
    for (size_t i = 0; i < pos.size(); ++i)
        for (size_t j = i + 1; j < pos.size(); ++j) {
            if (!pos[i] || !pos[j]) continue;
            const uint32_t best = closest(pos[i], count[i], pos[j], count[j]);
            if (best <= 10) bonus += 0.5 / (best + 1.0);
        }
    return bonus;
}

const double kMaxPairBonus = 0.5;  // proximity bonus of one word pair is at most this

}  // namespace

Ranker::Ranker(const ForwardIndex& lengths, MappedIndex& index, const DocMetaTable& meta,
               const Lexicon& lexicon)
    : lengths_(lengths), index_(index), meta_(meta), lexicon_(lexicon), delta_(NULL),
      averageLength_(0.0), referenceYear_(0) {
    for (size_t i = 0; i < lengths_.size(); ++i) averageLength_ += lengths_.docLength(static_cast<uint32_t>(i));
    if (lengths_.size() > 0) averageLength_ /= lengths_.size();
    // Recency is measured against the newest document, not the wall clock, so
    // rankings do not drift as the calendar year changes.
    for (size_t i = 0; i < meta_.size(); ++i) {
        const int y = meta_.get(static_cast<uint32_t>(i)).date / 10000;
        if (y > referenceYear_) referenceYear_ = y;
    }
}

bool Ranker::checkCounts(string& error) const {
    if (averageLength_ == 0.0 || lengths_.size() != meta_.size() || lengths_.size() != index_.documentCount()) {
        error = "Indexes are empty or document counts do not match.";
        return false;
    }
    return true;
}

double Ranker::bm25(double idf, uint32_t titleTF, uint32_t abstractTF, double bodyTF,
                    double length, double average) const {
    const double k1 = 1.2, b = 0.75;
    const double tf = 3.0 * titleTF + 2.0 * abstractTF + bodyTF;
    return idf * tf * (k1 + 1.0) / (tf + k1 * (1.0 - b + b * length / average));
}

double Ranker::metadataBonus(int32_t date, uint8_t type) const {
    double bonus = 0.0;
    switch (type) {
        case DocType::Rule:         bonus += 0.10; break;
        case DocType::ProposedRule: bonus += 0.08; break;
        case DocType::Notice:       bonus += 0.05; break;
        case DocType::Presidential: bonus += 0.03; break;
        default: break;
    }
    if (date > 0) {
        int age = referenceYear_ - date / 10000;
        if (age < 0) age = 0;  // newer than the archive: full recency bonus
        bonus += 0.25 * exp(-age / 5.0);
    }
    return bonus;
}

bool Ranker::matches(const SearchFilter& f, const string& wantedLower, int32_t date, uint8_t type,
                     const vector<string>& agenciesLower) {
    if (f.type >= 0 && type != f.type) return false;
    if (f.dateFrom > 0 && date < f.dateFrom) return false;
    if (f.dateTo > 0 && date > f.dateTo) return false;
    if (!wantedLower.empty()) {
        bool found = false;
        for (size_t i = 0; i < agenciesLower.size() && !found; ++i)
            found = agenciesLower[i].find(wantedLower) != string::npos;
        if (!found) return false;
    }
    return true;
}

namespace {
struct Term {
    string word;
    MappedPostings main;
    const DeltaIndex::Postings* extra;
    double idf;
    Term() : extra(NULL), idf(0.0) {}
};

struct Match {          // one document that contains every query word
    uint32_t docID;
    double base;        // BM25 + metadata, without the proximity bonus
    size_t hits;        // offset of this document's per-term posting indexes
};
}  // namespace

bool Ranker::searchAnd(const vector<string>& queryWords, const SearchFilter& filter, size_t keep,
                       SearchOutput& out, string& error) const {
    out = SearchOutput();
    error.clear();
    if (queryWords.empty()) return true;
    if (!checkCounts(error)) return false;

    const size_t mainDocs = lengths_.size();
    const size_t newDocs = delta_ ? delta_->size() : 0;
    const string wanted = lowered(filter.agency);

    // 1. Look every distinct word up in the main index and in the added documents.
    vector<Term> terms;
    for (size_t i = 0; i < queryWords.size(); ++i) {
        bool seen = false;
        for (size_t j = 0; j < terms.size(); ++j) seen = seen || terms[j].word == queryWords[i];
        if (seen) continue;
        Term t;
        t.word = queryWords[i];
        const int id = lexicon_.getId(t.word);
        if (id >= 0) {
            t.main = index_.getPostings(id, error);
            if (!error.empty()) return false;
        }
        t.extra = delta_ ? delta_->find(t.word) : NULL;
        if (t.main.empty() && t.extra == NULL) out.missing.push_back(t.word);
        terms.push_back(t);
    }
    if (!out.missing.empty()) return true;  // AND: a word nobody contains means no results

    // 2. Collection statistics cover the archive and added documents together.
    const double N = static_cast<double>(mainDocs + newDocs);
    const double average = newDocs ? (averageLength_ * mainDocs + delta_->totalLength()) / (mainDocs + newDocs)
                                   : averageLength_;
    bool mainPossible = true, extraPossible = newDocs > 0;
    for (size_t i = 0; i < terms.size(); ++i) {
        const double df = static_cast<double>(terms[i].main.size() + (terms[i].extra ? terms[i].extra->size() : 0));
        terms[i].idf = log(1.0 + (N - df + 0.5) / (df + 0.5));
        if (terms[i].main.empty()) mainPossible = false;
        if (terms[i].extra == NULL) extraPossible = false;
    }
    const size_t T = terms.size();
    vector<SearchResult> finals;

    // 3. Archive documents: intersect, shortest posting list first.
    if (mainPossible) {
        vector<size_t> order(T);
        for (size_t i = 0; i < T; ++i) order[i] = i;
        sort(order.begin(), order.end(), [&](size_t a, size_t b) { return terms[a].main.size() < terms[b].main.size(); });

        vector<size_t> cursor(T, 0), hit(T, 0);
        vector<Match> candidates;
        vector<uint32_t> hitStore;
        const MappedPostings& driver = terms[order[0]].main;
        bool exhausted = false;

        for (size_t i = 0; i < driver.size() && !exhausted; ++i) {
            const uint32_t d = driver[i].docID;
            if (d >= mainDocs) continue;
            if (filter.active()) {
                const DocMeta& m = meta_.get(d);
                if (!matches(filter, wanted, m.date, m.type, m.agenciesLower)) continue;
            }
            hit[order[0]] = i;
            bool all = true;
            for (size_t k = 1; k < T; ++k) {
                const size_t t = order[k];
                const size_t p = terms[t].main.lowerBound(d, cursor[t]);
                cursor[t] = p;
                if (p >= terms[t].main.size()) { exhausted = true; all = false; break; }
                if (terms[t].main[p].docID != d) { all = false; break; }
                hit[t] = p;
            }
            if (!all) continue;

            const double length = lengths_.docLength(d);
            double score = 0.0;
            for (size_t t = 0; t < T; ++t) {
                const BarrelPosting& p = terms[t].main[hit[t]];
                score += bm25(terms[t].idf, p.titleTF, p.abstractTF,
                              static_cast<double>(p.tf) - p.titleTF - p.abstractTF, length, average);
            }
            const DocMeta& m = meta_.get(d);
            Match mt;
            mt.docID = d;
            mt.base = score + metadataBonus(m.date, m.type);
            mt.hits = hitStore.size();
            candidates.push_back(mt);
            if (T > 1) for (size_t t = 0; t < T; ++t) hitStore.push_back(static_cast<uint32_t>(hit[t]));
        }
        out.total += candidates.size();

        if (T == 1) {
            for (size_t i = 0; i < candidates.size(); ++i) finals.push_back(SearchResult(candidates[i].docID, candidates[i].base));
        } else {
            // Proximity needs the position lists, which are the expensive part to
            // read. Visit documents best-base-score first and stop as soon as
            // even the largest possible bonus cannot lift the rest into the top
            // `keep`: exact, but touches few position pages.
            vector<size_t> byBase(candidates.size());
            for (size_t i = 0; i < byBase.size(); ++i) byBase[i] = i;
            sort(byBase.begin(), byBase.end(), [&](size_t a, size_t b) {
                if (candidates[a].base != candidates[b].base) return candidates[a].base > candidates[b].base;
                return candidates[a].docID < candidates[b].docID;
            });
            const double maxBonus = kMaxPairBonus * (T * (T - 1) / 2);
            vector<SearchResult> heap;  // min-heap on score, size <= keep
            auto worse = [](const SearchResult& a, const SearchResult& b) { return better(a, b); };
            vector<const uint32_t*> pos(T);
            vector<size_t> cnt(T);
            for (size_t r = 0; r < byBase.size(); ++r) {
                const Match& mt = candidates[byBase[r]];
                if (heap.size() >= keep && mt.base + maxBonus < heap.front().score) break;
                for (size_t t = 0; t < T; ++t) {
                    const size_t idx = hitStore[mt.hits + t];
                    pos[t] = terms[t].main.positions(idx);
                    cnt[t] = terms[t].main[idx].tf;
                }
                SearchResult res(mt.docID, mt.base + proximityOf(pos, cnt));
                if (heap.size() < keep) { heap.push_back(res); push_heap(heap.begin(), heap.end(), worse); }
                else if (better(res, heap.front())) {
                    pop_heap(heap.begin(), heap.end(), worse);
                    heap.back() = res;
                    push_heap(heap.begin(), heap.end(), worse);
                }
            }
            finals.insert(finals.end(), heap.begin(), heap.end());
        }
    }

    // 4. Added documents (a handful, held in memory): same formula, same filter.
    if (extraPossible) {
        size_t smallest = 0;
        for (size_t i = 1; i < T; ++i)
            if (terms[i].extra->size() < terms[smallest].extra->size()) smallest = i;
        const DeltaIndex::Postings& driver = *terms[smallest].extra;
        vector<const DeltaIndex::Posting*> found(T);
        for (size_t i = 0; i < driver.size(); ++i) {
            const uint32_t local = driver[i].local;
            bool all = true;
            for (size_t t = 0; t < T && all; ++t) {
                const DeltaIndex::Postings& list = *terms[t].extra;
                size_t lo = 0, hi = list.size();
                while (lo < hi) { size_t mid = (lo + hi) / 2; if (list[mid].local < local) lo = mid + 1; else hi = mid; }
                if (lo < list.size() && list[lo].local == local) found[t] = &list[lo]; else all = false;
            }
            if (!all) continue;
            const DocRecord& doc = delta_->doc(local);
            if (filter.active()) {
                vector<string> lower;
                for (size_t a = 0; a < doc.agencies.size(); ++a) lower.push_back(lowered(doc.agencies[a]));
                if (!matches(filter, wanted, doc.date, doc.type, lower)) continue;
            }
            double score = 0.0;
            vector<const uint32_t*> pos(T);
            vector<size_t> cnt(T);
            for (size_t t = 0; t < T; ++t) {
                const DeltaIndex::Posting& p = *found[t];
                const double body = static_cast<double>(p.positions.size()) - p.titleTF - p.abstractTF;
                score += bm25(terms[t].idf, p.titleTF, p.abstractTF, body, delta_->length(local), average);
                pos[t] = p.positions.empty() ? NULL : &p.positions[0];
                cnt[t] = p.positions.size();
            }
            score += metadataBonus(doc.date, doc.type);
            if (T > 1) score += proximityOf(pos, cnt);
            finals.push_back(SearchResult(static_cast<uint32_t>(mainDocs + local), score));
            ++out.total;
        }
    }

    selectTop(finals, keep);
    out.top.swap(finals);
    return true;
}

bool Ranker::searchSemantic(const vector<QueryGroup>& groups, const SearchFilter& filter, size_t keep,
                            SearchOutput& out, string& error) const {
    out = SearchOutput();
    error.clear();
    if (groups.empty()) return true;
    if (!checkCounts(error)) return false;
    if (groups.size() > 200) { error = "Too many query words"; return false; }

    const size_t mainDocs = lengths_.size();
    const size_t newDocs = delta_ ? delta_->size() : 0;
    const string wanted = lowered(filter.agency);
    const double N = static_cast<double>(mainDocs + newDocs);
    const double average = newDocs ? (averageLength_ * mainDocs + delta_->totalLength()) / (mainDocs + newDocs)
                                   : averageLength_;

    struct Alt {
        MappedPostings main;
        const DeltaIndex::Postings* extra;
        double weight, idf;
        Alt() : extra(NULL), weight(1.0), idf(0.0) {}
    };

    // Dense per-document accumulators for the archive; a small map for added documents.
    vector<float> score(mainDocs, 0.0f);
    vector<uint8_t> hits(mainDocs, 0), last(mainDocs, 0);
    struct Acc { double score; int hits, last; Acc() : score(0), hits(0), last(0) {} };
    unordered_map<uint32_t, Acc> extraAcc;

    int used = 0;  // groups that exist in at least one document
    for (size_t g = 0; g < groups.size(); ++g) {
        vector<Alt> alts;
        for (size_t a = 0; a <= groups[g].related.size(); ++a) {
            const string& w = a == 0 ? groups[g].word : groups[g].related[a - 1];
            Alt alt;
            alt.weight = a == 0 ? 1.0 : 0.6 * groups[g].similarity[a - 1];
            const int id = lexicon_.getId(w);
            if (id >= 0) {
                alt.main = index_.getPostings(id, error);
                if (!error.empty()) return false;
            }
            alt.extra = delta_ ? delta_->find(w) : NULL;
            if (alt.main.empty() && alt.extra == NULL) continue;
            const double df = static_cast<double>(alt.main.size() + (alt.extra ? alt.extra->size() : 0));
            alt.idf = log(1.0 + (N - df + 0.5) / (df + 0.5));
            alts.push_back(alt);
        }
        if (alts.empty()) { out.missing.push_back(groups[g].word); continue; }
        ++used;
        for (size_t a = 0; a < alts.size(); ++a) {
            const Alt& alt = alts[a];
            for (size_t i = 0; i < alt.main.size(); ++i) {
                const BarrelPosting& p = alt.main[i];
                if (p.docID >= mainDocs) continue;
                score[p.docID] += static_cast<float>(alt.weight * bm25(alt.idf, p.titleTF, p.abstractTF,
                    static_cast<double>(p.tf) - p.titleTF - p.abstractTF, lengths_.docLength(p.docID), average));
                if (last[p.docID] != used) { last[p.docID] = static_cast<uint8_t>(used); ++hits[p.docID]; }
            }
            if (alt.extra) for (size_t i = 0; i < alt.extra->size(); ++i) {
                const DeltaIndex::Posting& p = (*alt.extra)[i];
                Acc& acc = extraAcc[p.local];
                const double body = static_cast<double>(p.positions.size()) - p.titleTF - p.abstractTF;
                acc.score += alt.weight * bm25(alt.idf, p.titleTF, p.abstractTF, body, delta_->length(p.local), average);
                if (acc.last != used) { acc.last = used; ++acc.hits; }
            }
        }
    }
    if (used == 0) return true;

    // Every group must match; if that finds nothing, allow one group to be missing.
    for (int need = used; need >= (used > 1 ? used - 1 : used); --need) {
        vector<SearchResult> finals;
        for (size_t d = 0; d < mainDocs; ++d) {
            if (hits[d] < need) continue;
            const DocMeta& m = meta_.get(static_cast<uint32_t>(d));
            if (filter.active() && !matches(filter, wanted, m.date, m.type, m.agenciesLower)) continue;
            finals.push_back(SearchResult(static_cast<uint32_t>(d), score[d] + metadataBonus(m.date, m.type)));
        }
        for (unordered_map<uint32_t, Acc>::const_iterator it = extraAcc.begin(); it != extraAcc.end(); ++it) {
            if (it->second.hits < need) continue;
            const DocRecord& doc = delta_->doc(it->first);
            if (filter.active()) {
                vector<string> lower;
                for (size_t a = 0; a < doc.agencies.size(); ++a) lower.push_back(lowered(doc.agencies[a]));
                if (!matches(filter, wanted, doc.date, doc.type, lower)) continue;
            }
            finals.push_back(SearchResult(static_cast<uint32_t>(mainDocs + it->first),
                                          it->second.score + metadataBonus(doc.date, doc.type)));
        }
        if (finals.empty()) continue;
        out.total = finals.size();
        out.relaxed = need < used;
        selectTop(finals, keep);
        out.top.swap(finals);
        break;
    }
    return true;
}
