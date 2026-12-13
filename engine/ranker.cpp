#include "ranker.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <ctime>
#include <limits>
#include <map>
#include <set>
#include <utility>

namespace {
struct Candidate {
    double score;
    std::vector<std::vector<std::uint32_t> > positions;

    Candidate(std::size_t count)
        : score(0.0), positions(count) {}
};

std::string lower(const std::string& text) {
    std::string result = text;

    for (std::size_t i = 0; i < result.size(); ++i)
        result[i] = static_cast<char>(
            std::tolower(static_cast<unsigned char>(result[i])));

    return result;
}
} // namespace


Ranker::Ranker(const ForwardIndex& forward, BarrelManager& barrels, const DocStore& documents)
    : forward_(forward),
      barrels_(barrels),
      documents_(documents),
      averageLength_(0.0),
      meta_(NULL),
      delta_(NULL) {

    // Average document length of the main corpus.
    for (std::size_t i = 0; i < forward_.size(); ++i)
        averageLength_ += forward_.docLength(static_cast<std::uint32_t>(i));

    if (forward_.size() > 0)
        averageLength_ /= forward_.size();
}

// Reward query words that appear close together.
double Ranker::proximityBonus(
    const std::vector<std::vector<std::uint32_t> >& positions) const {
    double bonus = 0.0;

    for (std::size_t i = 0; i < positions.size(); ++i) {
        for (std::size_t j = i + 1; j < positions.size(); ++j) {
            const std::vector<std::uint32_t>& a = positions[i];
            const std::vector<std::uint32_t>& b = positions[j];

            std::size_t x = 0, y = 0;
            std::uint32_t best = std::numeric_limits<std::uint32_t>::max();

            while (x < a.size() && y < b.size()) {
                std::uint32_t distance = a[x] > b[y] ? a[x] - b[y] : b[y] - a[x];
                best = std::min(best, distance);

                if (a[x] < b[y]) ++x;
                else ++y;
            }

            if (best <= 10)
                bonus += 0.5 / (best + 1.0);
        }
    }

    return bonus;
}

// Reward document type, recent publication year and matching agency.
double Ranker::metadataBonus(const DocRecord& doc, const std::string& agency) const {
    return metadataBonusFields(doc.date, doc.type, doc.agencies, agency);
}

double Ranker::metadataBonusFields(
    std::int32_t date, std::uint8_t type,
    const std::vector<std::string>& agencies,
    const std::string& agency) const {

    double bonus = 0.0;

    // Document type bonus.
    switch (type) {
        case DocType::Rule:         bonus += 0.10; break;
        case DocType::ProposedRule: bonus += 0.08; break;
        case DocType::Notice:       bonus += 0.05; break;
        case DocType::Presidential: bonus += 0.03; break;
        default: break;
    }

    // Recent publication year bonus.
    if (date > 0) {
        std::time_t now = std::time(NULL);
        std::tm* current = std::localtime(&now);

        if (current != NULL) {
            int age = current->tm_year + 1900 - date / 10000;

            if (age >= 0)
                bonus += 0.25 * std::exp(-age / 5.0);
        }
    }

    // Agency bonus, if the user specified one.
    if (!agency.empty()) {
        std::string wanted = lower(agency);

        for (std::size_t i = 0; i < agencies.size(); ++i) {
            if (lower(agencies[i]).find(wanted) != std::string::npos) {
                bonus += 0.75;
                break;
            }
        }
    }

    return bonus;
}

// Main ranking function: main index and added documents share one formula.
bool Ranker::rank(
    const std::vector<std::uint32_t>& queryWordIDs,
    std::vector<SearchResult>& results,
    std::string& error,
    const std::string& agency,
    const std::vector<std::string>* words) {

    results.clear();
    error.clear();

    if (queryWordIDs.empty())
        return true;

    if (averageLength_ == 0.0 ||
        forward_.size() != documents_.size() ||
        forward_.size() != barrels_.documentCount()) {
        error = "Indexes are empty or document counts do not match.";
        return false;
    }

    if (words != NULL && words->size() != queryWordIDs.size()) {
        error = "Query words and IDs do not match.";
        return false;
    }

    const std::size_t mainDocs = forward_.size();
    const std::size_t newDocs = delta_ != NULL ? delta_->size() : 0;

    // Keep each query term found in the main index, the added documents, or both.
    std::vector<std::uint32_t> query;
    std::vector<const DeltaIndex::Postings*> extras;
    std::set<std::uint32_t> seenIDs;
    std::set<std::string> seenWords;

    for (std::size_t i = 0; i < queryWordIDs.size(); ++i) {
        const std::uint32_t id = queryWordIDs[i];
        const bool inMain = id < barrels_.totalWords();
        const DeltaIndex::Postings* extra =
            (delta_ != NULL && words != NULL) ? delta_->find((*words)[i]) : NULL;

        if (!inMain && extra == NULL) continue;

        const bool isNew = inMain ? seenIDs.insert(id).second
                                  : seenWords.insert((*words)[i]).second;
        if (isNew) {
            query.push_back(id);
            extras.push_back(extra);
        }
    }

    if (query.empty()) return true;

    // Keep the required barrels available during this query.
    BarrelQueryGuard guard(barrels_, error);

    if (!guard.active()) {
        if (error.empty()) error = "Could not start barrel query.";
        return false;
    }

    // Collection statistics cover old and new documents together.
    const double N = static_cast<double>(barrels_.documentCount() + newDocs);
    double average = averageLength_;
    if (newDocs > 0)
        average = (averageLength_ * mainDocs + delta_->totalLength()) / (mainDocs + newDocs);

    std::map<std::uint32_t, Candidate> candidates;
    std::vector<PostingsView> views;

    // Adds one word's BM25 score to a document (title and abstract weigh more).
    auto addScore = [&](std::uint32_t docID, std::uint32_t titleTF, std::uint32_t abstractTF,
                        double bodyTF, double length, double idf) -> Candidate& {
        const double k1 = 1.2, b = 0.75;
        const double tf = 3.0 * titleTF + 2.0 * abstractTF + bodyTF;
        const double denominator = tf + k1 * (1.0 - b + b * length / average);

        std::map<std::uint32_t, Candidate>::iterator it = candidates.find(docID);
        if (it == candidates.end())
            it = candidates.insert(std::make_pair(docID, Candidate(query.size()))).first;

        it->second.score += idf * tf * (k1 + 1.0) / denominator;
        return it->second;
    };

    for (std::size_t t = 0; t < query.size(); ++t) {
        const DeltaIndex::Postings* extra = extras[t];
        const double extraDF = extra != NULL ? static_cast<double>(extra->size()) : 0.0;
        double df = extraDF;

        // Main index postings, read from the barrels.
        if (query[t] < barrels_.totalWords()) {
            error.clear();
            PostingsView view = barrels_.getPostings(query[t], error);

            if (!error.empty()) return false;

            df += view.documentFrequency();
            const double idf = std::log(1.0 + (N - df + 0.5) / (df + 0.5));

            for (std::size_t p = 0; p < view.size(); ++p) {
                const BarrelPosting& posting = view[p];
                if (posting.docID >= mainDocs)
                    continue;

                Candidate& candidate = addScore(
                    posting.docID, posting.titleTF, posting.abstractTF,
                    view.bodyTF(p), forward_.docLength(posting.docID), idf);

                // Save positions for proximity scoring.
                for (std::uint32_t x = 0; x < posting.tf; ++x)
                    candidate.positions[t].push_back(view.position(p, x));
            }

            // Keep postings alive until scoring is complete.
            views.push_back(std::move(view));
        }

        // Added documents; their IDs continue after the main corpus.
        if (extra != NULL) {
            const double idf = std::log(1.0 + (N - df + 0.5) / (df + 0.5));

            for (std::size_t p = 0; p < extra->size(); ++p) {
                const DeltaIndex::Posting& posting = (*extra)[p];
                const double body = static_cast<double>(posting.positions.size())
                                    - posting.titleTF - posting.abstractTF;

                Candidate& candidate = addScore(
                    static_cast<std::uint32_t>(mainDocs + posting.local),
                    posting.titleTF, posting.abstractTF, body,
                    delta_->length(posting.local), idf);

                candidate.positions[t] = posting.positions;
            }
        }
    }

    // Add proximity and metadata bonuses.
    for (std::map<std::uint32_t, Candidate>::iterator it = candidates.begin();
         it != candidates.end(); ++it) {

        it->second.score += proximityBonus(it->second.positions);

        if (it->first >= mainDocs) {
            it->second.score += metadataBonus(delta_->doc(it->first - mainDocs), agency);
        } else if (meta_ != NULL && it->first < meta_->size()) {
            // Fast path: no disk access.
            const DocMeta& m = meta_->get(it->first);
            it->second.score += metadataBonusFields(m.date, m.type, m.agencies, agency);
        } else {
            DocRecord doc;

            if (!documents_.get(it->first, doc)) {
                error = "Could not retrieve document.";
                results.clear();
                return false;
            }
            it->second.score += metadataBonus(doc, agency);
        }

        results.push_back(SearchResult(it->first, it->second.score));
    }

    // Sort highest-scoring documents first.
    std::sort(results.begin(), results.end(),
        [](const SearchResult& a, const SearchResult& b) {
            if (a.score != b.score)
                return a.score > b.score;

            return a.docID < b.docID;
        });

    return true;
}